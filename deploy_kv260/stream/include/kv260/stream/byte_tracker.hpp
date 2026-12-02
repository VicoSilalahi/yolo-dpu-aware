#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include <opencv2/core.hpp>

namespace kv260::stream {

// -----------------------------------------------------------------------------
// ByteTracker
// -----------------------------------------------------------------------------
// Lightweight, zero-dependency ByteTrack-style multi-object tracker.
//
// Per frame it performs two-stage same-class IoU association:
//   1. active tracks vs. high-confidence detections,
//   2. remaining tracks vs. low-confidence detections.
// High-confidence detections that match nothing spawn new tracks; low-confidence
// detections never spawn tracks (they only keep an existing track alive).
//
// The tracker is fully synchronous and single-threaded: update() mutates the
// internal track list and the id/unique counters. It must not be shared between
// threads without external locking.
//
// Definitions used throughout:
//   * hits            total matches accumulated by a track (never reset).
//   * confirmed       a track with hits >= min_hits; only confirmed tracks are
//                     eligible to be counted as a unique defect.
//   * emitted_unique  set the first time a confirmed track is reported, so the
//                     same physical defect is counted once even if it disappears
//                     and reappears as the same track.
//   * unique_total    monotonic count of tracks that have ever become unique.
// -----------------------------------------------------------------------------
class ByteTracker {
 public:
  struct Config {
    float high_conf = 0.35f;   // Detections at/above this enter stage 1.
    float low_conf = 0.15f;    // Detections in [low_conf, high_conf) enter stage 2.
    float iou_thresh = 0.25f;  // Minimum IoU for any association.
    int min_hits = 3;          // Matches required before a track is confirmed.
    int max_age = 15;          // Max consecutive misses before a track is pruned.
  };

  // Public view of one live track on the current frame.
  struct TrackedObject {
    std::uint64_t track_id = 0;
    int class_id = 0;
    float confidence = 0.0f;
    cv::Rect2f box;
    bool is_new_unique = false;  // True only on the frame this track was first
                                 // confirmed and counted into unique_total.
  };

  ByteTracker() : cfg_() {}
  explicit ByteTracker(const Config& cfg) : cfg_(cfg) {}

  // Consume one frame of detections (anything exposing class_id, confidence,
  // x1/y1/x2/y2) and return the tracks visible after this update. Only tracks
  // updated on this frame are returned.
  template <typename DetT>
  std::vector<TrackedObject> update(const std::vector<DetT>& detections) {
    // 1. Predict next box position using smoothed velocity. Every existing
    //    track coasts forward by its velocity and ages by one frame.
    for (auto& t : tracks_) {
      t.box.x += t.vx;
      t.box.y += t.vy;
      t.time_since_update++;
    }

    // 2. Partition detections into high-conf and low-conf indices. Detections
    //    below low_conf are dropped entirely.
    std::vector<std::size_t> high_idx, low_idx;
    for (std::size_t i = 0; i < detections.size(); ++i) {
      if (detections[i].confidence >= cfg_.high_conf) {
        high_idx.push_back(i);
      } else if (detections[i].confidence >= cfg_.low_conf) {
        low_idx.push_back(i);
      }
    }

    std::vector<bool> track_matched(tracks_.size(), false);
    std::vector<bool> det_matched(detections.size(), false);

    // 3. Stage 1: match active tracks with high-confidence detections.
    associate(detections, high_idx, track_matched, det_matched);

    // 4. Stage 2: match remaining tracks with low-confidence detections.
    //    This recovers tracks whose detection score dipped for a frame.
    associate(detections, low_idx, track_matched, det_matched);

    // 5. Spawn new tracks for unmatched high-conf detections. Tentative tracks
    //    are confirmed immediately only when min_hits <= 1.
    for (std::size_t idx : high_idx) {
      if (det_matched[idx]) continue;
      const auto& d = detections[idx];
      Track t;
      t.id = next_id_++;
      t.class_id = d.class_id;
      t.confidence = d.confidence;
      t.box = cv::Rect2f(d.x1, d.y1, d.x2 - d.x1, d.y2 - d.y1);
      t.hits = 1;
      t.time_since_update = 0;
      t.confirmed = (cfg_.min_hits <= 1);
      tracks_.push_back(t);
    }

    // 6. Prune tracks that have been unseen for more than max_age frames.
    tracks_.erase(
        std::remove_if(tracks_.begin(), tracks_.end(),
                       [this](const Track& t) {
                         return t.time_since_update > cfg_.max_age;
                       }),
        tracks_.end());

    // 7. Emit tracks updated on this frame. A confirmed track is counted as a
    //    unique defect exactly once (emitted_unique latches), which bumps
    //    unique_total_ and flags is_new_unique for downstream consumers.
    std::vector<TrackedObject> out;
    for (auto& t : tracks_) {
      if (t.time_since_update != 0) continue;
      bool newly_unique = false;
      if (t.confirmed && !t.emitted_unique) {
        t.emitted_unique = true;
        newly_unique = true;
        unique_total_++;
      }
      TrackedObject obj;
      obj.track_id = t.id;
      obj.class_id = t.class_id;
      obj.confidence = t.confidence;
      obj.box = t.box;
      obj.is_new_unique = newly_unique;
      out.push_back(obj);
    }
    return out;
  }

  // Monotonic number of tracks that have ever become unique in this run.
  std::uint64_t unique_total() const { return unique_total_; }

 private:
  // Internal mutable track state. `vx`/`vy` are the smoothed per-frame box
  // displacement used for prediction.
  struct Track {
    std::uint64_t id = 0;
    int class_id = 0;
    float confidence = 0.0f;
    cv::Rect2f box;
    float vx = 0.0f;
    float vy = 0.0f;
    int hits = 0;
    int time_since_update = 0;
    bool confirmed = false;
    bool emitted_unique = false;
  };

  static float iou(const cv::Rect2f& a, const cv::Rect2f& b) {
    const float inter = (a & b).area();
    if (inter <= 0.0f) return 0.0f;
    const float uni = a.area() + b.area() - inter;
    return (uni > 0.0f) ? (inter / uni) : 0.0f;
  }

  // One association pass: build all same-class IoU pairs above threshold, sort
  // them greedily by descending score, then accept pairs whose track and
  // detection are still unmatched. Accepted matches update the track's box and
  // confidence, blend velocity with a 50/50 exponential smoothing, and confirm
  // the track once it reaches min_hits.
  template <typename DetT>
  void associate(const std::vector<DetT>& detections,
                 const std::vector<std::size_t>& det_indices,
                 std::vector<bool>& track_matched,
                 std::vector<bool>& det_matched) {
    struct Pair {
      float score;
      std::size_t t_idx;
      std::size_t d_idx;
    };
    std::vector<Pair> pairs;
    for (std::size_t ti = 0; ti < tracks_.size(); ++ti) {
      if (track_matched[ti]) continue;
      for (std::size_t di : det_indices) {
        if (det_matched[di]) continue;
        if (tracks_[ti].class_id != detections[di].class_id) continue;
        const auto& d = detections[di];
        const cv::Rect2f dbox(d.x1, d.y1, d.x2 - d.x1, d.y2 - d.y1);
        const float score = iou(tracks_[ti].box, dbox);
        if (score >= cfg_.iou_thresh) {
          pairs.push_back({score, ti, di});
        }
      }
    }
    std::sort(pairs.begin(), pairs.end(),
              [](const Pair& a, const Pair& b) { return a.score > b.score; });

    for (const auto& p : pairs) {
      if (track_matched[p.t_idx] || det_matched[p.d_idx]) continue;
      track_matched[p.t_idx] = true;
      det_matched[p.d_idx] = true;

      auto& t = tracks_[p.t_idx];
      const auto& d = detections[p.d_idx];
      const cv::Rect2f new_box(d.x1, d.y1, d.x2 - d.x1, d.y2 - d.y1);
      const float dx = new_box.x - t.box.x;
      const float dy = new_box.y - t.box.y;
      t.vx = 0.5f * t.vx + 0.5f * dx;
      t.vy = 0.5f * t.vy + 0.5f * dy;
      t.box = new_box;
      t.confidence = d.confidence;
      t.hits++;
      t.time_since_update = 0;
      if (t.hits >= cfg_.min_hits) {
        t.confirmed = true;
      }
    }
  }

  Config cfg_;
  std::vector<Track> tracks_;
  std::uint64_t next_id_ = 1;
  std::uint64_t unique_total_ = 0;
};

}  // namespace kv260::stream
