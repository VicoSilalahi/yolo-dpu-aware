#include "defect_perception_node/seg_decoder.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>

namespace defect_perception {
namespace {

constexpr int kNumClasses = 2;
constexpr int kDflBins = 16;
constexpr int kNumMaskCoeffs = 32;

inline float sigmoid(float x) { return 1.0f / (1.0f + std::exp(-x)); }

}  // namespace

void decode_segmentation(const std::vector<StrideTensors>& strides,
                         const ProtoTensor& proto, const DecodeGeometry& g,
                         std::vector<Detection>& detections) {
  detections.clear();

  struct Candidate {
    int class_id;
    float conf;
    cv::Rect2f box;
    std::array<float, kNumMaskCoeffs> coeffs;
  };
  std::vector<Candidate> candidates;

  // 1. Scan all 3 feature-map strides for cells above confidence threshold.
  for (const auto& s : strides) {
    const float stride_x = static_cast<float>(g.in_w) / s.w;
    const float stride_y = static_cast<float>(g.in_h) / s.h;

    for (int y = 0; y < s.h; ++y) {
      for (int x = 0; x < s.w; ++x) {
        const int cell = y * s.w + x;
        const std::int8_t* cls_ptr = s.cls + cell * kNumClasses;

        int best_cls = 0;
        float best_score = sigmoid(static_cast<float>(cls_ptr[0]) * s.cls_scale);
        for (int c = 1; c < kNumClasses; ++c) {
          float score = sigmoid(static_cast<float>(cls_ptr[c]) * s.cls_scale);
          if (score > best_score) {
            best_score = score;
            best_cls = c;
          }
        }
        if (best_score < g.conf_thresh) continue;

        // Decode 4-sided Distribution Focal Loss (DFL) box distances via softmax.
        // Each side (left, top, right, bottom) has 16 bins; expected value gives distance in stride units.
        const std::int8_t* box_ptr = s.box + cell * (4 * kDflBins);
        float ltrb[4]{0.f, 0.f, 0.f, 0.f};
        for (int side = 0; side < 4; ++side) {
          float exps[kDflBins];
          float max_v = -1e9f;
          for (int b = 0; b < kDflBins; ++b) {
            float v = static_cast<float>(box_ptr[side * kDflBins + b]) * s.box_scale;
            exps[b] = v;
            if (v > max_v) max_v = v;
          }
          float sum = 0.0f;
          float weighted = 0.0f;
          for (int b = 0; b < kDflBins; ++b) {
            float e = std::exp(exps[b] - max_v);
            sum += e;
            weighted += e * static_cast<float>(b);
          }
          ltrb[side] = weighted / sum;
        }

        const float cx = (x + 0.5f) * stride_x;
        const float cy = (y + 0.5f) * stride_y;
        const float x1_net = cx - ltrb[0] * stride_x;
        const float y1_net = cy - ltrb[1] * stride_y;
        const float x2_net = cx + ltrb[2] * stride_x;
        const float y2_net = cy + ltrb[3] * stride_y;

        // Map network-space box back to original frame pixels (undo letterbox).
        const float x1 = std::clamp((x1_net - g.pad_x) / g.r, 0.0f, static_cast<float>(g.frame_w));
        const float y1 = std::clamp((y1_net - g.pad_y) / g.r, 0.0f, static_cast<float>(g.frame_h));
        const float x2 = std::clamp((x2_net - g.pad_x) / g.r, 0.0f, static_cast<float>(g.frame_w));
        const float y2 = std::clamp((y2_net - g.pad_y) / g.r, 0.0f, static_cast<float>(g.frame_h));
        if (x2 <= x1 || y2 <= y1) continue;

        Candidate cand;
        cand.class_id = best_cls;
        cand.conf = best_score;
        cand.box = cv::Rect2f(x1, y1, x2 - x1, y2 - y1);

        const std::int8_t* mask_ptr = s.mask + cell * kNumMaskCoeffs;
        for (int k = 0; k < kNumMaskCoeffs; ++k) {
          cand.coeffs[k] = static_cast<float>(mask_ptr[k]) * s.mask_scale;
        }
        candidates.push_back(cand);
      }
    }
  }

  if (candidates.empty()) return;

  std::vector<cv::Rect> nms_boxes;
  std::vector<float> nms_scores;
  nms_boxes.reserve(candidates.size());
  nms_scores.reserve(candidates.size());
  for (const auto& c : candidates) {
    nms_boxes.emplace_back(cvRound(c.box.x), cvRound(c.box.y),
                           cvRound(c.box.width), cvRound(c.box.height));
    nms_scores.push_back(c.conf);
  }

  // 2. Suppress overlapping detections with Non-Maximum Suppression (NMS).
  std::vector<int> keep;
  cv::dnn::NMSBoxes(nms_boxes, nms_scores, g.conf_thresh, g.iou_thresh, keep);
  if (keep.empty()) return;

  // 3. Dequantize shared mask prototypes and crop out letterbox padding.
  cv::Mat proto_mat(proto.h * proto.w, kNumMaskCoeffs, CV_32F);
  float* p_dst = proto_mat.ptr<float>();
  const int total_proto = proto.h * proto.w * kNumMaskCoeffs;
  for (int i = 0; i < total_proto; ++i) {
    p_dst[i] = static_cast<float>(proto.data[i]) * proto.scale;
  }

  const float scale_x = static_cast<float>(proto.w) / g.in_w;
  const float scale_y = static_cast<float>(proto.h) / g.in_h;
  const int roi_x = std::clamp(static_cast<int>(std::floor(g.pad_x * scale_x)), 0, proto.w - 1);
  const int roi_y = std::clamp(static_cast<int>(std::floor(g.pad_y * scale_y)), 0, proto.h - 1);
  const int roi_w = std::clamp(static_cast<int>(std::ceil(g.new_w * scale_x)), 1, proto.w - roi_x);
  const int roi_h = std::clamp(static_cast<int>(std::ceil(g.new_h * scale_y)), 1, proto.h - roi_y);

  // 4. Reconstruct each surviving detection's binary mask (proto * coeffs > 0) inside its box.
  // Linear combination of 32 prototype masks gives logits; > 0 corresponds to sigmoid > 0.5.
  for (int idx : keep) {
    const auto& cand = candidates[idx];
    cv::Mat coeff_mat(kNumMaskCoeffs, 1, CV_32F,
                      const_cast<float*>(cand.coeffs.data()));
    cv::Mat raw_mask = proto_mat * coeff_mat;
    raw_mask = raw_mask.reshape(1, proto.h);

    cv::Mat cropped = raw_mask(cv::Rect(roi_x, roi_y, roi_w, roi_h));
    cv::Mat resized;
    cv::resize(cropped, resized, cv::Size(g.frame_w, g.frame_h), 0, 0, cv::INTER_LINEAR);

    cv::Mat binary_mask = cv::Mat::zeros(g.frame_h, g.frame_w, CV_8U);
    const int bx1 = std::clamp(static_cast<int>(std::floor(cand.box.x)), 0, g.frame_w);
    const int by1 = std::clamp(static_cast<int>(std::floor(cand.box.y)), 0, g.frame_h);
    const int bx2 = std::clamp(static_cast<int>(std::ceil(cand.box.x + cand.box.width)), 0, g.frame_w);
    const int by2 = std::clamp(static_cast<int>(std::ceil(cand.box.y + cand.box.height)), 0, g.frame_h);

    for (int r = by1; r < by2; ++r) {
      const float* src_row = resized.ptr<float>(r);
      uint8_t* dst_row = binary_mask.ptr<uint8_t>(r);
      for (int c = bx1; c < bx2; ++c) {
        if (src_row[c] > 0.0f) {
          dst_row[c] = 255;
        }
      }
    }

    Detection det;
    det.class_id = cand.class_id;
    det.class_name = (cand.class_id == 0) ? "crack" : "spalling";
    det.confidence = cand.conf;
    det.bbox = cand.box;
    det.mask = std::move(binary_mask);
    detections.push_back(std::move(det));
  }
}

}  // namespace defect_perception
