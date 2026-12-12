#include <gtest/gtest.h>
#include <geometry_msgs/msg/point.hpp>

#include "defect_fusion_storage_node/spatial_deduplicator.hpp"

using defect_fusion_storage::SpatialDeduplicator;

namespace {
geometry_msgs::msg::Point make_pt(double x, double y, double z) {
  geometry_msgs::msg::Point p;
  p.x = x;
  p.y = y;
  p.z = z;
  return p;
}
}  // namespace

TEST(SpatialDeduplicatorTest, NewDefectGetsUniqueUuid) {
  SpatialDeduplicator dedup(0.30, 0.10f);
  const auto r1 = dedup.evaluate(0, 0.60f, make_pt(1.0, 2.0, 3.0));
  EXPECT_FALSE(r1.suppress);
  EXPECT_FALSE(r1.is_update);
  EXPECT_EQ(r1.defect_uuid.size(), 36u);
}

TEST(SpatialDeduplicatorTest, SuppressesDuplicateWithinRadiusWithoutConfidenceGain) {
  SpatialDeduplicator dedup(0.30, 0.10f);
  const auto r1 = dedup.evaluate(0, 0.60f, make_pt(1.0, 2.0, 3.0));
  const auto r2 = dedup.evaluate(0, 0.65f, make_pt(1.1, 2.0, 3.0));
  EXPECT_TRUE(r2.suppress);
  EXPECT_EQ(r2.defect_uuid, r1.defect_uuid);
}

TEST(SpatialDeduplicatorTest, EmitsUpdateWhenConfidenceExceedsHysteresis) {
  SpatialDeduplicator dedup(0.30, 0.10f);
  const auto r1 = dedup.evaluate(1, 0.60f, make_pt(1.0, 2.0, 3.0));
  const auto r2 = dedup.evaluate(1, 0.75f, make_pt(1.05, 2.0, 3.0));
  EXPECT_FALSE(r2.suppress);
  EXPECT_TRUE(r2.is_update);
  EXPECT_EQ(r2.defect_uuid, r1.defect_uuid);
}

TEST(SpatialDeduplicatorTest, DifferentClassIdAtSameLocationIsNotDeduplicated) {
  SpatialDeduplicator dedup(0.30, 0.10f);
  const auto r1 = dedup.evaluate(0, 0.80f, make_pt(1.0, 2.0, 3.0));
  const auto r2 = dedup.evaluate(1, 0.80f, make_pt(1.0, 2.0, 3.0));
  EXPECT_FALSE(r2.suppress);
  EXPECT_FALSE(r2.is_update);
  EXPECT_NE(r1.defect_uuid, r2.defect_uuid);
}
