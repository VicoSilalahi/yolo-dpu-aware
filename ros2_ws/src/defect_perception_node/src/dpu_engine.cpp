#include "defect_perception_node/dpu_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/imgproc.hpp>

#ifdef ENABLE_DPU
#include <vart/experimental/runner_helper.hpp>
#include <vart/runner.hpp>
#include <xir/graph/graph.hpp>
#include <xir/tensor/tensor.hpp>
#include <xir/util/any.hpp>

#include "defect_perception_node/letterbox.hpp"
#include "defect_perception_node/seg_decoder.hpp"
#endif

namespace defect_perception {

#ifdef ENABLE_DPU
namespace {

// Vitis AI int8 <-> float convention: real = int8 * 2^-fix_point.
// Input quantization uses 2^+fix_point; output dequantization uses 2^-fix_point.
int fix_point_of(const xir::Tensor* tensor) {
  return tensor->has_attr("fix_point") ? tensor->get_attr<int>("fix_point") : 0;
}

float scale_of(const xir::Tensor* tensor) {
  return std::ldexp(1.0f, -fix_point_of(tensor));
}

struct StrideOutputs {
  int h = 0;
  int w = 0;
  int box_idx = -1;
  int cls_idx = -1;
  int mask_idx = -1;
};

}  // namespace

struct DpuEngine::Impl {
  explicit Impl(const std::string& xmodel_path) {
    // Locate the DPU-accelerated child subgraph inside the XIR graph.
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
      throw std::runtime_error("No DPU subgraph found in " + xmodel_path);
    }

    runner_ = vart::Runner::create_runner(dpu_subgraph, "run");
    auto in_tensors = runner_->get_input_tensors();
    out_tensors_ = runner_->get_output_tensors();
    if (in_tensors.size() != 1 || out_tensors_.size() != 10) {
      throw std::runtime_error("Expected 1 input and 10 output tensors for YOLOv8-seg");
    }

    in_tensor_ = in_tensors[0];
    const auto in_shape = in_tensor_->get_shape();
    in_h_ = in_shape[1];
    in_w_ = in_shape[2];
    in_scale_ = std::ldexp(1.0f, fix_point_of(in_tensor_));
    const float norm_scale = in_scale_ / 255.0f;
    for (int v = 0; v < 256; ++v) {
      int q = static_cast<int>(std::lrint(static_cast<float>(v) * norm_scale));
      in_lut_[v] = static_cast<std::int8_t>(std::clamp(q, -128, 127));
    }

    // Pre-allocate I/O buffers and TensorBuffers once to avoid per-frame allocations.
    in_buf_.resize(static_cast<std::size_t>(in_h_) * in_w_ * 3);
    letterbox_bgr_.create(in_h_, in_w_, CV_8UC3);
    in_tb_ = vart::alloc_cpu_flat_tensor_buffer(in_tensor_);

    out_bufs_.resize(out_tensors_.size());
    out_scales_.resize(out_tensors_.size());
    out_tbs_.reserve(out_tensors_.size());
    out_ptrs_.reserve(out_tensors_.size());
    std::map<int, StrideOutputs> stride_map;

    for (std::size_t i = 0; i < out_tensors_.size(); ++i) {
      const auto* t = out_tensors_[i];
      const auto shape = t->get_shape();
      out_scales_[i] = scale_of(t);
      out_bufs_[i].resize(t->get_element_num());
      out_tbs_.push_back(vart::alloc_cpu_flat_tensor_buffer(t));
      out_ptrs_.push_back(out_tbs_.back().get());

      const int h = shape[1];
      const int w = shape[2];
      const int c = shape[3];
      if (h == in_h_ / 4 && c == 32) {
        proto_idx_ = i;
        proto_h_ = h;
        proto_w_ = w;
      } else {
        auto& so = stride_map[h];
        so.h = h;
        so.w = w;
        if (c == 64) {
          so.box_idx = static_cast<int>(i);
        } else if (c == 2) {
          so.cls_idx = static_cast<int>(i);
        } else if (c == 32) {
          so.mask_idx = static_cast<int>(i);
        }
      }
    }
    if (proto_idx_ == static_cast<std::size_t>(-1)) {
      throw std::runtime_error("Missing proto output tensor in " + xmodel_path);
    }
    for (const auto& [_, so] : stride_map) {
      if (so.box_idx < 0 || so.cls_idx < 0 || so.mask_idx < 0) {
        throw std::runtime_error(
            "Model output channels mismatch (expected 2-class concrete xmodel: c=64,2,32) in " +
            xmodel_path);
      }
      strides_.push_back(so);
    }
  }

  void infer(const cv::Mat& bgr, const InferenceConfig& config,
             std::vector<Detection>& detections) {
    // 1. Letterbox resize (grey=114 padding) + BGR->RGB + int8 quantization.
    // Input is normalized to [0, 1] then scaled by 2^fix_point and clamped to [-128, 127].
    const auto lb = compute_letterbox(bgr.cols, bgr.rows, in_w_, in_h_);
    letterbox_bgr_.setTo(cv::Scalar(114, 114, 114));
    cv::Mat resized;
    cv::resize(bgr, resized, cv::Size(lb.new_w, lb.new_h));
    resized.copyTo(letterbox_bgr_(cv::Rect(lb.pad_x, lb.pad_y, lb.new_w, lb.new_h)));

    cv::Mat rgb;
    cv::cvtColor(letterbox_bgr_, rgb, cv::COLOR_BGR2RGB);

    const std::uint8_t* src = rgb.ptr<std::uint8_t>();
    const std::size_t n = in_buf_.size();
    for (std::size_t i = 0; i < n; ++i) {
      in_buf_[i] = in_lut_[src[i]];
    }

    std::memcpy(reinterpret_cast<void*>(in_tb_->data().first),
                in_buf_.data(), in_buf_.size());

    // 2. Run synchronous DPU inference via VART async API.
    auto job = runner_->execute_async({in_tb_.get()}, out_ptrs_);
    runner_->wait(job.first, -1);

    for (std::size_t i = 0; i < out_tensors_.size(); ++i) {
      std::memcpy(out_bufs_[i].data(),
                  reinterpret_cast<const void*>(out_tbs_[i]->data().first),
                  out_bufs_[i].size());
    }

    std::vector<StrideTensors> stride_tensors;
    stride_tensors.reserve(strides_.size());
    for (const auto& so : strides_) {
      StrideTensors st;
      st.h = so.h;
      st.w = so.w;
      st.box = out_bufs_[so.box_idx].data();
      st.cls = out_bufs_[so.cls_idx].data();
      st.mask = out_bufs_[so.mask_idx].data();
      st.box_scale = out_scales_[so.box_idx];
      st.cls_scale = out_scales_[so.cls_idx];
      st.mask_scale = out_scales_[so.mask_idx];
      stride_tensors.push_back(st);
    }

    ProtoTensor proto;
    proto.data = out_bufs_[proto_idx_].data();
    proto.scale = out_scales_[proto_idx_];
    proto.h = proto_h_;
    proto.w = proto_w_;

    DecodeGeometry geom;
    geom.in_w = in_w_;
    geom.in_h = in_h_;
    geom.frame_w = bgr.cols;
    geom.frame_h = bgr.rows;
    geom.r = lb.r;
    geom.new_w = lb.new_w;
    geom.new_h = lb.new_h;
    geom.pad_x = lb.pad_x;
    geom.pad_y = lb.pad_y;
    geom.conf_thresh = config.conf_thresh;
    geom.iou_thresh = config.iou_thresh;

    // 3. Decode DFL boxes, NMS, and proto masks into original frame coordinates.
    decode_segmentation(stride_tensors, proto, geom, detections);
  }

  std::unique_ptr<xir::Graph> graph_;
  std::unique_ptr<vart::Runner> runner_;
  const xir::Tensor* in_tensor_ = nullptr;
  std::vector<const xir::Tensor*> out_tensors_;
  std::unique_ptr<vart::TensorBuffer> in_tb_;
  std::vector<std::unique_ptr<vart::TensorBuffer>> out_tbs_;
  std::vector<vart::TensorBuffer*> out_ptrs_;
  int in_h_ = 640;
  int in_w_ = 640;
  float in_scale_ = 1.0f;
  std::int8_t in_lut_[256]{};
  cv::Mat letterbox_bgr_;
  std::vector<std::int8_t> in_buf_;
  std::vector<std::vector<std::int8_t>> out_bufs_;
  std::vector<float> out_scales_;
  std::vector<StrideOutputs> strides_;
  std::size_t proto_idx_ = static_cast<std::size_t>(-1);
  int proto_h_ = 160;
  int proto_w_ = 160;
};

DpuEngine::DpuEngine(const std::string& xmodel_path)
    : impl_(std::make_unique<Impl>(xmodel_path)) {}
DpuEngine::~DpuEngine() = default;
void DpuEngine::infer(const cv::Mat& bgr, const InferenceConfig& config,
                      std::vector<Detection>& detections) {
  impl_->infer(bgr, config, detections);
}
bool DpuEngine::is_stub() const { return false; }

#else  // ENABLE_DPU not defined (x86_64 stub fallback)

struct DpuEngine::Impl {
  explicit Impl(const std::string&) {}
};

DpuEngine::DpuEngine(const std::string& xmodel_path)
    : impl_(std::make_unique<Impl>(xmodel_path)) {}
DpuEngine::~DpuEngine() = default;
void DpuEngine::infer(const cv::Mat&, const InferenceConfig&,
                      std::vector<Detection>& detections) {
  detections.clear();
}
bool DpuEngine::is_stub() const { return true; }

#endif

}  // namespace defect_perception
