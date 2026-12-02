#include "kv260/stream/artifacts.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>

#include <opencv2/opencv.hpp>

#include "kv260/stream/core.hpp"
#include "render/annotator.hpp"

namespace kv260::stream {

// -----------------------------------------------------------------------------
// ArtifactPipeline::Impl
// -----------------------------------------------------------------------------
// Owns every optional output writer and the rate-limit clock. It is created once
// per run and driven synchronously from the capture/inference loop: no output
// threads, queues, or locking. All writers are opened lazily on first use so a
// disabled or never-triggered output costs nothing.
struct ArtifactPipeline::Impl {
  explicit Impl(const ArtifactConfig& config) : cfg_(config) {
    // Seed the UDP clock in the past so the first eligible frame is not delayed
    // by a full 1/fps interval.
    udp_last_t_ = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    // Snapshot directory is created eagerly so failures surface at startup
    // rather than on the first detected defect.
    if (!cfg_.save_snapshots.empty()) {
      const std::string cmd = "mkdir -p \"" + cfg_.save_snapshots + "\"";
      if (std::system(cmd.c_str()) != 0) {
        fail("Failed to create snapshot directory: " + cfg_.save_snapshots);
      }
    }
  }

  void write(const cv::Mat& frame, const FrameResult& res) {
    // Annotation is relatively expensive (clone + draw + blend). Skip it unless
    // at least one consumer actually needs pixels this frame: video and UDP
    // always need an annotated image, while snapshots only need one when a
    // detection is newly unique. This gate is why a run with only JSON output
    // does no rendering at all.
    const bool need_annotated =
        !cfg_.save_video.empty() || !cfg_.stream_udp.empty() ||
        (!cfg_.save_snapshots.empty() &&
         std::any_of(res.detections.begin(), res.detections.end(),
                     [](const Detection& d) { return d.is_new_unique; }));

    cv::Mat annotated;
    if (need_annotated) {
      annotated = frame.clone();
      AnnotationRenderer::draw(annotated, res.detections);
    }

    // Snapshots: one annotated JPEG per NEW unique defect, named
    //   <dir>/fault_<track_id>_<class_name>.jpg
    // plus the same base name + "_mask.png" when a mask is available. The
    // is_new_unique latch ensures a long-lived track is written once, not every
    // frame. Track ids are unique per run, so names do not collide.
    if (!cfg_.save_snapshots.empty()) {
      for (const auto& d : res.detections) {
        if (!d.is_new_unique) continue;
        const std::string cls_name = (d.class_id == 0) ? "crack" : "spalling";
        const std::string base = cfg_.save_snapshots + "/fault_" +
                                 std::to_string(d.track_id) + "_" + cls_name;
        cv::imwrite(base + ".jpg", annotated);
        if (!d.mask.empty()) {
          cv::imwrite(base + "_mask.png", d.mask);
        }
      }
    }

    // UDP streaming: rate-limit to stream_fps, downscale, and lazily open the
    // GStreamer writer on the first frame that passes the limiter. The writer is
    // kept open for the run; udp_last_t_ only advances after a successful write,
    // so a failed open retries on the next frame.
    if (!cfg_.stream_udp.empty()) {
      const auto now = std::chrono::steady_clock::now();
      const double elapsed_ms =
          std::chrono::duration<double, std::milli>(now - udp_last_t_).count();
      const double min_interval_ms = 1000.0 / std::max(1, cfg_.stream_fps);
      if (elapsed_ms >= min_interval_ms) {
        // Round each scaled dimension down to an even number (the `& ~1`) and
        // clamp to at least 16 px: encoders generally require even dimensions.
        const int sw =
            std::max(16, static_cast<int>(annotated.cols * cfg_.stream_scale) &
                             ~1);
        const int sh =
            std::max(16, static_cast<int>(annotated.rows * cfg_.stream_scale) &
                             ~1);
        if (!udp_writer_.isOpened()) {
          // Endpoint is "<host>:<port>"; split on the last colon so hostnames
          // and IPv4 addresses both work (IPv6 literals are not handled).
          const auto colon = cfg_.stream_udp.rfind(':');
          if (colon == std::string::npos) {
            fail("Invalid --stream-udp format (expected host:port): " +
                 cfg_.stream_udp);
          }
          const std::string host = cfg_.stream_udp.substr(0, colon);
          const std::string port = cfg_.stream_udp.substr(colon + 1);
          const std::string gst =
              "appsrc ! videoconvert ! video/x-raw,format=I420 ! jpegenc "
              "quality=60 "
              "! rtpjpegpay ! udpsink host=" +
              host + " port=" + port + " sync=false";
          udp_writer_.open(gst, cv::CAP_GSTREAMER, 0,
                           static_cast<double>(std::max(1, cfg_.stream_fps)),
                           cv::Size(sw, sh));
        }
        if (udp_writer_.isOpened()) {
          cv::Mat small;
          cv::resize(annotated, small, cv::Size(sw, sh), 0, 0, cv::INTER_AREA);
          udp_writer_.write(small);
          udp_last_t_ = now;
        }
      }
    }

    // Video recording: lazily opened on the first frame at a fixed 15 fps and
    // written every frame (no rate limiting). The writer is configured for the
    // clean frame size because `annotated` is a same-size clone.
    if (!cfg_.save_video.empty()) {
      if (!writer_.isOpened()) {
        writer_.open(cfg_.save_video,
                     cv::VideoWriter::fourcc('m', 'p', '4', 'v'), 15.0,
                     frame.size());
      }
      writer_.write(annotated);
    }
  }

  ArtifactConfig cfg_;
  cv::VideoWriter writer_;      // --save-video, opened lazily.
  cv::VideoWriter udp_writer_;  // --stream-udp, opened lazily.
  std::chrono::steady_clock::time_point udp_last_t_;  // Last successful UDP send.
};

ArtifactPipeline::ArtifactPipeline(const ArtifactConfig& config)
    : impl_(std::make_unique<Impl>(config)) {}

ArtifactPipeline::~ArtifactPipeline() = default;

void ArtifactPipeline::write(const cv::Mat& frame, const FrameResult& result) {
  impl_->write(frame, result);
}

}  // namespace kv260::stream
