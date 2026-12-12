#pragma once

#include <algorithm>
#include <cmath>

namespace defect_perception {

struct LetterboxGeometry {
  float r = 1.0f;
  int new_w = 0;
  int new_h = 0;
  int pad_x = 0;
  int pad_y = 0;
};

inline LetterboxGeometry compute_letterbox(int src_w, int src_h, int dst_w,
                                           int dst_h) {
  LetterboxGeometry g;
  g.r = std::min(static_cast<float>(dst_w) / src_w,
                 static_cast<float>(dst_h) / src_h);
  g.new_w = static_cast<int>(std::round(src_w * g.r));
  g.new_h = static_cast<int>(std::round(src_h * g.r));
  g.pad_x = (dst_w - g.new_w) / 2;
  g.pad_y = (dst_h - g.new_h) / 2;
  return g;
}

}  // namespace defect_perception
