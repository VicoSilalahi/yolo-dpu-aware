#pragma once

// -----------------------------------------------------------------------------
// Core value types and constants shared by the KV260 streaming pipeline.
//
// This header is deliberately dependency-light (OpenCV core plus the standard
// library) and defines the data contract that every stage operates on:
//   * the detection model's fixed class/mask layout,
//   * Detection (one decoded object, in pixels of the original frame),
//   * FrameTiming / FrameResult (a frame's inference output and counters),
//   * VideoFrame (one input image plus its capture timestamp).
//
// The two central types form a simple ownership contract:
//   * VideoFrame is produced by a FrameSource. Its pixels are owned by the
//     source and remain valid only until the next next() call; inference
//     borrows them as a const cv::Mat.
//   * FrameResult is produced by inference, may be mutated in place by tracking,
//     then is read by sinks and artifacts. Consumers must not retain references
//     to its buffers after the loop iteration ends.
// There is no hidden threading in these types; the whole pipeline runs on one
// thread (see stream_app.hpp).
// -----------------------------------------------------------------------------

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace kv260::stream {

// -----------------------------------------------------------------------------
// Model contract and class-id mapping
// -----------------------------------------------------------------------------
// Class ids are the model's raw output indices, not arbitrary enum values:
//   0 -> "crack", 1 -> "spalling".
// Every stage (tracking, JSON, snapshots, annotation) relies on this ordering,
// so adding a class means growing kNumClasses and kClassNames together.
constexpr int kNumClasses = 2;
// YOLO segmentation head layout: 16 DFL distance bins per box edge and 32
// mask-coefficient channels used to reconstruct the per-object mask.
constexpr int kDflBins = 16;
constexpr int kNumMaskCoeffs = 32;

inline constexpr std::array<const char*, kNumClasses> kClassNames = {"crack",
                                                                     "spalling"};

// Central error path: every unrecoverable setup/runtime error throws. Callers
// at the top level turn this into a non-zero process exit.
[[noreturn]] inline void fail(const std::string& msg) {
  throw std::runtime_error(msg);
}

// -----------------------------------------------------------------------------
// Detection
// -----------------------------------------------------------------------------
// One decoded object after post-processing. All geometry is expressed in the
// pixel coordinate system of the ORIGINAL input frame (before any letterbox or
// model-input scaling), with the usual image origin at the top-left.
// `mask`, when present, is a binary CV_8U image (0 or 255) at the same size and
// alignment as the original frame, so it can be drawn directly onto the frame.
struct Detection {
  int class_id = 0;          // Model class index; see kClassNames above.
  float confidence = 0.0f;   // Final detection score in [0, 1].
  // Bounding box corners in original-frame pixels (x1,y1 = top-left,
  // x2,y2 = bottom-right).
  float x1 = 0.0f;
  float y1 = 0.0f;
  float x2 = 0.0f;
  float y2 = 0.0f;
  // Box centre, precomputed for consumers that only need a point.
  float cx = 0.0f;
  float cy = 0.0f;
  int area_px = 0;              // Mask pixel count (or box area as a fallback).
  std::uint64_t track_id = 0;   // 0 when tracking is disabled/unmatched.
  bool is_new_unique = false;   // True on the frame a track first becomes unique.
  cv::Mat mask;  // binary uint8 mask in original frame coordinates
};

// Per-frame stage durations, in milliseconds, as measured by the engine.
struct FrameTiming {
  double preprocess_ms = 0.0;
  double dpu_ms = 0.0;
  double postprocess_ms = 0.0;
};

// -----------------------------------------------------------------------------
// FrameResult
// -----------------------------------------------------------------------------
// Aggregated output for exactly one frame. It is allocated once by the caller
// and reused every iteration: inference fills detections/timing, tracking may
// replace detections and update unique_total, then sinks/artifacts read it.
// `timestamp_ms` is copied from the originating VideoFrame and therefore has
// the source's clock semantics (see the input sources).
struct FrameResult {
  std::uint64_t frame_id = 0;
  std::int64_t timestamp_ms = 0;
  std::uint64_t unique_total = 0;
  FrameTiming timing;
  std::vector<Detection> detections;
};

// One input image plus the time it was captured/read. `bgr` is the frame in
// OpenCV's default BGR colour order and is owned by the source until next() is
// called again. `timestamp_ms` is milliseconds from the source's epoch:
// system clock for files/cameras/images, hardware colour timestamp for
// RealSense.
struct VideoFrame {
  cv::Mat bgr;
  std::int64_t timestamp_ms = 0;
};

}  // namespace kv260::stream
