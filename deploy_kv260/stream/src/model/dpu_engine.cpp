#include "kv260/stream/dpu_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <opencv2/opencv.hpp>

#include <xir/util/any.hpp>
#include <xir/graph/graph.hpp>
#include <xir/tensor/tensor.hpp>
#include <vart/runner.hpp>
#include <vart/experimental/runner_helper.hpp>

#include "letterbox.hpp"
#include "seg_decoder.hpp"

// -----------------------------------------------------------------------------
// DPU engine implementation
// -----------------------------------------------------------------------------
// Data path per frame:
//   [t0] preprocess: letterbox into a reusable CV_8UC3 buffer, convert BGR->RGB
//        and quantize to int8 NHWC into a preallocated input buffer
//   [t1] DPU:        wrap buffers as TensorBuffers, execute_async + wait
//   [t2] postprocess: dequantize/map outputs, DFL decode + NMS + proto masks
//   [t3]             timing.preprocess/dpu/postprocess_ms are t1-t0, t2-t1, t3-t2
//
// The int8 <-> float convention is the usual Vitis AI fix_point encoding:
//   real = int8 * 2^-fix_point   (outputs)
//   int8 = real * 2^+fix_point   (inputs)
// so input scale is 2^fix_point and output scale is 2^-fix_point.
namespace kv260::stream {
namespace {

// Reads an int8 tensor's fix_point attribute (0 if absent).
int fix_point_of(const xir::Tensor* tensor) {
  return tensor->has_attr("fix_point") ? tensor->get_attr<int>("fix_point") : 0;
}

// Dequantization factor: 2^-fix_point.
float scale_of(const xir::Tensor* tensor) {
  return std::ldexp(1.0f, -fix_point_of(tensor));
}

// Indices of the three per-stride output tensors, keyed by feature-map height.
struct StrideOutputs {
  int h = 0;
  int w = 0;
  std::size_t box_idx = 0;
  std::size_t cls_idx = 0;
  std::size_t mask_idx = 0;
};

}  // namespace

struct DpuEngine::Impl {
  explicit Impl(const std::string& xmodel_path) {
    // -------------------------------------------------------------------
    // 1. Deserialize the XIR graph and locate the DPU subgraph.
    // -------------------------------------------------------------------
    // The root subgraph is a CPU wrapper; the actual accelerator work lives
    // in the child subgraph tagged device == "DPU".
    graph_ = xir::Graph::deserialize(xmodel_path);
    auto root = graph_->get_root_subgraph();
    const xir::Subgraph* dpu_subgraph = nullptr;
    for (auto* child : root->children_topological_sort()) {
      if (child->has_attr("device") &&
          child->get_attr<std::string>("device") == "DPU") {
        dpu_subgraph = child;
        break;
      }
    }
    if (!dpu_subgraph) {
      fail("No DPU subgraph found in " + xmodel_path);
    }

    // -------------------------------------------------------------------
    // 2. Create the runner and validate the tensor contract.
    // -------------------------------------------------------------------
    // This YOLOv8-seg model exposes exactly 1 input and 10 outputs:
    //   1 proto tensor + 3 strides * (box, cls, mask).
    runner_ = vart::Runner::create_runner(dpu_subgraph, "run");
    auto in_tensors = runner_->get_input_tensors();
    auto out_tensors = runner_->get_output_tensors();
    if (in_tensors.size() != 1 || out_tensors.size() != 10) {
      fail("Expected 1 input and 10 output tensors for YOLOv8-seg");
    }

    // Input is NHWC uint8-BGR quantized to int8; allocate persistent buffers
    // once so per-frame infer() does no allocation for the DPU I/O.
    in_tensor_ = in_tensors[0];
    const auto in_shape = in_tensor_->get_shape();  // [1, H, W, 3]
    in_h_ = in_shape[1];
    in_w_ = in_shape[2];
    // Input quantization factor is 2^fix_point (inverse of output scale).
    in_scale_ = static_cast<float>(1 << fix_point_of(in_tensor_));
    in_buf_.resize(in_tensor_->get_element_num());
    letterbox_buf_.create(in_h_, in_w_, CV_8UC3);

    out_tensors_ = out_tensors;
    out_bufs_.resize(out_tensors_.size());
    out_scales_.resize(out_tensors_.size());
    for (std::size_t i = 0; i < out_tensors_.size(); ++i) {
      out_bufs_[i].resize(out_tensors_[i]->get_element_num());
      out_scales_[i] = scale_of(out_tensors_[i]);
    }

    // -------------------------------------------------------------------
    // 3. Map outputs to roles by shape.
    // -------------------------------------------------------------------
    // Because runner output order is not guaranteed, identify tensors by
    // (height, channels):
    //   proto : 160x160x32  (kNumMaskCoeffs protos at 1/4 input resolution)
    //   box   : H x W x 64  (4 sides * kDflBins)
    //   cls   : H x W x 2   (kNumClasses)
    //   mask  : H x W x 32  (kNumMaskCoeffs coefficients)
    // Strides live at H in {80, 40, 20} for a 640x640 input.
    std::map<int, StrideOutputs> by_h;
    for (std::size_t i = 0; i < out_tensors_.size(); ++i) {
      const auto s = out_tensors_[i]->get_shape();
      const int h = s[1];
      const int c = s[3];
      if (h == 160 && c == kNumMaskCoeffs) {
        proto_idx_ = i;
      } else if (c == 4 * kDflBins) {
        by_h[h].h = h;
        by_h[h].w = s[2];
        by_h[h].box_idx = i;
      } else if (c == kNumClasses) {
        by_h[h].h = h;
        by_h[h].w = s[2];
        by_h[h].cls_idx = i;
      } else if (c == kNumMaskCoeffs) {
        by_h[h].h = h;
        by_h[h].w = s[2];
        by_h[h].mask_idx = i;
      } else {
        fail("Unexpected output channel count " + std::to_string(c) +
             " (this runner only supports 2-class crack/spalling models)");
      }
    }
    if (by_h.size() != 3) {
      fail("Failed to map all 3 detection strides (80, 40, 20)");
    }
    // Iterate the height map in reverse so strides_ is ordered fine -> coarse
    // (80, 40, 20). This matches the original runner's decode order and keeps
    // NMS behaviour stable (higher-resolution candidates come first).
    for (auto it = by_h.rbegin(); it != by_h.rend(); ++it) {
      strides_.push_back(it->second);
    }

    // Reusable decode descriptors; pointers/scales are refreshed each infer.
    // Only the geometry (h, w) is fixed here; the raw tensor pointers must be
    // re-bound because they point into out_bufs_ storage.
    stride_tensors_.resize(strides_.size());
    for (std::size_t i = 0; i < strides_.size(); ++i) {
      stride_tensors_[i].h = strides_[i].h;
      stride_tensors_[i].w = strides_[i].w;
    }
  }

  void infer(const cv::Mat& bgr, const InferenceConfig& config,
             std::vector<Detection>& detections, FrameTiming& timing) {
    detections.clear();
    const auto t0 = std::chrono::steady_clock::now();

    // -------------------------------------------------------------------
    // Preprocess: letterbox -> int8 NHWC RGB
    // -------------------------------------------------------------------
    // Letterbox into the reusable buffer, filling padded borders with the
    // conventional YOLO grey (114) so edge pixels are not biased.
    const LetterboxGeometry lb =
        compute_letterbox(bgr.cols, bgr.rows, in_w_, in_h_);
    const float r = lb.r;
    const int new_w = lb.new_w;
    const int new_h = lb.new_h;
    const int pad_x = lb.pad_x;
    const int pad_y = lb.pad_y;

    letterbox_buf_.setTo(cv::Scalar(114, 114, 114));
    cv::Mat roi(letterbox_buf_, cv::Rect(pad_x, pad_y, new_w, new_h));
    cv::resize(bgr, roi, cv::Size(new_w, new_h), 0, 0, cv::INTER_LINEAR);

    // BGR -> RGB + quantize to int8 NHWC.
    // scale folds 1/255 (byte -> [0,1]) with 2^fix_point (real -> int8), so a
    // byte value maps directly to its quantized int8 with rounding + clamp.
    // Channel order is reversed (BGR in, RGB out) to match model training.
    const int pixels = in_h_ * in_w_;
    const std::uint8_t* src = letterbox_buf_.ptr<std::uint8_t>(0);
    std::int8_t* dst = in_buf_.data();
    const float scale = in_scale_ / 255.0f;
    for (int i = 0; i < pixels; ++i) {
      const int idx = i * 3;
      // src BGR -> dst RGB: dst[0] from src[2], dst[2] from src[0].
      dst[idx + 0] = static_cast<std::int8_t>(
          std::clamp(static_cast<int>(std::lrintf(src[idx + 2] * scale)), -128,
                     127));
      dst[idx + 1] = static_cast<std::int8_t>(
          std::clamp(static_cast<int>(std::lrintf(src[idx + 1] * scale)), -128,
                     127));
      dst[idx + 2] = static_cast<std::int8_t>(
          std::clamp(static_cast<int>(std::lrintf(src[idx + 0] * scale)), -128,
                     127));
    }
    const auto t1 = std::chrono::steady_clock::now();

    // -------------------------------------------------------------------
    // DPU: bind TensorBuffers, execute asynchronously and wait
    // -------------------------------------------------------------------
    // TensorBuffers only wrap the preallocated in_buf_/out_bufs_ memory, so
    // they are cheap and local to this call; the underlying storage outlives
    // the job because wait() is synchronous before these locals go away.
    std::vector<std::unique_ptr<vart::TensorBuffer>> in_tbs;
    std::vector<std::unique_ptr<vart::TensorBuffer>> out_tbs;
    in_tbs.push_back(
        std::make_unique<vart::CpuFlatTensorBuffer>(in_buf_.data(), in_tensor_));
    for (std::size_t i = 0; i < out_tensors_.size(); ++i) {
      out_tbs.push_back(std::make_unique<vart::CpuFlatTensorBuffer>(
          out_bufs_[i].data(), out_tensors_[i]));
    }
    std::vector<vart::TensorBuffer*> in_ptrs = {in_tbs[0].get()};
    std::vector<vart::TensorBuffer*> out_ptrs;
    out_ptrs.reserve(out_tbs.size());
    for (auto& tb : out_tbs) out_ptrs.push_back(tb.get());

    // -1 waits indefinitely for this job to complete.
    auto job = runner_->execute_async(in_ptrs, out_ptrs);
    runner_->wait(job.first, -1);
    const auto t2 = std::chrono::steady_clock::now();

    // -------------------------------------------------------------------
    // Postprocess: decode 2-class detections + proto masks
    // -------------------------------------------------------------------
    // Re-bind each stride descriptor to the freshly written output buffers
    // and their per-tensor dequantization scales (2^-fix_point).
    for (std::size_t i = 0; i < strides_.size(); ++i) {
      const auto& st = strides_[i];
      auto& tensors = stride_tensors_[i];
      tensors.box = out_bufs_[st.box_idx].data();
      tensors.cls = out_bufs_[st.cls_idx].data();
      tensors.mask = out_bufs_[st.mask_idx].data();
      tensors.box_scale = out_scales_[st.box_idx];
      tensors.cls_scale = out_scales_[st.cls_idx];
      tensors.mask_scale = out_scales_[st.mask_idx];
    }

    const auto proto_shape =
        out_tensors_[proto_idx_]->get_shape();  // [1, 160, 160, 32]
    ProtoTensor proto;
    proto.data = out_bufs_[proto_idx_].data();
    proto.scale = out_scales_[proto_idx_];
    proto.h = proto_shape[1];
    proto.w = proto_shape[2];

    // Hand the letterbox geometry to the decoder so it can invert the
    // network-space -> frame-space mapping.
    DecodeGeometry geometry;
    geometry.in_w = in_w_;
    geometry.in_h = in_h_;
    geometry.frame_w = bgr.cols;
    geometry.frame_h = bgr.rows;
    geometry.r = r;
    geometry.new_w = new_w;
    geometry.new_h = new_h;
    geometry.pad_x = pad_x;
    geometry.pad_y = pad_y;
    geometry.conf_thresh = config.conf_thresh;
    geometry.iou_thresh = config.iou_thresh;

    decode_segmentation(stride_tensors_, proto, geometry, detections);

    const auto t3 = std::chrono::steady_clock::now();
    timing.preprocess_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
    timing.dpu_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    timing.postprocess_ms =
        std::chrono::duration<double, std::milli>(t3 - t2).count();
  }

  // Persistent state: graph/runner own the model; tensor pointers and the
  // in/out buffers are reused across frames. Declaration order matters:
  // graph_ must outlive runner_, and runner_ the tensor pointers.
  std::unique_ptr<xir::Graph> graph_;
  std::unique_ptr<vart::Runner> runner_;
  const xir::Tensor* in_tensor_ = nullptr;
  std::vector<const xir::Tensor*> out_tensors_;
  int in_h_ = 640;
  int in_w_ = 640;
  float in_scale_ = 1.0f;  // 2^fix_point for the input tensor
  std::size_t proto_idx_ = 0;
  std::vector<StrideOutputs> strides_;        // fine -> coarse (80, 40, 20)
  std::vector<StrideTensors> stride_tensors_; // pointers rebound each infer
  std::vector<std::int8_t> in_buf_;           // flat NHWC int8 input
  std::vector<std::vector<std::int8_t>> out_bufs_;  // one flat buffer/output
  std::vector<float> out_scales_;             // 2^-fix_point per output
  cv::Mat letterbox_buf_;                     // reused BGR letterbox canvas
};

DpuEngine::DpuEngine(const std::string& xmodel_path)
    : impl_(std::make_unique<Impl>(xmodel_path)) {}

DpuEngine::~DpuEngine() = default;

// Move-only: Impl is held by unique_ptr, so moves just transfer ownership.
DpuEngine::DpuEngine(DpuEngine&&) noexcept = default;
DpuEngine& DpuEngine::operator=(DpuEngine&&) noexcept = default;

// Thin forwarding shim so callers never see the vendor SDK state.
void DpuEngine::infer(const cv::Mat& bgr, const InferenceConfig& config,
                      std::vector<Detection>& detections,
                      FrameTiming& timing) {
  impl_->infer(bgr, config, detections, timing);
}

}  // namespace kv260::stream
