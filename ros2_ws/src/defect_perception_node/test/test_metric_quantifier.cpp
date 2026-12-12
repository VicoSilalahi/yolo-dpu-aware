#include <gtest/gtest.h>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include "defect_perception_node/metric_quantifier.hpp"

using defect_perception::MetricQuantifier;

TEST(MetricQuantifierTest, OrthogonalRectangleAreaAndLength) {
  cv::Mat mask = cv::Mat::zeros(200, 200, CV_8U);
  // 100 px wide x 10 px tall rectangle -> 1000 px^2
  cv::rectangle(mask, cv::Rect(20, 50, 100, 10), cv::Scalar(255), cv::FILLED);

  const float gsd_mm_per_px = 1.0f;  // 1 mm/px
  const float tilt_rad = 0.0f;       // orthogonal
  const auto m = MetricQuantifier::quantify(
      mask, cv::Rect2f(20, 50, 100, 10), gsd_mm_per_px, tilt_rad);

  // area = 1000 * 1^2 / 100 = 10.0 cm^2
  EXPECT_NEAR(m.area_cm2, 10.0f, 0.05f);
  // length = ~99-100 px * 1 / 10 = ~10.0 cm
  EXPECT_NEAR(m.length_cm, 10.0f, 0.25f);
  EXPECT_NEAR(m.centroid_x_px, 69.5f, 1.0f);
  EXPECT_NEAR(m.centroid_y_px, 54.5f, 1.0f);
}

TEST(MetricQuantifierTest, ObliqueTiltCompensatesArea) {
  cv::Mat mask = cv::Mat::zeros(100, 100, CV_8U);
  cv::rectangle(mask, cv::Rect(10, 10, 50, 20), cv::Scalar(255), cv::FILLED);

  const float gsd = 2.0f;
  const float tilt = 1.04719755f;  // 60 deg -> cos(60 deg) = 0.5
  const auto m = MetricQuantifier::quantify(
      mask, cv::Rect2f(10, 10, 50, 20), gsd, tilt);

  // area = 1000 * 4 / (100 * 0.5) = 80.0 cm^2
  EXPECT_NEAR(m.area_cm2, 80.0f, 0.5f);
}

TEST(MetricQuantifierTest, EmptyMaskReturnsZeroMetrics) {
  cv::Mat mask = cv::Mat::zeros(50, 50, CV_8U);
  const auto m = MetricQuantifier::quantify(
      mask, cv::Rect2f(10, 10, 20, 10), 1.0f, 0.0f);
  EXPECT_FLOAT_EQ(m.area_cm2, 0.0f);
  EXPECT_FLOAT_EQ(m.length_cm, 0.0f);
  EXPECT_FLOAT_EQ(m.centroid_x_px, 20.0f);
  EXPECT_FLOAT_EQ(m.centroid_y_px, 15.0f);
}
