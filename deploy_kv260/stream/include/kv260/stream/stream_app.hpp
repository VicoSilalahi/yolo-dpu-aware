#pragma once

// -----------------------------------------------------------------------------
// Application orchestrator wiring sources, inference, tracking, sinks and
// artifacts into the original single-threaded loop.
//
// StreamApp owns the run configuration by value; all pipeline objects are
// created inside run() and live only for the duration of the loop. There is no
// worker pool: each frame is read, inferred, tracked, published, then written
// to artifacts before the next frame starts.
// -----------------------------------------------------------------------------

#include "kv260/stream/config.hpp"

namespace kv260::stream {

class StreamApp {
 public:
  explicit StreamApp(StreamConfig config);
  int run();

 private:
  StreamConfig config_;
};

}  // namespace kv260::stream
