#include "video_capture_source.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <string>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/opencv.hpp>

#include "kv260/stream/core.hpp"

namespace kv260::stream {

// -----------------------------------------------------------------------------
// Source selection
// -----------------------------------------------------------------------------
// Resolution order:
//   1. all-digit string -> camera index (with a fixed 640x480 request),
//   2. anything OpenCV can open -> video file or network stream URL,
//   3. otherwise treat it as an image directory/glob.
// The glob is only attempted after the video open fails, because OpenCV will
// happily fail on directories. A trailing slash or a pattern with neither '*'
// nor '.' is expanded to "*.jpg" so both "/data/run/" and "/data/run" work.
VideoCaptureSource::VideoCaptureSource(const std::string& source)
    : source_(source) {
  // Check if source is a camera index (all digits)
  bool is_index = !source.empty() &&
                  std::all_of(source.begin(), source.end(),
                              [](unsigned char c) { return std::isdigit(c); });
  if (is_index) {
    if (!cap_.open(std::stoi(source))) {
      fail("Failed to open camera index: " + source);
    }
    cap_.set(cv::CAP_PROP_FRAME_WIDTH, 640);
    cap_.set(cv::CAP_PROP_FRAME_HEIGHT, 480);
    mode_ = "camera";
    return;
  }

  // Try opening as video file or stream URL first
  if (cap_.open(source)) {
    mode_ = "video";
    return;
  }

  // Fall back to image directory / glob. Results are sorted so playback order
  // is deterministic regardless of filesystem enumeration order.
  std::string pattern = source;
  if (!pattern.empty() && pattern.back() == '/') {
    pattern += "*.jpg";
  } else if (pattern.find('*') == std::string::npos &&
             pattern.find('.') == std::string::npos) {
    pattern += "/*.jpg";
  }
  cv::glob(pattern, image_paths_, false);
  if (image_paths_.empty()) {
    fail("Failed to open video, camera, or image glob: " + source);
  }
  std::sort(image_paths_.begin(), image_paths_.end());
  mode_ = "images";
}

// -----------------------------------------------------------------------------
// Frame read
// -----------------------------------------------------------------------------
// Timestamp note: video/images use the host system clock at read time, not a
// per-file presentation timestamp. For image sequences this means timestamps
// reflect processing speed, not capture time. RealSense instead reports its
// hardware colour-frame timestamp (see realsense_source.cpp).
bool VideoCaptureSource::next(VideoFrame& frame) {
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  frame.timestamp_ms = now;

  // Image sequence: stop at the end of the sorted list. A failed imread leaves
  // frame.bgr empty and ends the stream.
  if (mode_ == "images") {
    if (image_idx_ >= image_paths_.size()) {
      return false;
    }
    frame.bgr = cv::imread(image_paths_[image_idx_++], cv::IMREAD_COLOR);
    return !frame.bgr.empty();
  }
  // Camera or video/URL: read directly through OpenCV.
  return cap_.read(frame.bgr) && !frame.bgr.empty();
}

std::string VideoCaptureSource::description() const {
  return mode_ + ":" + source_;
}

}  // namespace kv260::stream
