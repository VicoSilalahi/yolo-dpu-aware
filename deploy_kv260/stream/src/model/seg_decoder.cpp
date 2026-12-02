#include "seg_decoder.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>

// -----------------------------------------------------------------------------
// Segmentation decoder implementation
// -----------------------------------------------------------------------------
// Pipeline: per-cell class score + DFL box decode (network space) -> map to
// frame space via letterbox inverse -> NMS -> per-detection proto-mask
// reconstruction. All output geometry ends up in original-frame pixels.
namespace kv260::stream {
namespace {

inline float sigmoid(float x) { return 1.0f / (1.0f + std::exp(-x)); }

}  // namespace

void decode_segmentation(const std::vector<StrideTensors>& strides,
                         const ProtoTensor& proto, const DecodeGeometry& g,
                         std::vector<Detection>& detections) {
  // Contract: clear (but keep capacity) then append survivors.
  detections.clear();

  // Intermediate per-cell candidate, carrying raw (dequantized) mask coeffs
  // until NMS decides which ones survive.
  struct Candidate {
    int class_id;
    float conf;
    cv::Rect2f box;
    std::array<float, kNumMaskCoeffs> coeffs;
  };
  std::vector<Candidate> candidates;

  // -------------------------------------------------------------------------
  // Stage 1: per-cell classification + DFL box decode
  // -------------------------------------------------------------------------
  for (const auto& st : strides) {
    // Feature-map cell -> input-pixel scale for this stride (e.g. 8/16/32).
    const float stride_x = static_cast<float>(g.in_w) / st.w;
    const float stride_y = static_cast<float>(g.in_h) / st.h;
    const std::int8_t* box_ptr = st.box;
    const std::int8_t* cls_ptr = st.cls;
    const std::int8_t* msk_ptr = st.mask;
    const float box_s = st.box_scale;
    const float cls_s = st.cls_scale;
    const float msk_s = st.mask_scale;

    for (int y = 0; y < st.h; ++y) {
      for (int x = 0; x < st.w; ++x) {
        const int cell = y * st.w + x;
        // Two-class argmax after dequantize + sigmoid.
        const float s0 = sigmoid(cls_ptr[cell * kNumClasses + 0] * cls_s);
        const float s1 = sigmoid(cls_ptr[cell * kNumClasses + 1] * cls_s);
        const int best_cls = (s0 >= s1) ? 0 : 1;
        const float best_conf = (s0 >= s1) ? s0 : s1;
        if (best_conf < g.conf_thresh) continue;

        // DFL decode, 4 sides: left/top/right/bottom. Each side has kDflBins
        // logits that form a discrete distribution over bin centres 0..15;
        // the expected bin index is the predicted distance in cell units.
        float dist[4] = {0, 0, 0, 0};
        const std::int8_t* b = box_ptr + cell * (4 * kDflBins);
        for (int side = 0; side < 4; ++side) {
          // Max-subtraction is a numerically-stable softmax.
          float max_v = -1e9f;
          float exps[kDflBins];
          for (int k = 0; k < kDflBins; ++k) {
            const float v = b[side * kDflBins + k] * box_s;
            if (v > max_v) max_v = v;
            exps[k] = v;
          }
          float sum = 0.0f;
          float acc = 0.0f;
          for (int k = 0; k < kDflBins; ++k) {
            const float e = std::exp(exps[k] - max_v);
            sum += e;
            acc += e * k;
          }
          dist[side] = acc / sum;
        }

        // Cell centre in network-pixel space, then +/- DFL distance per side,
        // then invert letterbox (subtract pad, divide by r) and clamp to frame.
        const float cx = x + 0.5f;
        const float cy = y + 0.5f;
        const float x1 = std::clamp(((cx - dist[0]) * stride_x - g.pad_x) / g.r,
                                    0.0f, static_cast<float>(g.frame_w));
        const float y1 = std::clamp(((cy - dist[1]) * stride_y - g.pad_y) / g.r,
                                    0.0f, static_cast<float>(g.frame_h));
        const float x2 = std::clamp(((cx + dist[2]) * stride_x - g.pad_x) / g.r,
                                    0.0f, static_cast<float>(g.frame_w));
        const float y2 = std::clamp(((cy + dist[3]) * stride_y - g.pad_y) / g.r,
                                    0.0f, static_cast<float>(g.frame_h));
        // Degenerate boxes (zero/negative area) cannot survive NMS.
        if (x2 <= x1 || y2 <= y1) continue;

        Candidate c;
        c.class_id = best_cls;
        c.conf = best_conf;
        c.box = cv::Rect2f(x1, y1, x2 - x1, y2 - y1);
        // Stash mask coefficients in int8-dequantized float form.
        const std::int8_t* m = msk_ptr + cell * kNumMaskCoeffs;
        for (int k = 0; k < kNumMaskCoeffs; ++k) {
          c.coeffs[k] = m[k] * msk_s;
        }
        candidates.push_back(c);
      }
    }
  }

  // -------------------------------------------------------------------------
  // Stage 2: NMS
  // -------------------------------------------------------------------------
  // NOTE: named class-aware in the original runner, but NMSBoxes below is
  // actually class-agnostic (no per-class grouping). Behaviour is intentionally
  // preserved as-is; do not "fix" this without re-validating detections.
  std::vector<cv::Rect> boxes;
  std::vector<float> scores;
  boxes.reserve(candidates.size());
  scores.reserve(candidates.size());
  for (const auto& c : candidates) {
    // NMSBoxes takes integer rects; float boxes are truncated here.
    boxes.emplace_back(static_cast<int>(c.box.x), static_cast<int>(c.box.y),
                       static_cast<int>(c.box.width),
                       static_cast<int>(c.box.height));
    scores.push_back(c.conf);
  }
  std::vector<int> keep;
  cv::dnn::NMSBoxes(boxes, scores, g.conf_thresh, g.iou_thresh, keep);

  // Proto grid -> network-input pixel scale (proto is 1/4 of the input).
  const std::int8_t* proto_ptr = proto.data;
  const float proto_s = proto.scale;
  const int proto_h = proto.h;
  const int proto_w = proto.w;
  const float sx_p = static_cast<float>(proto_w) / g.in_w;
  const float sy_p = static_cast<float>(proto_h) / g.in_h;

  detections.reserve(keep.size());

  // -------------------------------------------------------------------------
  // Stage 3: emit detections + reconstruct masks
  // -------------------------------------------------------------------------
  for (int idx : keep) {
    const auto& c = candidates[idx];
    Detection d;
    d.class_id = c.class_id;
    d.confidence = c.conf;
    // Rect2f stores x/y/width/height; Detection uses corner coordinates.
    d.x1 = c.box.x;
    d.y1 = c.box.y;
    d.x2 = c.box.x + c.box.width;
    d.y2 = c.box.y + c.box.height;
    d.cx = 0.5f * (d.x1 + d.x2);
    d.cy = 0.5f * (d.y1 + d.y2);

    // Decode segmentation mask inside the detection bbox in proto space:
    // map frame-space bbox back through letterbox then into proto grid.
    const int px1 = std::clamp(
        static_cast<int>(std::floor((d.x1 * g.r + g.pad_x) * sx_p)), 0,
        proto_w - 1);
    const int py1 = std::clamp(
        static_cast<int>(std::floor((d.y1 * g.r + g.pad_y) * sy_p)), 0,
        proto_h - 1);
    const int px2 = std::clamp(
        static_cast<int>(std::ceil((d.x2 * g.r + g.pad_x) * sx_p)), px1 + 1,
        proto_w);
    const int py2 = std::clamp(
        static_cast<int>(std::ceil((d.y2 * g.r + g.pad_y) * sy_p)), py1 + 1,
        proto_h);

    // Only the bbox region is reconstructed; everything else stays zero.
    // mask = sigmoid(sum_k coeff_k * proto_k) per proto pixel.
    cv::Mat proto_mask = cv::Mat::zeros(proto_h, proto_w, CV_32F);
    for (int py = py1; py < py2; ++py) {
      float* row = proto_mask.ptr<float>(py);
      for (int px = px1; px < px2; ++px) {
        const std::int8_t* p = proto_ptr + (py * proto_w + px) * kNumMaskCoeffs;
        float sum = 0.0f;
        for (int k = 0; k < kNumMaskCoeffs; ++k) {
          sum += c.coeffs[k] * (p[k] * proto_s);
        }
        row[px] = sigmoid(sum);
      }
    }

    // Un-letterbox proto_mask -> original frame size: crop out the padded
    // content region, resize to the source frame, then binarize at 0.5.
    cv::Mat full_mask;
    const int crop_x =
        std::clamp(static_cast<int>(std::round(g.pad_x * sx_p)), 0, proto_w - 1);
    const int crop_y =
        std::clamp(static_cast<int>(std::round(g.pad_y * sy_p)), 0, proto_h - 1);
    const int crop_w = std::clamp(static_cast<int>(std::round(g.new_w * sx_p)), 1,
                                  proto_w - crop_x);
    const int crop_h = std::clamp(static_cast<int>(std::round(g.new_h * sy_p)), 1,
                                  proto_h - crop_y);
    cv::resize(proto_mask(cv::Rect(crop_x, crop_y, crop_w, crop_h)), full_mask,
               cv::Size(g.frame_w, g.frame_h), 0, 0, cv::INTER_LINEAR);
    cv::threshold(full_mask, d.mask, 0.5, 255, cv::THRESH_BINARY);
    d.mask.convertTo(d.mask, CV_8U);
    // area_px is the exact count of set mask pixels (not bbox area).
    d.area_px = cv::countNonZero(d.mask);
    detections.push_back(std::move(d));
  }
}

}  // namespace kv260::stream
