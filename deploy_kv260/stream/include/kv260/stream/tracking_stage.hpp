#pragma once

// -----------------------------------------------------------------------------
// Tracking stage: wraps ByteTracker and preserves mask/area metadata.
//
// Inference emits raw detections; this stage converts them into persistent
// tracks and writes the tracked objects back into the same FrameResult. It is
// stateful across frames (the tracker owns the track list) and is deliberately
// used by a single thread. The class is non-copyable in practice because
// ByteTracker carries mutable state and identity counters.
// -----------------------------------------------------------------------------

#include "kv260/stream/byte_tracker.hpp"
#include "kv260/stream/config.hpp"
#include "kv260/stream/core.hpp"

namespace kv260::stream {

class TrackingStage {
 public:
  TrackingStage();
  explicit TrackingStage(const TrackerConfig& config);

  // Replace result.detections with the currently visible tracks, re-attach
  // masks/areas from the matching raw detections, and set result.unique_total.
  // Single-threaded: the caller must not call this concurrently for one
  // instance, and no locking is performed.
  void update(FrameResult& result);

 private:
  ByteTracker tracker_;
};

}  // namespace kv260::stream
