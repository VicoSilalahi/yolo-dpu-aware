#!/usr/bin/env bash
# Launch RealSense D455, OpenVINS, defect perception, and Foxglove Bridge in tmux.
# Usage (inside kv260-ros2 container):
#   ./scripts/run_openvins_tmux.sh [--fps 15] [--port 8765]
# Detach: Ctrl+b, then d
# Reattach: tmux attach -t openvins
# Stop all: tmux kill-session -t openvins

set -euo pipefail

SESSION="openvins"
CAM_FPS="15"
FOXGLOVE_PORT="8765"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --fps) CAM_FPS="$2"; shift 2 ;;
    --port) FOXGLOVE_PORT="$2"; shift 2 ;;
    -h|--help)
      echo "Usage: $0 [--fps 15|30] [--port 8765]"
      exit 0
      ;;
    *) echo "Unknown arg: $1"; exit 1 ;;
  esac
done

if ! command -v tmux >/dev/null 2>&1; then
  echo "tmux not found. Installing tmux..."
  apt-get update && apt-get install -y tmux
fi

if tmux has-session -t "${SESSION}" 2>/dev/null; then
  echo "Session '${SESSION}' already running. Attaching..."
  exec tmux attach -t "${SESSION}"
fi

ENV_SETUP="source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash"

# The container's realsense2_camera v4.59.2 does not support
# depth_module.emitter_enabled, so turn the IR projector off via librealsense.
if [[ ! -x /tmp/set_emitter ]]; then
  g++ -O2 /workspace/ros2_ws/scripts/set_emitter.cpp -I/usr/local/include -L/usr/local/lib -lrealsense2 -Wl,-rpath,/usr/local/lib -o /tmp/set_emitter || true
fi
pkill -f "[r]ealsense2_camera_node" || true
sleep 1
/tmp/set_emitter 0 || true

# Window 0: RealSense D455 (640x480, IR emitter off for VIO)
tmux new-session -d -s "${SESSION}" -n "realsense" \
  "bash -lc '${ENV_SETUP} && ros2 launch realsense2_camera rs_launch.py enable_gyro:=true enable_accel:=true unite_imu_method:=2 enable_infra1:=true enable_infra2:=true enable_color:=true enable_depth:=false depth_module.infra_profile:=640x480x${CAM_FPS} rgb_camera.color_profile:=640x480x${CAM_FPS}; exec bash'"

# Window 1: OpenVINS + imu->camera_link TF bridge (wait 3s for RealSense topics)
tmux new-window -a -t "${SESSION}" -n "openvins" \
  "bash -lc '${ENV_SETUP} && sleep 3 && ros2 run tf2_ros static_transform_publisher 0.030 -0.007 -0.016 0 0 0 imu camera_link >/dev/null 2>&1 & ros2 launch ov_msckf subscribe.launch.py config:=rs_d455; exec bash'"

# Window 2: Defect Perception & Deduplication Pipeline (preload shim + glog 0.5.0 for VART/XRT)
tmux new-window -a -t "${SESSION}" -n "perception" \
  "bash -lc '${ENV_SETUP} && LD_PRELOAD=/usr/local/lib/libxrt_shim.so:/usr/local/lib/libglog.so.0.5.0 ros2 launch defect_perception_node inspection_pipeline.launch.py; exec bash'"

# Window 3: Foxglove Bridge (whitelisted topics only)
tmux new-window -a -t "${SESSION}" -n "foxglove" \
  "bash -lc '${ENV_SETUP} && ros2 run foxglove_bridge foxglove_bridge --ros-args -p port:=${FOXGLOVE_PORT} -p \"topic_whitelist:=[\\\"/ov_msckf/.*\\\",\\\"/tf\\\",\\\"/tf_static\\\",\\\"/facade/.*\\\"]\"; exec bash'"

tmux select-window -t "${SESSION}:realsense"
exec tmux attach -t "${SESSION}"
