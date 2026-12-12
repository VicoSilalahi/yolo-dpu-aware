#pragma once

#include <memory>
#include <string>
#include <vector>
#include <opencv2/core.hpp>
#include "defect_perception_node/detection_types.hpp"

namespace defect_perception {

class DpuEngine {
 public:
  explicit DpuEngine(const std::string& xmodel_path);
  ~DpuEngine();

  DpuEngine(const DpuEngine&) = delete;
  DpuEngine& operator=(const DpuEngine&) = delete;

  void infer(const cv::Mat& bgr, const InferenceConfig& config,
             std::vector<Detection>& detections);

  bool is_stub() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace defect_perception
