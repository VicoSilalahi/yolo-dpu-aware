#!/usr/bin/env bash
# Launch all ROS 2 inspection & telemetry nodes inside a tmux session.
# Usage (inside kv260-ros2:humble container):
#   ./scripts/run_inspection_tmux.sh [--dpu b4096|b3136] [--gs-ip 192.168.50.2] [--fps 15]
# Detach: Ctrl+b, then d
# Reattach: tmux attach -t kv260
# Stop all: tmux kill-session -t kv260

set -euo pipefail

SESSION="kv260"
DPU_ARCH="${DPU_ARCH:-b4096}"
GS_IP="192.168.50.2"
CAM_FPS="15"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --dpu) DPU_ARCH="$2"; shift 2 ;;
    --gs-ip) GS_IP="$2"; shift 2 ;;
    --fps) CAM_FPS="$2"; shift 2 ;;
    -h|--help)
      echo "Usage: $0 [--dpu b4096|b3136] [--gs-ip <laptop_ip>] [--fps 15|30]"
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

# Window 0: Perception & Storage
tmux new-session -d -s "${SESSION}" -n "perception" \
  "bash -lc '${ENV_SETUP} && LD_PRELOAD=/usr/local/lib/libxrt_shim.so ros2 launch defect_perception_node inspection_pipeline.launch.py dpu_arch:=${DPU_ARCH} mock_geometry:=true; exec bash'"

# Window 1: RealSense D455
tmux new-window -t "${SESSION}" -n "realsense" \
  "bash -lc 'source /opt/ros/humble/setup.bash && ros2 launch realsense2_camera rs_launch.py camera_namespace:=/ camera_name:=camera rgb_camera.color_profile:=640x480x${CAM_FPS} depth_module.depth_profile:=640x480x${CAM_FPS}; exec bash'"

# Window 2: Mock /facade/geometry
tmux new-window -t "${SESSION}" -n "geometry" \
  "bash -lc '${ENV_SETUP} && ros2 topic pub -r 10 /facade/geometry inspection_interfaces/msg/FacadeGeometry \"{is_valid: true, distance_m: 1.5, gsd_mm_per_px: 1.0, tilt_angle_rad: 0.0}\"; exec bash'"

# Window 3: Telemetry Bridge
tmux new-window -t "${SESSION}" -n "telemetry" \
  "bash -lc '${ENV_SETUP} && ros2 run comm_telemetry_node telemetry_bridge_node --ros-args -p gs_ip:=${GS_IP}; exec bash'"

tmux select-window -t "${SESSION}:0"
exec tmux attach -t "${SESSION}"
