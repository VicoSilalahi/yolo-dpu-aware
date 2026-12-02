#include "kv260/stream/stream_app.hpp"

#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <utility>

#include "kv260/stream/artifacts.hpp"
#include "kv260/stream/core.hpp"
#include "kv260/stream/dpu_engine.hpp"
#include "kv260/stream/frame_source.hpp"
#include "kv260/stream/result_sink.hpp"
#include "kv260/stream/tracking_stage.hpp"

namespace kv260::stream {

StreamApp::StreamApp(StreamConfig config) : config_(std::move(config)) {}

// -----------------------------------------------------------------------------
// StreamApp::run - single-threaded, synchronous per-frame loop
// -----------------------------------------------------------------------------
// Dependencies are constructed once, in data-flow order, so a failure during
// startup (model load, source open, sink setup) throws before the loop begins
// and is reported by main(). There is no worker thread: each stage completes
// before the next runs and publication is synchronous.
int StreamApp::run() {
  // Build order: inference -> source -> sink -> optional tracker -> artifacts.
  DpuEngine engine(config_.inference.model_path);
  auto frame_source = make_frame_source(config_.source);
  auto sink = make_result_sink(config_.output, std::cout);

  // Tracker is optional; only allocated when enabled on the command line.
  std::unique_ptr<TrackingStage> tracking;
  if (config_.tracker.enabled) {
    tracking = std::make_unique<TrackingStage>(config_.tracker);
  }

  ArtifactPipeline artifacts(config_.artifacts);

  // Per-frame scratch objects, reused across iterations so that detection
  // vectors and masks keep their allocated capacity instead of reallocating.
  VideoFrame frame;
  FrameResult res;
  std::uint64_t frame_id = 0;
  auto report_t0 = std::chrono::steady_clock::now();
  std::uint64_t report_frames = 0;

  while (frame_source->next(frame)) {
    // Fields that change every frame must be reset here. infer() clears
    // res.detections itself, and the tracker fills tracking fields; but the
    // counters below would otherwise accumulate across frames.
    res.frame_id = frame_id++;
    res.timestamp_ms = frame.timestamp_ms;
    res.unique_total = 0;

    engine.infer(frame.bgr, config_.inference, res.detections, res.timing);
    if (tracking) {
      tracking->update(res);
    }
    // Synchronous publish: res stays valid until the next iteration rebuilds it.
    sink->publish(res);

    // Report cadence is wall-clock based: emit a summary once at least
    // report_interval_s seconds have elapsed, then reset the window counters.
    // A value <= 0 disables reporting entirely.
    report_frames++;
    if (config_.report_interval_s > 0.0) {
      const auto now = std::chrono::steady_clock::now();
      const double elapsed_s =
          std::chrono::duration<double>(now - report_t0).count();
      if (elapsed_s >= config_.report_interval_s) {
        std::cout << std::fixed << std::setprecision(1)
                  << "[report] frames=" << report_frames
                  << " fps=" << (report_frames / elapsed_s)
                  << " dets=" << res.detections.size()
                  << " unique_total=" << res.unique_total << "\n"
                  << std::flush;
        report_t0 = now;
        report_frames = 0;
      }
    }

    artifacts.write(frame.bgr, res);
  }

  // Flush any buffered sink output after the source is exhausted.
  sink->flush();
  return 0;
}

}  // namespace kv260::stream
