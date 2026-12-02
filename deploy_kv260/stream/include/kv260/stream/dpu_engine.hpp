#pragma once

// -----------------------------------------------------------------------------
// DPU engine (YOLOv8-seg on KV260)
// -----------------------------------------------------------------------------
// Pre-allocated 2-class YOLOv8-seg DPU runner. XIR/VART are hidden behind a
// pimpl so this header stays free of vendor SDK includes. All graph, runner
// and tensor-buffer state lives in Impl (see dpu_engine.cpp); this header only
// exposes construction and a single infer() call.
//
// One call to infer() performs the whole per-frame data path:
//   letterbox + int8 quantization -> DPU execute -> DFL/NMS/mask decode.
// Timing is split into preprocess / DPU / postprocess and written to `timing`.

#include <memory>
#include <string>
#include <vector>

#include "kv260/stream/config.hpp"
#include "kv260/stream/core.hpp"

namespace kv260::stream {

class DpuEngine {
 public:
  explicit DpuEngine(const std::string& xmodel_path);
  ~DpuEngine();

  DpuEngine(const DpuEngine&) = delete;
  DpuEngine& operator=(const DpuEngine&) = delete;
  DpuEngine(DpuEngine&&) noexcept;
  DpuEngine& operator=(DpuEngine&&) noexcept;

  // Runs one frame: clears `detections` and refills it in the original frame
  // coordinate space, and overwrites the three `timing` fields.
  void infer(const cv::Mat& bgr, const InferenceConfig& config,
             std::vector<Detection>& detections, FrameTiming& timing);

 private:
  // Opaque definition in dpu_engine.cpp; holds all XIR/VART objects.
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace kv260::stream
