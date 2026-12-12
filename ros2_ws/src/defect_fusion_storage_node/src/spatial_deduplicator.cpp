#include "defect_fusion_storage_node/spatial_deduplicator.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <random>

namespace defect_fusion_storage {

SpatialDeduplicator::SpatialDeduplicator(double radius_m, float conf_hysteresis)
    : radius_m_(radius_m), conf_hysteresis_(conf_hysteresis) {}

void SpatialDeduplicator::load_existing(std::vector<StoredDefectEntry> entries) {
  entries_ = std::move(entries);
}

DeduplicationResult SpatialDeduplicator::evaluate(
    uint8_t class_id, float confidence, const geometry_msgs::msg::Point& pos) {
  const double r2 = radius_m_ * radius_m_;

  // Match same-class defects within Euclidean radius; suppress unless confidence improved by hysteresis.
  for (auto& e : entries_) {
    if (e.class_id != class_id) continue;
    const double dx = pos.x - e.position_3d.x;
    const double dy = pos.y - e.position_3d.y;
    const double dz = pos.z - e.position_3d.z;
    if (dx * dx + dy * dy + dz * dz <= r2) {
      if (confidence > e.confidence + conf_hysteresis_) {
        e.confidence = confidence;
        e.position_3d = pos;
        return DeduplicationResult{false, true, e.uuid};
      }
      return DeduplicationResult{true, false, e.uuid};
    }
  }

  StoredDefectEntry entry;
  entry.uuid = generate_uuid_v4();
  entry.class_id = class_id;
  entry.confidence = confidence;
  entry.position_3d = pos;
  entries_.push_back(entry);

  return DeduplicationResult{false, false, entry.uuid};
}

std::string SpatialDeduplicator::generate_uuid_v4() {
  // RFC 4122 version 4 UUID from 128-bit random values (sets version=4 and variant=10xx bits).
  std::random_device rd;
  std::mt19937_64 gen(rd());
  std::uniform_int_distribution<uint64_t> dis;

  uint64_t ab = dis(gen);
  uint64_t cd = dis(gen);

  ab = (ab & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
  cd = (cd & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;

  std::array<char, 37> buf{};
  std::snprintf(buf.data(), buf.size(),
                "%08x-%04x-%04x-%04x-%012llx",
                static_cast<unsigned int>((ab >> 32) & 0xFFFFFFFFU),
                static_cast<unsigned int>((ab >> 16) & 0xFFFFU),
                static_cast<unsigned int>(ab & 0xFFFFU),
                static_cast<unsigned int>((cd >> 48) & 0xFFFFU),
                static_cast<unsigned long long>(cd & 0xFFFFFFFFFFFFULL));
  return std::string(buf.data());
}

}  // namespace defect_fusion_storage
