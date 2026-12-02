#include "test_harness.hpp"

#include <string>

#include "kv260/stream/core.hpp"
#include "output/json_serializer.hpp"

namespace kv260::stream::test {
namespace {

void empty_result_matches_schema() {
  FrameResult r;
  r.frame_id = 0;
  const std::string json = to_json(r);
  CHECK_EQ(json,
           std::string("{\"frame_id\":0,\"timestamp_ms\":0,\"unique_total\":0,"
                       "\"timing\":{\"preprocess_ms\":0.0000,\"dpu_ms\":0.0000,"
                       "\"postprocess_ms\":0.0000},\"detections\":[]}"));
}

void populated_result_matches_schema_and_order() {
  FrameResult r;
  r.frame_id = 7;
  r.timestamp_ms = 123;
  r.unique_total = 3;
  r.timing.preprocess_ms = 1.5;
  r.timing.dpu_ms = 2.25;
  r.timing.postprocess_ms = 0.125;

  Detection d;
  d.class_id = 1;
  d.confidence = 0.75f;
  d.x1 = 1.0f;
  d.y1 = 2.0f;
  d.x2 = 3.0f;
  d.y2 = 4.0f;
  d.cx = 2.0f;
  d.cy = 3.0f;
  d.area_px = 42;
  d.track_id = 9;
  d.is_new_unique = true;
  r.detections.push_back(d);

  const std::string json = to_json(r);
  CHECK_EQ(
      json,
      std::string(
          "{\"frame_id\":7,\"timestamp_ms\":123,\"unique_total\":3,"
          "\"timing\":{\"preprocess_ms\":1.5000,\"dpu_ms\":2.2500,"
          "\"postprocess_ms\":0.1250},\"detections\":["
          "{\"class_id\":1,\"class_name\":\"spalling\",\"confidence\":0.7500,"
          "\"bbox_xyxy\":[1.0000,2.0000,3.0000,4.0000],"
          "\"centroid_xy\":[2.0000,3.0000],\"area_px\":42,\"track_id\":9,"
          "\"is_new_unique\":true}]}"));
}

void class_names_are_stable() {
  CHECK_EQ(std::string(kClassNames[0]), std::string("crack"));
  CHECK_EQ(std::string(kClassNames[1]), std::string("spalling"));
}

}  // namespace

void run_json_tests() {
  empty_result_matches_schema();
  populated_result_matches_schema_and_order();
  class_names_are_stable();
}

}  // namespace kv260::stream::test
