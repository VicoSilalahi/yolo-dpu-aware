#include "sinks.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "json_serializer.hpp"
#include "kv260/stream/core.hpp"

#ifdef HAVE_ZMQ
#include <zmq.h>
#endif

namespace kv260::stream {

// -----------------------------------------------------------------------------
// NDJSON sink
// -----------------------------------------------------------------------------
// One JSON object per line makes the stream trivially consumable by line-based
// tools; flushing every frame keeps interactive consumers live at the cost of
// syscalls. When disabled, publish() is a no-op but the sink still exists so the
// chain shape is constant.
NdjsonSink::NdjsonSink(std::ostream& out, bool enabled)
    : out_(out), enabled_(enabled) {}

void NdjsonSink::publish(const FrameResult& result) {
  if (!enabled_) return;
  out_ << to_json(result) << "\n" << std::flush;
}

void NdjsonSink::flush() { out_.flush(); }

#ifdef HAVE_ZMQ
// -----------------------------------------------------------------------------
// ZeroMQ PUB sink
// -----------------------------------------------------------------------------
// The wire format is a multipart message: the JSON envelope first, then zero or
// more PNG-encoded masks in detection order. ZMQ_SNDMORE on every part except
// the last keeps the parts atomic to subscribers.
//
// Masks are sent either for every detection on every frame (export_all_masks_)
// or only for detections flagged is_new_unique. The latter is the default to
// limit bandwidth on long runs.
//
// All sends use ZMQ_DONTWAIT: this is a best-effort telemetry path and must
// never stall the single inference loop if a subscriber is slow or absent. A
// failed send (including EAGAIN) is intentionally ignored.
ZmqPubSink::ZmqPubSink(const std::string& endpoint, bool export_all_masks)
    : export_all_masks_(export_all_masks) {
  ctx_ = zmq_ctx_new();
  sock_ = zmq_socket(ctx_, ZMQ_PUB);
  if (zmq_bind(sock_, endpoint.c_str()) != 0) {
    fail("Failed to bind ZeroMQ PUB socket on " + endpoint);
  }
}

ZmqPubSink::~ZmqPubSink() {
  if (sock_) zmq_close(sock_);
  if (ctx_) zmq_ctx_destroy(ctx_);
}

void ZmqPubSink::publish(const FrameResult& result) {
  const std::string payload = to_json(result);
  // Encode the selected masks first so the JSON part knows whether SNDMORE is
  // needed. An empty mask is treated as "no mask available" and skipped.
  std::vector<std::vector<uchar>> mask_pngs;
  for (const auto& d : result.detections) {
    if (!d.mask.empty() && (export_all_masks_ || d.is_new_unique)) {
      std::vector<uchar> buf;
      if (cv::imencode(".png", d.mask, buf)) {
        mask_pngs.push_back(std::move(buf));
      }
    }
  }
  const int json_flags = ZMQ_DONTWAIT | (mask_pngs.empty() ? 0 : ZMQ_SNDMORE);
  zmq_send(sock_, payload.data(), payload.size(), json_flags);
  for (size_t i = 0; i < mask_pngs.size(); ++i) {
    const int flags =
        ZMQ_DONTWAIT | (i + 1 < mask_pngs.size() ? ZMQ_SNDMORE : 0);
    zmq_send(sock_, mask_pngs[i].data(), mask_pngs[i].size(), flags);
  }
}
#endif

// -----------------------------------------------------------------------------
// Composite sink
// -----------------------------------------------------------------------------
// Children are invoked synchronously and in insertion order (NDJSON first, then
// ZMQ when enabled), so every sink observes the same FrameResult on the same
// loop iteration. Synchronous delivery is deliberate: it avoids queues/threads
// and keeps ordering deterministic; a slow sink is a backpressure signal.
void CompositeSink::add(std::unique_ptr<ResultSink> sink) {
  sinks_.push_back(std::move(sink));
}

void CompositeSink::publish(const FrameResult& result) {
  for (auto& sink : sinks_) sink->publish(result);
}

void CompositeSink::flush() {
  for (auto& sink : sinks_) sink->flush();
}

std::unique_ptr<ResultSink> make_result_sink(const OutputConfig& config,
                                             std::ostream& ndjson_out) {
  auto composite = std::make_unique<CompositeSink>();
  composite->add(std::make_unique<NdjsonSink>(ndjson_out, config.json_out));
  if (!config.zmq_endpoint.empty()) {
#ifdef HAVE_ZMQ
    composite->add(
        std::make_unique<ZmqPubSink>(config.zmq_endpoint, config.export_masks));
#else
    fail("ZeroMQ support not compiled in. Rebuild with: make stream USE_ZMQ=1");
#endif
  }
  return composite;
}

}  // namespace kv260::stream
