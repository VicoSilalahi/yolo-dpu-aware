#pragma once

// -----------------------------------------------------------------------------
// Annotation renderer (internal header).
//
// Stateless helper that draws detections onto a BGR frame in place. It is
// separated from ArtifactPipeline so the drawing policy can be tested/reused
// without touching writers. Callers pass a frame they own (typically a clone),
// because draw() mutates it.
// -----------------------------------------------------------------------------

#include <vector>

#include "kv260/stream/core.hpp"

namespace kv260::stream {

class AnnotationRenderer {
 public:
  // Draw all detection masks/boxes/labels onto `bgr`, which must be CV_8UC3 in
  // original-frame coordinates. Returns by mutating `bgr`.
  static void draw(cv::Mat& bgr, const std::vector<Detection>& detections);
};

}  // namespace kv260::stream
