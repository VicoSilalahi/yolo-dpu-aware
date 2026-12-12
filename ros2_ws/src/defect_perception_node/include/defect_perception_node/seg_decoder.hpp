#pragma once

#include <cstdint>
#include <vector>
#include "defect_perception_node/detection_types.hpp"

namespace defect_perception {

struct StrideTensors {
  int h = 0;
  int w = 0;
  const std::int8_t* box = nullptr;
  const std::int8_t* cls = nullptr;
  const std::int8_t* mask = nullptr;
  float box_scale = 1.0f;
  float cls_scale = 1.0f;
  float mask_scale = 1.0f;
};

struct ProtoTensor {
  const std::int8_t* data = nullptr;
  float scale = 1.0f;
  int h = 0;
  int w = 0;
};

struct DecodeGeometry {
  int in_w = 640;
  int in_h = 640;
  int frame_w = 0;
  int frame_h = 0;
  float r = 1.0f;
  int new_w = 0;
  int new_h = 0;
  int pad_x = 0;
  int pad_y = 0;
  float conf_thresh = 0.25f;
  float iou_thresh = 0.45f;
};

void decode_segmentation(const std::vector<StrideTensors>& strides,
                         const ProtoTensor& proto,
                         const DecodeGeometry& geometry,
                         std::vector<Detection>& detections);

}  // namespace defect_perception
