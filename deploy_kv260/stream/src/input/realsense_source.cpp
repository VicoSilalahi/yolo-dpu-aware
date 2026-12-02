#include <cstdint>
#include <memory>
#include <string>

#include <opencv2/core.hpp>

#include "kv260/stream/core.hpp"
#include "kv260/stream/frame_source.hpp"
#include "video_capture_source.hpp"

#ifdef HAVE_REALSENSE
#include <librealsense2/rs.hpp>
#endif

namespace kv260::stream {

#ifdef HAVE_REALSENSE
// -----------------------------------------------------------------------------
// RealSense colour source (compiled only with HAVE_REALSENSE / USE_REALSENSE=1)
// -----------------------------------------------------------------------------
// Differences from VideoCaptureSource:
//   * timestamp_ms comes from the frame's hardware timestamp, i.e. the camera
//     clock, not the host system clock. It is therefore comparable across
//     frames but not directly to wall time.
//   * the rs2 frame buffer is only valid until the next wait_for_frames() (and
//     librealsense may reuse it), so the pixels are copied into frame.bgr. The
//     alternative would be a dangling cv::Mat wrapper. The copy costs one frame
//     per iteration and is intentional.
// The pipeline object is owned by this source; destruction stops the stream.
class RealSenseSource final : public FrameSource {
 public:
  RealSenseSource(int width, int height, int fps) {
    rs2::config cfg;
    cfg.enable_stream(RS2_STREAM_COLOR, width, height, RS2_FORMAT_BGR8, fps);
    pipe_.start(cfg);
  }

  bool next(VideoFrame& frame) override {
    rs2::frameset frames = pipe_.wait_for_frames();
    rs2::video_frame color = frames.get_color_frame();
    if (!color) return false;
    frame.timestamp_ms = static_cast<std::int64_t>(color.get_timestamp());
    // Wrap the SDK-owned buffer without owning it, then deep-copy because the
    // buffer is recycled after the next wait_for_frames().
    cv::Mat view(cv::Size(color.get_width(), color.get_height()), CV_8UC3,
                 const_cast<void*>(color.get_data()), cv::Mat::AUTO_STEP);
    view.copyTo(frame.bgr);
    return true;
  }

  std::string description() const override { return "realsense:color"; }

 private:
  rs2::pipeline pipe_;
};
#endif

// Factory: "realsense" is a reserved source name. Otherwise fall through to the
// generic OpenCV source. Missing backend support fails loudly with the rebuild
// hint rather than silently using a different input.
std::unique_ptr<FrameSource> make_frame_source(const SourceConfig& config) {
  if (config.source == "realsense") {
#ifdef HAVE_REALSENSE
    return std::make_unique<RealSenseSource>(640, 480, 30);
#else
    fail("RealSense support not compiled in. Rebuild with: make stream USE_REALSENSE=1");
#endif
  }
  return std::make_unique<VideoCaptureSource>(config.source);
}

}  // namespace kv260::stream
