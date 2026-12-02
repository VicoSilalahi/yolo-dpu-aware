#include "test_harness.hpp"

#include <array>
#include <cstdint>
#include <vector>

#include <opencv2/core.hpp>

#include "kv260/stream/core.hpp"
#include "model/seg_decoder.hpp"

// -----------------------------------------------------------------------------
// Decoder unit test
// -----------------------------------------------------------------------------
// Constructs a deliberately trivial DPU-output surrogate: a 1x1 stride over a
// 32x32 network input (so one cell) and a 16x16 proto grid with uniform logits.
// This makes the expected decode exactly predictable and proves the whole
// DFL -> box -> mask -> crop/unletterbox path in isolation from hardware.
namespace kv260::stream::test {
namespace {

void single_cell_decoder_produces_full_frame_box_and_mask() {
  // One stride cell at the frame center. Uniform DFL logits put each box side
  // 7.5 bins from the cell center, which clamps to the full 32x32 frame.
  std::array<std::int8_t, 4 * kDflBins> box{};
  box.fill(0);

  // Strongly prefer class 0 ("crack"). sigmoid(100) ~= 1, sigmoid(-100) ~= 0.
  std::array<std::int8_t, kNumClasses> cls = {100, -100};

  // Positive coefficients + positive proto logits => every mask pixel is on.
  std::array<std::int8_t, kNumMaskCoeffs> mask_coeffs{};
  mask_coeffs.fill(1);

  // 16x16 proto grid = 1/2 of the 32x32 input here (real models use 160 for
  // a 640 input); every (pixel, coeff) entry is a positive logit of 10.
  constexpr int kProtoH = 16;
  constexpr int kProtoW = 16;
  std::vector<std::int8_t> proto(kProtoH * kProtoW * kNumMaskCoeffs, 10);

  // Single-cell stride. Unit scales disable dequantization so int8 values are
  // used directly as logits. Box logits are 0 -> uniform DFL -> expected bin
  // index 7.5 for each side.
  StrideTensors stride;
  stride.h = 1;
  stride.w = 1;
  stride.box = box.data();
  stride.cls = cls.data();
  stride.mask = mask_coeffs.data();
  stride.box_scale = 1.0f;
  stride.cls_scale = 1.0f;
  stride.mask_scale = 1.0f;

  ProtoTensor proto_tensor;
  proto_tensor.data = proto.data();
  proto_tensor.scale = 1.0f;
  proto_tensor.h = kProtoH;
  proto_tensor.w = kProtoW;

  // Identity letterbox: 32x32 frame, r=1, no padding. The single cell center
  // is (0.5, 0.5); +/- 7.5 bins spans -7..8, which clamps to the frame bounds.
  DecodeGeometry geometry;
  geometry.in_w = 32;
  geometry.in_h = 32;
  geometry.frame_w = 32;
  geometry.frame_h = 32;
  geometry.r = 1.0f;
  geometry.new_w = 32;
  geometry.new_h = 32;
  geometry.pad_x = 0;
  geometry.pad_y = 0;
  geometry.conf_thresh = 0.25f;
  geometry.iou_thresh = 0.45f;

  // Pre-seed to prove the decoder clears its output at entry.
  std::vector<Detection> detections(1);
  decode_segmentation({stride}, proto_tensor, geometry, detections);

  // Exactly one detection survives, of the expected class and ~unit confidence.
  CHECK_EQ(detections.size(), std::size_t{1});
  const Detection& d = detections[0];
  CHECK_EQ(d.class_id, 0);
  CHECK(d.confidence > 0.99f);
  // Box clamps to the whole frame, so corners/centre are the frame extremes.
  CHECK_EQ(d.x1, 0.0f);
  CHECK_EQ(d.y1, 0.0f);
  CHECK_EQ(d.x2, 32.0f);
  CHECK_EQ(d.y2, 32.0f);
  CHECK_EQ(d.cx, 16.0f);
  CHECK_EQ(d.cy, 16.0f);
  // With positive coeffs/protos sigmoid is ~1 everywhere, so the un-letterboxed
  // mask covers the full frame; area_px is the exact pixel count.
  CHECK_EQ(d.area_px, 32 * 32);
  CHECK(!d.mask.empty());
  CHECK_EQ(d.mask.type(), CV_8U);
  CHECK_EQ(cv::countNonZero(d.mask), 32 * 32);
}

}  // namespace

void run_decoder_tests() {
  single_cell_decoder_produces_full_frame_box_and_mask();
}

}  // namespace kv260::stream::test
