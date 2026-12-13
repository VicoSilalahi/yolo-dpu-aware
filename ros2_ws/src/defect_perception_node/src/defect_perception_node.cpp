#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cv_bridge/cv_bridge.h>
#include <opencv2/core.hpp>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/image.hpp>

#include "defect_perception_node/annotator.hpp"
#include "defect_perception_node/dpu_engine.hpp"
#include "defect_perception_node/metric_quantifier.hpp"
#include "inspection_interfaces/msg/defect_array.hpp"
#include "inspection_interfaces/msg/defect_metric.hpp"
#include "inspection_interfaces/msg/facade_geometry.hpp"

namespace defect_perception {

class DefectPerceptionNode : public rclcpp::Node {
 public:
  DefectPerceptionNode() : Node("defect_perception_node") {
    cv::setNumThreads(1);
    model_path_ = this->declare_parameter<std::string>(
        "model_path", "/workspace/checkpoints/compiled_kv260_b3136/yolov8n_seg_kv260_b3136.xmodel");
    conf_thresh_ = static_cast<float>(this->declare_parameter<double>("conf_thresh", 0.25));
    iou_thresh_ = static_cast<float>(this->declare_parameter<double>("iou_thresh", 0.45));
    geometry_timeout_ms_ = this->declare_parameter<int>("geometry_timeout_ms", 500);
    publish_annotated_image_ =
        this->declare_parameter<bool>("publish_annotated_image", true);
    publish_masks_ = this->declare_parameter<bool>("publish_masks", false);
    max_fps_ = this->declare_parameter<double>("max_fps", 10.0);

    engine_ = std::make_unique<DpuEngine>(model_path_);
    if (engine_->is_stub()) {
      RCLCPP_WARN(this->get_logger(),
                  "DpuEngine running in ENABLE_DPU=OFF stub mode (no VART/XIR).");
    } else {
      RCLCPP_INFO(this->get_logger(), "DpuEngine loaded model: %s", model_path_.c_str());
    }

    geom_sub_ = this->create_subscription<inspection_interfaces::msg::FacadeGeometry>(
        "/facade/geometry", rclcpp::QoS(10),
        [this](const inspection_interfaces::msg::FacadeGeometry::SharedPtr msg) {
          latest_geom_ = *msg;
          latest_geom_rx_ = this->now();
        });

    img_sub_ = this->create_subscription<sensor_msgs::msg::Image>(
        "/camera/color/image_raw", rclcpp::SensorDataQoS(),
        std::bind(&DefectPerceptionNode::on_image, this, std::placeholders::_1));

    defects_pub_ = this->create_publisher<inspection_interfaces::msg::DefectArray>(
        "/inspection/defects", rclcpp::QoS(10));
  }

 private:
  void on_image(const sensor_msgs::msg::Image::ConstSharedPtr& msg) {
    if (max_fps_ > 0.0) {
      const auto now = std::chrono::steady_clock::now();
      const double min_dt_ms = 1000.0 / max_fps_;
      if (last_infer_tp_.time_since_epoch().count() > 0 &&
          std::chrono::duration<double, std::milli>(now - last_infer_tp_).count() < min_dt_ms) {
        return;
      }
      last_infer_tp_ = now;
    }
    if (!latest_geom_.has_value() || !latest_geom_->is_valid) {
      RCLCPP_WARN_THROTTLE(this->get_logger(), *this->get_clock(), 2000,
                           "Dropping frame: no valid /facade/geometry");
      return;
    }

    const auto age_ms = (this->now() - latest_geom_rx_).nanoseconds() / 1000000;
    if (age_ms > geometry_timeout_ms_) {
      RCLCPP_WARN_THROTTLE(this->get_logger(), *this->get_clock(), 2000,
                           "Dropping frame: /facade/geometry stale (%ld ms > %d ms)",
                           age_ms, geometry_timeout_ms_);
      return;
    }

    cv_bridge::CvImageConstPtr cv_ptr;
    try {
      cv_ptr = cv_bridge::toCvShare(msg, "bgr8");
    } catch (const cv_bridge::Exception& e) {
      RCLCPP_ERROR(this->get_logger(), "cv_bridge exception: %s", e.what());
      return;
    }

    InferenceConfig cfg;
    cfg.conf_thresh = conf_thresh_;
    cfg.iou_thresh = iou_thresh_;

    const auto t0 = std::chrono::steady_clock::now();
    std::vector<Detection> detections;
    engine_->infer(cv_ptr->image, cfg, detections);
    const auto t1 = std::chrono::steady_clock::now();
    if (detections.empty()) {
      return;
    }

    inspection_interfaces::msg::DefectArray out_msg;
    out_msg.header = msg->header;
    out_msg.gsd_mm_per_px = latest_geom_->gsd_mm_per_px;
    out_msg.tilt_angle_rad = latest_geom_->tilt_angle_rad;

    if (publish_annotated_image_) {
      cv::Mat annotated = cv_ptr->image.clone();
      AnnotationRenderer::draw(annotated, detections);
      out_msg.annotated_image =
          *cv_bridge::CvImage(msg->header, "bgr8", annotated).toImageMsg();
    }

    uint32_t local_id = 0;
    for (const auto& det : detections) {
      const auto metrics = MetricQuantifier::quantify(
          det.mask, det.bbox, latest_geom_->gsd_mm_per_px,
          latest_geom_->tilt_angle_rad);

      inspection_interfaces::msg::DefectMetric dm;
      dm.local_id = local_id++;
      dm.class_id = static_cast<uint8_t>(det.class_id);
      dm.class_name = det.class_name;
      dm.confidence = det.confidence;
      dm.bbox_xyxy = {det.bbox.x, det.bbox.y,
                      det.bbox.x + det.bbox.width,
                      det.bbox.y + det.bbox.height};
      dm.centroid_px = {metrics.centroid_x_px, metrics.centroid_y_px};
      dm.length_cm = metrics.length_cm;
      dm.orientation_deg = metrics.orientation_deg;
      dm.area_cm2 = metrics.area_cm2;
      if (publish_masks_) {
        dm.mask = *cv_bridge::CvImage(msg->header, "mono8", det.mask).toImageMsg();
      }
      out_msg.detections.push_back(std::move(dm));
    }

    defects_pub_->publish(std::move(out_msg));
    const auto t2 = std::chrono::steady_clock::now();
    if (++frame_count_ % 15 == 0) {
      const double infer_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
      const double post_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
      RCLCPP_INFO(this->get_logger(), "Frame %zu: infer=%.1fms post=%.1fms (total=%.1fms)",
                  frame_count_, infer_ms, post_ms, infer_ms + post_ms);
    }
  }

  std::string model_path_;
  float conf_thresh_ = 0.25f;
  float iou_thresh_ = 0.45f;
  int geometry_timeout_ms_ = 500;
  bool publish_annotated_image_ = true;
  bool publish_masks_ = false;
  double max_fps_ = 10.0;
  std::chrono::steady_clock::time_point last_infer_tp_;
  std::size_t frame_count_ = 0;

  std::unique_ptr<DpuEngine> engine_;
  std::optional<inspection_interfaces::msg::FacadeGeometry> latest_geom_;
  rclcpp::Time latest_geom_rx_;

  rclcpp::Subscription<inspection_interfaces::msg::FacadeGeometry>::SharedPtr geom_sub_;
  rclcpp::Subscription<sensor_msgs::msg::Image>::SharedPtr img_sub_;
  rclcpp::Publisher<inspection_interfaces::msg::DefectArray>::SharedPtr defects_pub_;
};

}  // namespace defect_perception

int main(int argc, char** argv) {
  rclcpp::init(argc, argv);
  rclcpp::spin(std::make_shared<defect_perception::DefectPerceptionNode>());
  rclcpp::shutdown();
  return 0;
}
