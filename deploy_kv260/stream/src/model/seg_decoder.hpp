#pragma once

// -----------------------------------------------------------------------------
// Segmentation decoder
// -----------------------------------------------------------------------------
// Pure segmentation decoder: DFL boxes, NMS and proto-mask decode. This
// module deliberately has no XIR/VART dependency so it can be unit tested.
//
// Input tensors are the raw int8 DPU outputs, laid out NHWC per stride:
//   box  : 4 * kDflBins channels (DFL distances for left/top/right/bottom)
//   cls  : kNumClasses channels (per-class logits)
//   mask : kNumMaskCoeffs channels (mask basis coefficients)
// plus one proto tensor of shape [1, proto_h, proto_w, kNumMaskCoeffs].
// Each tensor carries its own dequantization scale (2^-fix_point).

#include <cstdint>
#include <vector>

#include "kv260/stream/core.hpp"

namespace kv260::stream {

// One output stride: grid dimensions plus non-owning pointers to the
// dequantized-source int8 planes. `*_scale` converts int8 -> float.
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

// Shared mask prototypes: [proto_h, proto_w, kNumMaskCoeffs] int8.
struct ProtoTensor {
  const std::int8_t* data = nullptr;
  float scale = 1.0f;
  int h = 0;
  int w = 0;
};

// Everything needed to map network-space boxes/masks back to frame pixels.
// `in_w`/`in_h` are the network input size; `frame_*` the original frame;
// the letterbox fields mirror LetterboxGeometry.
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

// Clears and fills `detections` in place so callers can reuse capacity.
// Boxes are in frame coordinates; masks are binary CV_8U at frame size.
void decode_segmentation(const std::vector<StrideTensors>& strides,
                         const ProtoTensor& proto,
                         const DecodeGeometry& geometry,
                         std::vector<Detection>& detections);

}  // namespace kv260::stream
