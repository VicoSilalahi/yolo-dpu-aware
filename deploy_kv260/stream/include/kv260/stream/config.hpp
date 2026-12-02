#pragma once

// -----------------------------------------------------------------------------
// Configuration structs for the streaming runner.
//
// One struct per pipeline stage; StreamConfig aggregates them. Defaults mirror
// the original single-file implementation and its CLI flags (see cli.cpp), so
// code that constructs StreamConfig{} without a CLI gets the documented
// behaviour. Each field notes the flag that overrides it in parentheses.
// -----------------------------------------------------------------------------

#include <string>

namespace kv260::stream {

// Where frames come from (--source). Interpreted by make_frame_source: all-
// digits means a camera index, "realsense" selects the RealSense backend, and
// anything else is tried as a video/URL then as an image glob.
struct SourceConfig {
  std::string source;  // --source; required.
};

// Object-detection inference (model path is the first positional argument).
struct InferenceConfig {
  std::string model_path;       // Positional <model.xmodel>; required.
  float conf_thresh = 0.25f;    // --conf: minimum detection score.
  float iou_thresh = 0.45f;     // --iou: NMS IoU threshold.
};

// ByteTrack-style tracker. Disabled unless --track is given, which is why
// `enabled` defaults to false even though the thresholds have sensible values.
struct TrackerConfig {
  bool enabled = false;       // --track.
  float high_conf = 0.35f;    // First association pass threshold (intentional).
  float low_conf = 0.15f;     // Second-chance association threshold (intentional).
  float iou_thresh = 0.25f;   // Minimum IoU to associate a detection to a track.
  int min_hits = 3;           // Hits before a track is confirmed/emitted as unique.
  int max_age = 15;           // Frames a track may go unmatched before pruning.
};

// Result publishing (--json-out/--no-json, --zmq-pub, --export-masks).
struct OutputConfig {
  bool json_out = true;          // --json-out / --no-json; stdout is on by default.
  std::string zmq_endpoint;      // --zmq-pub; empty disables the ZMQ sink.
  bool export_masks = false;     // --export-masks: send masks on every frame instead
                                 // of only when a detection is newly unique.
};

// On-disk and streaming artifacts (--save-snapshots, --save-video,
// --stream-udp, --stream-scale, --stream-fps).
struct ArtifactConfig {
  std::string save_snapshots;           // --save-snapshots <dir>.
  std::string save_video;               // --save-video <path>.
  std::string stream_udp;               // --stream-udp <host:port>.
  float stream_scale = 0.5f;            // --stream-scale (intentionally <1 to save bandwidth).
  int stream_fps = 10;                  // --stream-fps: UDP rate limit (intentionally low).
};

// Whole-run configuration. `report_interval_s` is 0 by default, meaning the
// periodic [report] line is disabled; --report-interval enables it.
struct StreamConfig {
  InferenceConfig inference;
  SourceConfig source;
  TrackerConfig tracker;
  OutputConfig output;
  ArtifactConfig artifacts;
  double report_interval_s = 0.0;  // --report-interval <seconds>.
};

}  // namespace kv260::stream
