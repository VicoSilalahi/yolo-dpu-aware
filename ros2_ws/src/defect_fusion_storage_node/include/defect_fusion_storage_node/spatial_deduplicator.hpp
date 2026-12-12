#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <geometry_msgs/msg/point.hpp>

namespace defect_fusion_storage {

struct StoredDefectEntry {
  std::string uuid;
  uint8_t class_id = 0;
  float confidence = 0.0f;
  geometry_msgs::msg::Point position_3d;
};

struct DeduplicationResult {
  bool suppress = false;
  bool is_update = false;
  std::string defect_uuid;
};

class SpatialDeduplicator {
 public:
  SpatialDeduplicator(double radius_m = 0.30, float conf_hysteresis = 0.10f);

  void load_existing(std::vector<StoredDefectEntry> entries);

  DeduplicationResult evaluate(uint8_t class_id, float confidence,
                               const geometry_msgs::msg::Point& pos);

  static std::string generate_uuid_v4();

 private:
  double radius_m_;
  float conf_hysteresis_;
  std::vector<StoredDefectEntry> entries_;
};

}  // namespace defect_fusion_storage
