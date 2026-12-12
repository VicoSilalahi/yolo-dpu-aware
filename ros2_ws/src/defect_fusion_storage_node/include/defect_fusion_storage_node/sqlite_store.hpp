#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include "defect_fusion_storage_node/spatial_deduplicator.hpp"
#include "inspection_interfaces/msg/defect_record.hpp"

namespace defect_fusion_storage {

class SqliteStore {
 public:
  SqliteStore(const std::string& db_path, const std::string& storage_dir);
  ~SqliteStore();

  SqliteStore(const SqliteStore&) = delete;
  SqliteStore& operator=(const SqliteStore&) = delete;

  bool upsert_record(const inspection_interfaces::msg::DefectRecord& rec);
  bool mark_sent(const std::string& defect_uuid);
  std::vector<StoredDefectEntry> load_all_entries();
  std::vector<inspection_interfaces::msg::DefectRecord> load_pending_records(int limit = 20);

  std::string write_jpeg_snapshot(const std::string& uuid,
                                  const cv::Mat& bgr_image,
                                  std::vector<uint8_t>& out_jpeg_bytes);

 private:
  void* db_ = nullptr;
  std::string storage_dir_;
};

}  // namespace defect_fusion_storage
