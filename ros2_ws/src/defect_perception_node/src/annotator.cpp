#include "defect_perception_node/annotator.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>

#include <opencv2/imgproc.hpp>

namespace defect_perception {

void AnnotationRenderer::draw(cv::Mat& bgr,
                              const std::vector<Detection>& detections) {
  cv::Mat overlay = bgr.clone();
  for (const auto& d : detections) {
    const cv::Scalar color =
        (d.class_id == 0) ? cv::Scalar(0, 165, 255) : cv::Scalar(0, 0, 255);
    if (!d.mask.empty()) {
      overlay.setTo(color, d.mask);
    }

    cv::rectangle(bgr, d.bbox, color, 2);

    std::ostringstream oss;
    oss << d.class_name << " " << std::fixed << std::setprecision(2)
        << d.confidence;
    const int label_y = std::max(15, static_cast<int>(d.bbox.y) - 6);
    cv::putText(bgr, oss.str(),
                cv::Point(static_cast<int>(d.bbox.x), label_y),
                cv::FONT_HERSHEY_SIMPLEX, 0.55, color, 2);
  }
  cv::addWeighted(overlay, 0.4, bgr, 0.6, 0.0, bgr);
}

}  // namespace defect_perception
