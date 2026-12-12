#pragma once

#include <string>
#include <geometry_msgs/msg/point.hpp>
#include <rclcpp/time.hpp>
#include <tf2_ros/buffer.h>

namespace defect_fusion_storage {

struct CameraIntrinsics {
  double fx = 0.0;
  double fy = 0.0;
  double cx = 0.0;
  double cy = 0.0;
  bool valid = false;
};

class RecordBinder {
 public:
  /// Back-projects pixel (u, v) at depth Z=distance_m into camera frame,
  /// then transforms into `target_frame` via TF2.
  static bool backproject_and_transform(
      float u, float v, float distance_m,
      const CameraIntrinsics& intrinsics,
      const std::string& source_frame,
      const std::string& target_frame,
      const rclcpp::Time& stamp,
      tf2_ros::Buffer& tf_buffer,
      int tf_timeout_ms,
      geometry_msgs::msg::Point& out_point);
};

}  // namespace defect_fusion_storage
