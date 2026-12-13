#include "defect_perception_node/metric_quantifier.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <opencv2/imgproc.hpp>

namespace defect_perception {

DefectPhysicalMetrics MetricQuantifier::quantify(const cv::Mat& mask,
                                                 const cv::Rect2f& fallback_bbox,
                                                 float gsd_mm_per_px,
                                                 float tilt_angle_rad) {
  DefectPhysicalMetrics m;
  // Guard against cos(tilt) -> 0 at extreme oblique angles.
  const float cos_tilt = std::max(std::cos(tilt_angle_rad), 0.1f);

  if (mask.empty()) {
    m.centroid_x_px = fallback_bbox.x + 0.5f * fallback_bbox.width;
    m.centroid_y_px = fallback_bbox.y + 0.5f * fallback_bbox.height;
    return m;
  }

  // Crop to bbox ROI so OpenCV only scans pixels inside the detection box.
  const int rx = std::clamp(static_cast<int>(std::floor(fallback_bbox.x)), 0, mask.cols - 1);
  const int ry = std::clamp(static_cast<int>(std::floor(fallback_bbox.y)), 0, mask.rows - 1);
  const int rx2 = std::clamp(static_cast<int>(std::ceil(fallback_bbox.x + fallback_bbox.width)), rx + 1, mask.cols);
  const int ry2 = std::clamp(static_cast<int>(std::ceil(fallback_bbox.y + fallback_bbox.height)), ry + 1, mask.rows);
  const cv::Rect roi(rx, ry, rx2 - rx, ry2 - ry);
  const cv::Mat roi_mask = mask(roi);

  std::vector<cv::Point> pts;
  cv::findNonZero(roi_mask, pts);
  if (pts.empty()) {
    m.centroid_x_px = fallback_bbox.x + 0.5f * fallback_bbox.width;
    m.centroid_y_px = fallback_bbox.y + 0.5f * fallback_bbox.height;
    return m;
  }

  // Physical area (cm^2): 1 cm^2 = 100 mm^2, foreshortening compensated by 1/cos(tilt).
  m.area_cm2 = static_cast<float>(pts.size()) *
               (gsd_mm_per_px * gsd_mm_per_px) / (100.0f * cos_tilt);

  double sum_x = 0.0;
  double sum_y = 0.0;
  for (const auto& pt : pts) {
    sum_x += pt.x;
    sum_y += pt.y;
  }
  m.centroid_x_px = static_cast<float>(rx + sum_x / pts.size());
  m.centroid_y_px = static_cast<float>(ry + sum_y / pts.size());

  // Major-axis length (cm) and orientation (deg) from minimum-area rotated bounding box.
  // OpenCV minAreaRect() reports width/height arbitrarily; if width < height, add 90 deg so angle tracks the major axis.
  if (pts.size() >= 3) {
    cv::RotatedRect rr = cv::minAreaRect(pts);
    float major_px = std::max(rr.size.width, rr.size.height);
    float angle_deg = rr.angle;
    if (rr.size.width < rr.size.height) {
      angle_deg += 90.0f;
    }
    m.length_cm = major_px * gsd_mm_per_px / (10.0f * cos_tilt);
    m.orientation_deg = angle_deg;
  } else {
    float major_px = std::max(fallback_bbox.width, fallback_bbox.height);
    m.length_cm = major_px * gsd_mm_per_px / (10.0f * cos_tilt);
    m.orientation_deg = 0.0f;
  }

  return m;
}

}  // namespace defect_perception
