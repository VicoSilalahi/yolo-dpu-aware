#include "test_harness.hpp"

#include <cstdint>

#include <opencv2/core.hpp>

#include "kv260/stream/core.hpp"
#include "kv260/stream/tracking_stage.hpp"

namespace kv260::stream::test {
namespace {

Detection make_detection() {
  Detection d;
  d.class_id = 0;
  d.confidence = 0.9f;
  d.x1 = 10.0f;
  d.y1 = 10.0f;
  d.x2 = 50.0f;
  d.y2 = 50.0f;
  d.mask = cv::Mat::ones(8, 8, CV_8U) * 255;
  d.area_px = 42;
  return d;
}

void unique_emitted_after_min_hits() {
  TrackingStage stage;
  std::uint64_t track_id = 0;

  for (int frame = 0; frame < 3; ++frame) {
    FrameResult r;
    r.detections.push_back(make_detection());
    stage.update(r);
    CHECK_EQ(r.detections.size(), std::size_t{1});
    const auto& d = r.detections[0];
    if (frame == 0) {
      track_id = d.track_id;
      CHECK(track_id > 0);
      CHECK(!d.is_new_unique);
      CHECK_EQ(r.unique_total, std::uint64_t{0});
    } else if (frame == 1) {
      CHECK_EQ(d.track_id, track_id);
      CHECK(!d.is_new_unique);
      CHECK_EQ(r.unique_total, std::uint64_t{0});
    } else {
      CHECK_EQ(d.track_id, track_id);
      CHECK(d.is_new_unique);
      CHECK_EQ(r.unique_total, std::uint64_t{1});
      CHECK_EQ(d.area_px, 42);
      CHECK(!d.mask.empty());
      CHECK_EQ(d.mask.type(), CV_8U);
    }
  }

  FrameResult extra;
  extra.detections.push_back(make_detection());
  stage.update(extra);
  CHECK_EQ(extra.unique_total, std::uint64_t{1});
  CHECK(!extra.detections[0].is_new_unique);
}

void area_falls_back_to_box_area() {
  TrackingStage stage;
  Detection d = make_detection();
  d.mask.release();
  d.area_px = 0;

  for (int frame = 0; frame < 3; ++frame) {
    FrameResult r;
    r.detections.push_back(d);
    stage.update(r);
  }

  FrameResult after;
  after.detections.push_back(d);
  stage.update(after);
  CHECK_EQ(after.detections[0].area_px, 40 * 40);
}

}  // namespace

void run_tracker_tests() {
  unique_emitted_after_min_hits();
  area_falls_back_to_box_area();
}

}  // namespace kv260::stream::test
