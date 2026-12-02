#pragma once

// -----------------------------------------------------------------------------
// Concrete result sinks (internal header).
//
// ZeroMQ types stay confined to sinks.cpp; this header only exposes opaque
// handles (void*) so vendor macros never leak into public headers. The sinks
// are synchronous and non-copyable in practice (ZmqPubSink owns sockets); the
// CompositeSink owns its children via unique_ptr.
// -----------------------------------------------------------------------------

#include <memory>
#include <ostream>
#include <string>
#include <vector>

#include "kv260/stream/config.hpp"
#include "kv260/stream/core.hpp"
#include "kv260/stream/result_sink.hpp"

namespace kv260::stream {

// Newline-delimited JSON: exactly one compact object per line, flushed per
// frame. `enabled_` gates output without changing the sink chain.
class NdjsonSink final : public ResultSink {
 public:
  NdjsonSink(std::ostream& out, bool enabled);

  void publish(const FrameResult& result) override;
  void flush() override;

 private:
  std::ostream& out_;  // Borrowed; must outlive this sink.
  bool enabled_;
};

// ZeroMQ PUB sink. Each publish is a multipart message:
//   [ JSON, PNG mask 0, PNG mask 1, ... ]
// It binds (not connects) to the endpoint and never blocks.
class ZmqPubSink final : public ResultSink {
 public:
  ZmqPubSink(const std::string& endpoint, bool export_all_masks);
  ~ZmqPubSink() override;

  void publish(const FrameResult& result) override;

 private:
  void* ctx_ = nullptr;   // zmq_ctx_t*, kept opaque here.
  void* sock_ = nullptr;  // zmq_socket_t*, kept opaque here.
  bool export_all_masks_ = false;  // true: masks every frame; false: new unique only.
};

// Fan-out sink. publish() calls children in insertion order, so adding a slow
// sink after NDJSON can delay the next child but never reorders frames.
class CompositeSink final : public ResultSink {
 public:
  void add(std::unique_ptr<ResultSink> sink);

  void publish(const FrameResult& result) override;
  void flush() override;

 private:
  std::vector<std::unique_ptr<ResultSink>> sinks_;
};

// Build the chain from OutputConfig: NDJSON is always present (possibly
// disabled) and ZMQ is appended only when an endpoint is configured.
std::unique_ptr<ResultSink> make_result_sink(const OutputConfig& config,
                                             std::ostream& ndjson_out);

}  // namespace kv260::stream
