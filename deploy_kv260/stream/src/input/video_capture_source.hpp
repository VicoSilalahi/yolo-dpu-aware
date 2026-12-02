#pragma once

// -----------------------------------------------------------------------------
// OpenCV-backed FrameSource (internal header).
//
// This lives under src/ rather than include/kv260/stream because it is not part
// of the public module interface; only realsense_source.cpp and the factory in
// video_capture_source.cpp use it.
//
// One instance handles three modes chosen at construction: a camera index
// ("camera"), an OpenCV video file/URL ("video"), or a sorted image glob
// ("images"). The object owns the cv::VideoCapture and the image-path list, so
// it must outlive every VideoFrame it produced; next() may overwrite the
// previously returned pixels.
// -----------------------------------------------------------------------------

#include <cstddef>
#include <string>
#include <vector>

#include <opencv2/videoio.hpp>

#include "kv260/stream/frame_source.hpp"

namespace kv260::stream {

class VideoCaptureSource final : public FrameSource {
 public:
  explicit VideoCaptureSource(const std::string& source);

  bool next(VideoFrame&) override;
  std::string description() const override;

 private:
  std::string source_;                    // Original --source string.
  std::string mode_;                      // "camera", "video", or "images".
  cv::VideoCapture cap_;                  // Used in camera/video modes.
  std::vector<std::string> image_paths_;  // Sorted glob results in images mode.
  std::size_t image_idx_ = 0;             // Next image to read.
};

}  // namespace kv260::stream
