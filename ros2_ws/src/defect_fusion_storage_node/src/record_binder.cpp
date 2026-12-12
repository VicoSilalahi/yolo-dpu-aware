#include "defect_fusion_storage_node/record_binder.hpp"

#include <chrono>
#include <geometry_msgs/msg/point_stamped.hpp>
#include <tf2/exceptions.h>
#include <tf2/time.h>
#include <tf2_geometry_msgs/tf2_geometry_msgs.hpp>

namespace defect_fusion_storage {

bool RecordBinder::backproject_and_transform(
    float u, float v, float distance_m,
    const CameraIntrinsics& intrinsics,
    const std::string& source_frame,
    const std::string& target_frame,
    const rclcpp::Time& stamp,
    tf2_ros::Buffer& tf_buffer,
    int tf_timeout_ms,
    geometry_msgs::msg::Point& out_point) {
  if (!intrinsics.valid || intrinsics.fx <= 0.0 || intrinsics.fy <= 0.0 ||
      distance_m <= 0.0f) {
    return false;
  }

  // Pinhole back-projection from pixel (u, v) at depth Z=distance_m into camera 3D frame.
  geometry_msgs::msg::PointStamped cam_pt;
  cam_pt.header.frame_id = source_frame;
  cam_pt.header.stamp = stamp;
  cam_pt.point.x = (static_cast<double>(u) - intrinsics.cx) * distance_m / intrinsics.fx;
  cam_pt.point.y = (static_cast<double>(v) - intrinsics.cy) * distance_m / intrinsics.fy;
  cam_pt.point.z = static_cast<double>(distance_m);

  if (source_frame == target_frame) {
    out_point = cam_pt.point;
    return true;
  }

  // Transform to target_frame at exact stamp; fall back to latest TF if extrapolation fails.
  // This avoids dropping detections when TF2 publishers slightly lag behind camera frames.
  try {
    auto tf_stamped = tf_buffer.lookupTransform(
        target_frame, source_frame, stamp,
        tf2::durationFromSec(static_cast<double>(tf_timeout_ms) / 1000.0));
    geometry_msgs::msg::PointStamped world_pt;
    tf2::doTransform(cam_pt, world_pt, tf_stamped);
    out_point = world_pt.point;
    return true;
  } catch (const tf2::TransformException&) {
    // Transform to target_frame at exact stamp; fall back to latest TF if extrapolation fails.
  // This avoids dropping detections when TF2 publishers slightly lag behind camera frames.
  try {
      auto tf_latest = tf_buffer.lookupTransform(
          target_frame, source_frame, tf2::TimePointZero);
      geometry_msgs::msg::PointStamped world_pt;
      tf2::doTransform(cam_pt, world_pt, tf_latest);
      out_point = world_pt.point;
      return true;
    } catch (const tf2::TransformException&) {
      return false;
    }
  }
}

}  // namespace defect_fusion_storage
