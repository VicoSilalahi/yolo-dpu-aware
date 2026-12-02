#pragma once

// -----------------------------------------------------------------------------
// Unified input abstraction.
//
// Every backend (OpenCV video/camera/image sequence, RealSense) implements
// FrameSource. The rest of the pipeline only sees this interface, so adding a
// new camera does not touch inference, tracking, or sinks.
//
// Ownership: make_frame_source returns a unique_ptr and the caller (StreamApp)
// keeps it alive for the whole run. next() fills the supplied VideoFrame and
// returns false at end-of-stream or on an unrecoverable read failure; otherwise
// it returns true and the frame's pixels are valid until the next call.
// -----------------------------------------------------------------------------

#include <memory>
#include <string>

#include "kv260/stream/config.hpp"
#include "kv260/stream/core.hpp"

namespace kv260::stream {

class FrameSource {
 public:
  virtual ~FrameSource() = default;
  // Read the next frame into `frame`. Returns false when the source is
  // exhausted or cannot produce another frame.
  virtual bool next(VideoFrame&) = 0;
  // Human-readable tag (for example "camera:0" or "realsense:color") used in
  // logs; not part of the data path.
  virtual std::string description() const = 0;
};

// Factory selecting a backend from SourceConfig::source. Throws via fail() if
// the source cannot be opened or a required backend was not compiled in.
std::unique_ptr<FrameSource> make_frame_source(const SourceConfig&);

}  // namespace kv260::stream
