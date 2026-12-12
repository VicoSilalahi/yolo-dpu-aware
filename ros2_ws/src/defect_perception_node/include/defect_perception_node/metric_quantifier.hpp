#pragma once

#include <opencv2/core.hpp>

namespace defect_perception {

struct DefectPhysicalMetrics {
  float centroid_x_px = 0.0f;
  float centroid_y_px = 0.0f;
  float length_cm = 0.0f;
  float orientation_deg = 0.0f;
  float area_cm2 = 0.0f;
};

class MetricQuantifier {
 public:
  /// Computes physical defect dimensions from a binary CV_8U mask,
  /// compensating for oblique viewing angle cos(tilt_angle_rad).
  static DefectPhysicalMetrics quantify(const cv::Mat& mask,
                                        const cv::Rect2f& fallback_bbox,
                                        float gsd_mm_per_px,
                                        float tilt_angle_rad);
};

}  // namespace defect_perception
