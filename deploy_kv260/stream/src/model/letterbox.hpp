#pragma once

#include <algorithm>
#include <cmath>

namespace kv260::stream {

// Pure letterbox math shared by the DPU engine and the unit tests.
//
// Letterbox resizes the source frame by a single uniform factor (preserving
// aspect ratio) and pads the remainder with grey so the result exactly fills
// the network input. The same geometry is later used to map decoded network
// coordinates back to source-frame pixels:
//
//   network_x = source_x * r + pad_x
//   network_y = source_y * r + pad_y
//   source_x  = (network_x - pad_x) / r
//   source_y  = (network_y - pad_y) / r
//
// `r` is the scale factor, `new_w`/`new_h` the scaled content size, and
// `pad_x`/`pad_y` the left/top padding added to center the content.
struct LetterboxGeometry {
  float r = 1.0f;   // uniform scale applied to the source frame
  int new_w = 0;    // scaled content width  (src_w * r)
  int new_h = 0;    // scaled content height (src_h * r)
  int pad_x = 0;    // horizontal padding on each side (left == right)
  int pad_y = 0;    // vertical padding on each side (top == bottom)
};

inline LetterboxGeometry compute_letterbox(int src_w, int src_h, int dst_w,
                                           int dst_h) {
  LetterboxGeometry g;
  // Choose the tighter of the two axis ratios so the whole frame fits.
  g.r = std::min(static_cast<float>(dst_w) / src_w,
                 static_cast<float>(dst_h) / src_h);
  // Round content size, then split the leftover space evenly as padding.
  g.new_w = static_cast<int>(std::round(src_w * g.r));
  g.new_h = static_cast<int>(std::round(src_h * g.r));
  g.pad_x = (dst_w - g.new_w) / 2;
  g.pad_y = (dst_h - g.new_h) / 2;
  return g;
}

}  // namespace kv260::stream
