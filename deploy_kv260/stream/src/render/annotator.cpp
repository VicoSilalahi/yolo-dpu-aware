#include "annotator.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>

#include <opencv2/imgproc.hpp>
#include <opencv2/opencv.hpp>

namespace kv260::stream {

// -----------------------------------------------------------------------------
// Drawing policy
// -----------------------------------------------------------------------------
// Colours follow the class-id mapping: crack (0) is orange, spalling (1) is red,
// both in BGR order. Masks are painted onto a separate overlay clone so the
// final cv::addWeighted can composite them at 40% while the original frame
// contributes 60%; boxes and labels are drawn onto the frame itself but are
// still blended by that same final pass, so they remain legible but slightly
// dimmed.
//
// Label format is "#<track_id> <class_name> <confidence>" when a track id is
// present, otherwise "<class_name> <confidence>". Confidence is fixed to two
// decimals. Labels are nudged above the box but clamped to y >= 15 so text near
// the top edge is not clipped off-screen.
void AnnotationRenderer::draw(cv::Mat& bgr,
                              const std::vector<Detection>& detections) {
  cv::Mat overlay = bgr.clone();
  for (const auto& d : detections) {
    const cv::Scalar color =
        (d.class_id == 0) ? cv::Scalar(0, 165, 255) : cv::Scalar(0, 0, 255);
    // The mask is already a binary CV_8U image in frame coordinates, so setTo
    // uses it directly as a paint stencil.
    if (!d.mask.empty()) {
      overlay.setTo(color, d.mask);
    }
    cv::rectangle(bgr, cv::Point2f(d.x1, d.y1), cv::Point2f(d.x2, d.y2), color,
                  2);
    std::ostringstream label;
    if (d.track_id > 0) label << "#" << d.track_id << " ";
    label << kClassNames[d.class_id] << " " << std::fixed << std::setprecision(2)
          << d.confidence;
    cv::putText(bgr, label.str(), cv::Point2f(d.x1, std::max(15.0f, d.y1 - 5.0f)),
                cv::FONT_HERSHEY_SIMPLEX, 0.55, color, 2);
  }
  cv::addWeighted(overlay, 0.4, bgr, 0.6, 0.0, bgr);
}

}  // namespace kv260::stream
