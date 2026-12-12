#pragma once

#include <string>
#include <vector>
#include <opencv2/core.hpp>

namespace defect_perception {

struct InferenceConfig {
  float conf_thresh = 0.25f;
  float iou_thresh = 0.45f;
  std::vector<std::string> class_names = {"crack", "spalling"};
};

struct Detection {
  int class_id = 0;
  std::string class_name;
  float confidence = 0.0f;
  cv::Rect2f bbox;
  cv::Mat mask;  // Binary CV_8U mask at original frame size
};

}  // namespace defect_perception
