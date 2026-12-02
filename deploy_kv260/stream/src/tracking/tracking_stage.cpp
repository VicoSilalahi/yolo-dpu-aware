#include "kv260/stream/tracking_stage.hpp"

#include <cmath>
#include <utility>
#include <vector>

#include "kv260/stream/byte_tracker.hpp"

namespace kv260::stream {

// -----------------------------------------------------------------------------
// TrackingStage
// -----------------------------------------------------------------------------
// This stage bridges the tracker's minimal TrackedObject view and the richer
// Detection type used downstream. Inference provides masks and exact pixel
// areas; the tracker does not carry them, so update() re-associates each emitted
// track with the raw detection it came from.
//
// Ownership/threading: the FrameResult passed to update() is mutated in place
// and is not shared. The tracker holds all cross-frame state inside this
// instance, so exactly one thread may drive a TrackingStage at a time.
// -----------------------------------------------------------------------------

TrackingStage::TrackingStage() : TrackingStage(TrackerConfig{}) {}

// Copy only the tracker-relevant tuning fields into ByteTracker::Config; the
// two config types are kept separate so callers do not depend on the tracker's
// internal layout.
TrackingStage::TrackingStage(const TrackerConfig& config) : tracker_() {
  ByteTracker::Config cfg;
  cfg.high_conf = config.high_conf;
  cfg.low_conf = config.low_conf;
  cfg.iou_thresh = config.iou_thresh;
  cfg.min_hits = config.min_hits;
  cfg.max_age = config.max_age;
  tracker_ = ByteTracker(cfg);
}

void TrackingStage::update(FrameResult& res) {
  // Move the raw detections aside; the tracker only needs their boxes/scores.
  auto tracked = tracker_.update(res.detections);
  std::vector<Detection> prev = std::move(res.detections);
  res.detections.clear();
  for (const auto& t : tracked) {
    // Rebuild a Detection from the tracker's box. Tracked boxes can be slightly
    // predicted/smoothed, so this is not bit-identical to the raw detection.
    Detection d;
    d.class_id = t.class_id;
    d.confidence = t.confidence;
    d.x1 = t.box.x;
    d.y1 = t.box.y;
    d.x2 = t.box.x + t.box.width;
    d.y2 = t.box.y + t.box.height;
    d.cx = 0.5f * (d.x1 + d.x2);
    d.cy = 0.5f * (d.y1 + d.y2);
    d.track_id = t.track_id;
    d.is_new_unique = t.is_new_unique;
    // Preserve decoded segmentation mask & exact area from best matching
    // detection.
    //
    // The tracker matches by IoU and may have applied a small velocity
    // prediction, so we cannot look the detection up by index. Instead we match
    // on class plus the top-left corner, which the current tracker leaves
    // unchanged on a match (it assigns the detection box verbatim). The
    // tolerance is a numerical guard rather than a spatial search. Because the
    // loop takes the first hit, duplicate boxes of the same class are inherently
    // ambiguous.
    for (const auto& p : prev) {
      if (p.class_id == d.class_id && std::abs(p.x1 - d.x1) < 1e-2f &&
          std::abs(p.y1 - d.y1) < 1e-2f) {
        d.mask = p.mask;
        d.area_px = p.area_px;
        break;
      }
    }
    // Fallback for tracks that had no exact raw-box match (or detections that
    // carried no mask): approximate the area with the box area so downstream
    // reporting still has a non-zero value. Note this overestimates for
    // irregular defects and is not a true mask pixel count.
    if (d.area_px == 0) {
      d.area_px = static_cast<int>(t.box.width * t.box.height);
    }
    res.detections.push_back(std::move(d));
  }
  // unique_total is a run-wide monotonic counter owned by the tracker, not a
  // per-frame count.
  res.unique_total = tracker_.unique_total();
}

}  // namespace kv260::stream
