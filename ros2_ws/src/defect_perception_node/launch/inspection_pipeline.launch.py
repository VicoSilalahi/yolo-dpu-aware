import os
from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument, OpaqueFunction
from launch.conditions import IfCondition
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node


def _resolve_model_path(context, *args, **kwargs):
    model_path = LaunchConfiguration("model_path").perform(context)
    dpu_arch = LaunchConfiguration("dpu_arch").perform(context).lower()
    if not model_path:
        if dpu_arch == "b4096":
            model_path = "/workspace/checkpoints/compiled_kv260_b4096/yolov8n_seg_kv260_b4096.xmodel"
        else:
            model_path = "/workspace/checkpoints/compiled_kv260_b3136/yolov8n_seg_kv260_b3136.xmodel"

    pkg_share = get_package_share_directory("defect_perception_node")
    perception_yaml = os.path.join(pkg_share, "config", "perception_params.yaml")
    fusion_yaml = os.path.join(pkg_share, "config", "fusion_storage_params.yaml")

    return [
        Node(
            package="defect_perception_node",
            executable="defect_perception_node",
            name="defect_perception_node",
            output="screen",
            parameters=[perception_yaml, {"model_path": model_path}],
        ),
        Node(
            package="defect_fusion_storage_node",
            executable="defect_fusion_storage_node",
            name="defect_fusion_storage_node",
            output="screen",
            parameters=[fusion_yaml],
        ),
    ]


def generate_launch_description():
    mock_geom = LaunchConfiguration("mock_geometry")

    return LaunchDescription([
        DeclareLaunchArgument("dpu_arch", default_value="b3136",
                              description="Target KV260 DPU architecture: b3136 or b4096"),
        DeclareLaunchArgument("model_path", default_value="",
                              description="Optional explicit .xmodel path (overrides dpu_arch default)"),
        DeclareLaunchArgument("mock_geometry", default_value="false",
                              description="Launch static TF2 + mock CameraInfo + mock FacadeGeometry"),
        OpaqueFunction(function=_resolve_model_path),
        Node(
            package="tf2_ros",
            executable="static_transform_publisher",
            name="mock_building_tf",
            arguments=["0", "0", "0", "0", "0", "0", "building_frame", "camera_color_optical_frame"],
            condition=IfCondition(mock_geom),
        ),
    ])
