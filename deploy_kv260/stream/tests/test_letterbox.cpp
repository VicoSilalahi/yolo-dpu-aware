#include "test_harness.hpp"

#include "model/letterbox.hpp"

namespace kv260::stream::test {
namespace {

void landscape_downscales_with_vertical_padding() {
  const auto g = compute_letterbox(1280, 720, 640, 640);
  CHECK(g.r == 0.5f);
  CHECK_EQ(g.new_w, 640);
  CHECK_EQ(g.new_h, 360);
  CHECK_EQ(g.pad_x, 0);
  CHECK_EQ(g.pad_y, 140);
}

void square_is_identity() {
  const auto g = compute_letterbox(640, 640, 640, 640);
  CHECK(g.r == 1.0f);
  CHECK_EQ(g.new_w, 640);
  CHECK_EQ(g.new_h, 640);
  CHECK_EQ(g.pad_x, 0);
  CHECK_EQ(g.pad_y, 0);
}

void portrait_pads_horizontally() {
  const auto g = compute_letterbox(480, 640, 640, 640);
  CHECK(g.r == 1.0f);
  CHECK_EQ(g.new_w, 480);
  CHECK_EQ(g.new_h, 640);
  CHECK_EQ(g.pad_x, 80);
  CHECK_EQ(g.pad_y, 0);
}

void odd_padding_truncates() {
  const auto g = compute_letterbox(1000, 333, 640, 640);
  CHECK_EQ(g.new_w, 640);
  CHECK_EQ(g.new_h, 213);
  CHECK_EQ(g.pad_x, 0);
  CHECK_EQ(g.pad_y, 213);
}

}  // namespace

void run_letterbox_tests() {
  landscape_downscales_with_vertical_padding();
  square_is_identity();
  portrait_pads_horizontally();
  odd_padding_truncates();
}

}  // namespace kv260::stream::test
