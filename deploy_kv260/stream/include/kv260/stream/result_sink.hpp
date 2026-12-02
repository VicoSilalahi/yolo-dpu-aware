#pragma once

// -----------------------------------------------------------------------------
// Decoupled output abstraction (NDJSON / ZeroMQ).
//
// Sinks receive a fully assembled FrameResult and must not retain references to
// it: the caller reuses the same FrameResult on the next frame. publish() is
// called synchronously from the main loop (there is no output thread), so a
// slow sink directly slows the pipeline. flush() is a best-effort final flush
// at shutdown.
// -----------------------------------------------------------------------------

#include <memory>
#include <ostream>

#include "kv260/stream/config.hpp"
#include "kv260/stream/core.hpp"

namespace kv260::stream {

class ResultSink {
 public:
  virtual ~ResultSink() = default;
  // Publish one frame's result. Implementations must be safe to call in the
  // same thread as the rest of the pipeline and must copy any data they keep.
  virtual void publish(const FrameResult&) = 0;
  virtual void flush() {}
};

// Build the configured sink chain. The returned object owns the individual
// sinks, and `ndjson_out` must outlive it.
std::unique_ptr<ResultSink> make_result_sink(const OutputConfig&,
                                             std::ostream& ndjson_out);

}  // namespace kv260::stream
