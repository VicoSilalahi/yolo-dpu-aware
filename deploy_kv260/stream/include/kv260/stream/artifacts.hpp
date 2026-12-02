#pragma once

// -----------------------------------------------------------------------------
// Artifact pipeline: snapshots, --save-video, --stream-udp and rate limiting.
//
// This is the only component that writes files or opens GStreamer/VideoWriter
// outputs. It is intentionally PIMPL'd: OpenCV/FFmpeg/GStreamer writer details
// and the mutable timestamp state stay out of the public header. It is not
// copyable because it owns live writers. All calls are expected from the single
// pipeline thread, so there is no internal synchronisation.
// -----------------------------------------------------------------------------

#include <memory>

#include "kv260/stream/config.hpp"
#include "kv260/stream/core.hpp"

namespace kv260::stream {

class ArtifactPipeline {
 public:
  explicit ArtifactPipeline(const ArtifactConfig& config);
  ~ArtifactPipeline();

  // Owns external resources (writers); copying would duplicate handles.
  ArtifactPipeline(const ArtifactPipeline&) = delete;
  ArtifactPipeline& operator=(const ArtifactPipeline&) = delete;

  // Process one frame. `frame` is the clean (unannotated) BGR image and
  // `result` supplies detections and the new-unique flags. Annotated copies
  // are made internally only when an output needs them.
  void write(const cv::Mat& frame, const FrameResult& result);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace kv260::stream
