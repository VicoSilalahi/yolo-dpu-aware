#include "defect_fusion_storage_node/sqlite_store.hpp"

#include <filesystem>
#include <stdexcept>
#include <opencv2/imgcodecs.hpp>
#include <sqlite3.h>

namespace defect_fusion_storage {

SqliteStore::SqliteStore(const std::string& db_path, const std::string& storage_dir)
    : storage_dir_(storage_dir) {
  std::filesystem::create_directories(storage_dir_);
  const auto parent = std::filesystem::path(db_path).parent_path();
  if (!parent.empty()) {
    std::filesystem::create_directories(parent);
  }

  sqlite3* handle = nullptr;
  if (sqlite3_open(db_path.c_str(), &handle) != SQLITE_OK) {
    std::string err = handle ? sqlite3_errmsg(handle) : "unknown error";
    if (handle) sqlite3_close(handle);
    throw std::runtime_error("Failed to open SQLite3 DB: " + err);
  }
  db_ = handle;

  // Enable WAL mode for safe concurrent reads and fast durable writes.
  // sync_status tracks 'PENDING' vs 'SENT' for store-and-forward over unreliable links.
  const char* init_sql = R"SQL(
    PRAGMA journal_mode=WAL;
    PRAGMA synchronous=NORMAL;
    CREATE TABLE IF NOT EXISTS defects (
      defect_uuid TEXT PRIMARY KEY,
      class_id INTEGER NOT NULL,
      class_name TEXT NOT NULL,
      confidence REAL NOT NULL,
      length_cm REAL NOT NULL,
      orientation_deg REAL NOT NULL,
      area_cm2 REAL NOT NULL,
      pos_x REAL NOT NULL,
      pos_y REAL NOT NULL,
      pos_z REAL NOT NULL,
      snapshot_path TEXT NOT NULL,
      sync_status TEXT NOT NULL DEFAULT 'PENDING',
      updated_at DATETIME DEFAULT CURRENT_TIMESTAMP
    );
  )SQL";

  char* err_msg = nullptr;
  if (sqlite3_exec(handle, init_sql, nullptr, nullptr, &err_msg) != SQLITE_OK) {
    std::string err = err_msg ? err_msg : "sqlite3_exec error";
    sqlite3_free(err_msg);
    throw std::runtime_error("Failed to initialize SQLite3 schema: " + err);
  }
}

SqliteStore::~SqliteStore() {
  if (db_) {
    sqlite3_close(static_cast<sqlite3*>(db_));
    db_ = nullptr;
  }
}

bool SqliteStore::upsert_record(const inspection_interfaces::msg::DefectRecord& rec) {
  sqlite3* handle = static_cast<sqlite3*>(db_);
  const char* sql = R"SQL(
    INSERT INTO defects (
      defect_uuid, class_id, class_name, confidence,
      length_cm, orientation_deg, area_cm2,
      pos_x, pos_y, pos_z, snapshot_path, sync_status
    ) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, 'PENDING')
    ON CONFLICT(defect_uuid) DO UPDATE SET
      confidence=excluded.confidence,
      length_cm=excluded.length_cm,
      orientation_deg=excluded.orientation_deg,
      area_cm2=excluded.area_cm2,
      pos_x=excluded.pos_x,
      pos_y=excluded.pos_y,
      pos_z=excluded.pos_z,
      snapshot_path=excluded.snapshot_path,
      sync_status='PENDING',
      updated_at=CURRENT_TIMESTAMP;
  )SQL";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(handle, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  sqlite3_bind_text(stmt, 1, rec.defect_uuid.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt, 2, rec.class_id);
  sqlite3_bind_text(stmt, 3, rec.class_name.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_double(stmt, 4, rec.confidence);
  sqlite3_bind_double(stmt, 5, rec.length_cm);
  sqlite3_bind_double(stmt, 6, rec.orientation_deg);
  sqlite3_bind_double(stmt, 7, rec.area_cm2);
  sqlite3_bind_double(stmt, 8, rec.position_3d.x);
  sqlite3_bind_double(stmt, 9, rec.position_3d.y);
  sqlite3_bind_double(stmt, 10, rec.position_3d.z);
  sqlite3_bind_text(stmt, 11, rec.snapshot_path.c_str(), -1, SQLITE_TRANSIENT);

  const int rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  return rc == SQLITE_DONE;
}

bool SqliteStore::mark_sent(const std::string& defect_uuid) {
  sqlite3* handle = static_cast<sqlite3*>(db_);
  const char* sql = "UPDATE defects SET sync_status='SENT', updated_at=CURRENT_TIMESTAMP WHERE defect_uuid=?1;";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(handle, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_text(stmt, 1, defect_uuid.c_str(), -1, SQLITE_TRANSIENT);
  const int rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  return rc == SQLITE_DONE;
}

std::vector<StoredDefectEntry> SqliteStore::load_all_entries() {
  std::vector<StoredDefectEntry> out;
  sqlite3* handle = static_cast<sqlite3*>(db_);
  const char* sql = "SELECT defect_uuid, class_id, confidence, pos_x, pos_y, pos_z FROM defects;";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(handle, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return out;
  }
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    StoredDefectEntry e;
    e.uuid = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    e.class_id = static_cast<uint8_t>(sqlite3_column_int(stmt, 1));
    e.confidence = static_cast<float>(sqlite3_column_double(stmt, 2));
    e.position_3d.x = sqlite3_column_double(stmt, 3);
    e.position_3d.y = sqlite3_column_double(stmt, 4);
    e.position_3d.z = sqlite3_column_double(stmt, 5);
    out.push_back(std::move(e));
  }
  sqlite3_finalize(stmt);
  return out;
}

std::vector<inspection_interfaces::msg::DefectRecord> SqliteStore::load_pending_records(int limit) {
  std::vector<inspection_interfaces::msg::DefectRecord> out;
  sqlite3* handle = static_cast<sqlite3*>(db_);
  const char* sql = R"SQL(
    SELECT defect_uuid, class_id, class_name, confidence,
           length_cm, orientation_deg, area_cm2,
           pos_x, pos_y, pos_z, snapshot_path
    FROM defects WHERE sync_status='PENDING' LIMIT ?1;
  )SQL";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(handle, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return out;
  }
  sqlite3_bind_int(stmt, 1, limit);
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    inspection_interfaces::msg::DefectRecord r;
    r.defect_uuid = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    r.is_update = true;
    r.class_id = static_cast<uint8_t>(sqlite3_column_int(stmt, 1));
    r.class_name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    r.confidence = static_cast<float>(sqlite3_column_double(stmt, 3));
    r.length_cm = static_cast<float>(sqlite3_column_double(stmt, 4));
    r.orientation_deg = static_cast<float>(sqlite3_column_double(stmt, 5));
    r.area_cm2 = static_cast<float>(sqlite3_column_double(stmt, 6));
    r.position_3d.x = sqlite3_column_double(stmt, 7);
    r.position_3d.y = sqlite3_column_double(stmt, 8);
    r.position_3d.z = sqlite3_column_double(stmt, 9);
    r.snapshot_path = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    out.push_back(std::move(r));
  }
  sqlite3_finalize(stmt);
  return out;
}

std::string SqliteStore::write_jpeg_snapshot(const std::string& uuid,
                                             const cv::Mat& bgr_image,
                                             std::vector<uint8_t>& out_jpeg_bytes) {
  out_jpeg_bytes.clear();
  const std::string path = (std::filesystem::path(storage_dir_) / (uuid + ".jpg")).string();
  if (!bgr_image.empty()) {
    cv::imencode(".jpg", bgr_image, out_jpeg_bytes, {cv::IMWRITE_JPEG_QUALITY, 85});
    cv::imwrite(path, bgr_image, {cv::IMWRITE_JPEG_QUALITY, 85});
  }
  return path;
}

}  // namespace defect_fusion_storage
