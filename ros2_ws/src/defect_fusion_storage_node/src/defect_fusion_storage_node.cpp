#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cv_bridge/cv_bridge.h>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/camera_info.hpp>
#include <std_msgs/msg/string.hpp>
#include <tf2_ros/buffer.h>
#include <tf2_ros/transform_listener.h>

#include "defect_fusion_storage_node/record_binder.hpp"
#include "defect_fusion_storage_node/spatial_deduplicator.hpp"
#include "defect_fusion_storage_node/sqlite_store.hpp"
#include "inspection_interfaces/msg/defect_array.hpp"
#include "inspection_interfaces/msg/defect_record.hpp"
#include "inspection_interfaces/msg/facade_geometry.hpp"

namespace defect_fusion_storage {

class DefectFusionStorageNode : public rclcpp::Node {
 public:
  DefectFusionStorageNode() : Node("defect_fusion_storage_node") {
    building_frame_ = this->declare_parameter<std::string>("building_frame", "building_frame");
    storage_dir_ = this->declare_parameter<std::string>("storage_dir", "/tmp/inspection_snapshots");
    db_path_ = this->declare_parameter<std::string>("db_path", "/tmp/inspection_snapshots/defects.db");
    dedup_radius_m_ = this->declare_parameter<double>("dedup_radius_m", 0.30);
    conf_hysteresis_ = static_cast<float>(this->declare_parameter<double>("conf_hysteresis", 0.10));
    tf_timeout_ms_ = this->declare_parameter<int>("tf_timeout_ms", 50);
    republish_period_s_ = this->declare_parameter<double>("republish_period_s", 5.0);

    tf_buffer_ = std::make_unique<tf2_ros::Buffer>(this->get_clock());
    tf_listener_ = std::make_shared<tf2_ros::TransformListener>(*tf_buffer_);

    dedup_ = std::make_unique<SpatialDeduplicator>(dedup_radius_m_, conf_hysteresis_);
    store_ = std::make_unique<SqliteStore>(db_path_, storage_dir_);
    dedup_->load_existing(store_->load_all_entries());

    cam_info_sub_ = this->create_subscription<sensor_msgs::msg::CameraInfo>(
        "/camera/color/camera_info", rclcpp::QoS(10),
        [this](const sensor_msgs::msg::CameraInfo::SharedPtr msg) {
          intrinsics_.fx = msg->k[0];
          intrinsics_.fy = msg->k[4];
          intrinsics_.cx = msg->k[2];
          intrinsics_.cy = msg->k[5];
          intrinsics_.valid = (intrinsics_.fx > 0.0 && intrinsics_.fy > 0.0);
        });

    geom_sub_ = this->create_subscription<inspection_interfaces::msg::FacadeGeometry>(
        "/facade/geometry", rclcpp::QoS(10),
        [this](const inspection_interfaces::msg::FacadeGeometry::SharedPtr msg) {
          if (msg->is_valid) {
            latest_distance_m_ = msg->distance_m;
          }
        });

    defects_sub_ = this->create_subscription<inspection_interfaces::msg::DefectArray>(
        "/inspection/defects", rclcpp::QoS(10),
        std::bind(&DefectFusionStorageNode::on_defects, this, std::placeholders::_1));

    ack_sub_ = this->create_subscription<std_msgs::msg::String>(
        "/inspection/ack", rclcpp::QoS(10),
        [this](const std_msgs::msg::String::SharedPtr msg) {
          store_->mark_sent(msg->data);
        });

    records_pub_ = this->create_publisher<inspection_interfaces::msg::DefectRecord>(
        "/inspection/records", rclcpp::QoS(10));

    republish_timer_ = this->create_wall_timer(
        std::chrono::duration<double>(republish_period_s_),
        [this]() {
          for (auto& rec : store_->load_pending_records()) {
            rec.header.stamp = this->now();
            rec.header.frame_id = building_frame_;
            records_pub_->publish(rec);
          }
        });
  }

 private:
  void on_defects(const inspection_interfaces::msg::DefectArray::ConstSharedPtr& msg) {
    if (!intrinsics_.valid || !latest_distance_m_.has_value()) {
      RCLCPP_WARN_THROTTLE(this->get_logger(), *this->get_clock(), 2000,
                           "Waiting for CameraInfo and valid FacadeGeometry");
      return;
    }

    cv::Mat annotated_bgr;
    try {
      annotated_bgr = cv_bridge::toCvCopy(msg->annotated_image, "bgr8")->image;
    } catch (const cv_bridge::Exception& e) {
      RCLCPP_ERROR(this->get_logger(), "cv_bridge exception: %s", e.what());
      return;
    }

    for (const auto& det : msg->detections) {
      geometry_msgs::msg::Point pos_3d;
      const bool ok = RecordBinder::backproject_and_transform(
          det.centroid_px[0], det.centroid_px[1], *latest_distance_m_,
          intrinsics_, msg->header.frame_id, building_frame_,
          rclcpp::Time(msg->header.stamp), *tf_buffer_, tf_timeout_ms_, pos_3d);
      if (!ok) {
        RCLCPP_WARN_THROTTLE(this->get_logger(), *this->get_clock(), 2000,
                             "TF2 lookup failed from %s to %s",
                             msg->header.frame_id.c_str(), building_frame_.c_str());
        continue;
      }

      const auto res = dedup_->evaluate(det.class_id, det.confidence, pos_3d);
      if (res.suppress) {
        continue;
      }

      inspection_interfaces::msg::DefectRecord rec;
      rec.header.stamp = msg->header.stamp;
      rec.header.frame_id = building_frame_;
      rec.defect_uuid = res.defect_uuid;
      rec.is_update = res.is_update;
      rec.class_id = det.class_id;
      rec.class_name = det.class_name;
      rec.confidence = det.confidence;
      rec.length_cm = det.length_cm;
      rec.orientation_deg = det.orientation_deg;
      rec.area_cm2 = det.area_cm2;
      rec.position_3d = pos_3d;
      rec.snapshot_path = store_->write_jpeg_snapshot(
          res.defect_uuid, annotated_bgr, rec.jpeg_bytes);

      store_->upsert_record(rec);
      records_pub_->publish(rec);
    }
  }

  std::string building_frame_;
  std::string storage_dir_;
  std::string db_path_;
  double dedup_radius_m_ = 0.30;
  float conf_hysteresis_ = 0.10f;
  int tf_timeout_ms_ = 50;
  double republish_period_s_ = 5.0;

  CameraIntrinsics intrinsics_;
  std::optional<float> latest_distance_m_;

  std::unique_ptr<tf2_ros::Buffer> tf_buffer_;
  std::shared_ptr<tf2_ros::TransformListener> tf_listener_;
  std::unique_ptr<SpatialDeduplicator> dedup_;
  std::unique_ptr<SqliteStore> store_;

  rclcpp::Subscription<sensor_msgs::msg::CameraInfo>::SharedPtr cam_info_sub_;
  rclcpp::Subscription<inspection_interfaces::msg::FacadeGeometry>::SharedPtr geom_sub_;
  rclcpp::Subscription<inspection_interfaces::msg::DefectArray>::SharedPtr defects_sub_;
  rclcpp::Subscription<std_msgs::msg::String>::SharedPtr ack_sub_;
  rclcpp::Publisher<inspection_interfaces::msg::DefectRecord>::SharedPtr records_pub_;
  rclcpp::TimerBase::SharedPtr republish_timer_;
};

}  // namespace defect_fusion_storage

int main(int argc, char** argv) {
  rclcpp::init(argc, argv);
  rclcpp::spin(std::make_shared<defect_fusion_storage::DefectFusionStorageNode>());
  rclcpp::shutdown();
  return 0;
}
