#pragma once

#include <vector>
#include <opencv2/core.hpp>
#include "defect_perception_node/detection_types.hpp"

namespace defect_perception {

class AnnotationRenderer {
 public:
  static void draw(cv::Mat& bgr, const std::vector<Detection>& detections);
};

}  // namespace defect_perception
