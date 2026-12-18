#!/usr/bin/env bash
# Record a Kalibr calibration bag (IR stereo + combined IMU) on the Kria host.
# Usage (on Kria host):
#   ./ros2_ws/scripts/record_calib_bag.sh [output_name] [duration_seconds]
#   INFRA_PROFILE=640x480x15 ./ros2_ws/scripts/record_calib_bag.sh calib_bag 60
# Press Ctrl+C to stop early; the bag is finalized cleanly.
#
# Motion-helper: once the recorder has subscribed to all topics, the script
# prints timed motion cues (for a 60 s capture) so you know when to change
# the camera movement. For Kalibr camera-IMU calibration the D455 (camera+IMU)
# must be moved together in front of a STATIONARY checkerboard.

set -euo pipefail

BAG_NAME="${1:-calib_bag}"
DURATION="${2:-${DURATION:-45}}"
INFRA_PROFILE="${INFRA_PROFILE:-640x480x15}"
CONTAINER="kv260-ros2"
BAG_PATH="/workspace/${BAG_NAME}"
LOG_PATH="/tmp/bag_rec.log"

sudo swapon /swapfile 2>/dev/null || true
docker start "${CONTAINER}" >/dev/null

echo "Starting RealSense D455 (${INFRA_PROFILE}, IR emitter off)..."
docker exec "${CONTAINER}" bash -c 'pkill -f "[r]ealsense2_camera_node" || true'
sleep 1

# The container's realsense2_camera v4.59.2 does not support
# depth_module.emitter_enabled, so turn the projector off via librealsense.
if ! docker exec "${CONTAINER}" test -x /tmp/set_emitter; then
  echo "Building set_emitter helper..."
  docker exec "${CONTAINER}" bash -c \
    'g++ -O2 /workspace/ros2_ws/scripts/set_emitter.cpp -I/usr/local/include -L/usr/local/lib -lrealsense2 -Wl,-rpath,/usr/local/lib -o /tmp/set_emitter'
fi
docker exec "${CONTAINER}" /tmp/set_emitter 0

docker exec -d "${CONTAINER}" bash -c \
  "source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && ros2 launch realsense2_camera rs_launch.py initial_reset:=false enable_sync:=true enable_gyro:=true enable_accel:=true unite_imu_method:=2 enable_infra1:=true enable_infra2:=true enable_color:=false enable_depth:=false depth_module.infra_profile:=${INFRA_PROFILE} > /tmp/rs_calib.log 2>&1"

echo "Waiting 6s for RealSense to initialize..."
sleep 6

echo "Removing existing ${BAG_PATH} if present..."
docker exec "${CONTAINER}" rm -rf "${BAG_PATH}" "${LOG_PATH}"

# Motion cue schedule in seconds from the actual start of recording.
CUE_TIMES=(0 3 11 19 27 35 43 51 58)
CUE_MSGS=(
  "HOLD STILL    - keep camera still, board centered in both views (~1.0 m)"
  "CENTER SWAY   - move camera gently left/right +/-15 cm, up/down +/-8 cm; keep board centered (~1.0 m)"
  "DEPTH         - move camera in to ~0.7 m, back out to ~1.2 m, return ~1.0 m"
  "ROLL          - rotate camera around optical axis +/-20-25 deg; keep whole board in both views"
  "PITCH         - tilt/camera arc up-down ~15-20 deg; keep whole board in both views"
  "YAW           - rotate/camera arc left-right ~20-25 deg around board center; keep board centered"
  "VIEW CORNERS  - aim board into top-left, top-right, bottom-right, bottom-left, then center (1.0-1.2 m)"
  "FIGURE-EIGHT  - smooth combined camera movement, small roll/pitch/yaw, 0.8-1.2 m"
  "HOLD STILL    - centered at ~1.0 m"
)

motion_timer() {
  local start=$SECONDS
  local i target wait remaining
  for i in "${!CUE_TIMES[@]}"; do
    target=${CUE_TIMES[$i]}
    if (( target >= DURATION )); then
      break
    fi
    wait=$(( target - (SECONDS - start) ))
    if (( wait > 0 )); then sleep "${wait}"; fi
    printf '\n[CALIB %02ds] %s\n' "${target}" "${CUE_MSGS[$i]}"
  done
  remaining=$(( DURATION - (SECONDS - start) ))
  if (( remaining > 0 )); then sleep "${remaining}"; fi
  printf '\n[CALIB %02ds] STOP\n' "${DURATION}"
}

echo "Starting rosbag2 recorder (waiting for DDS discovery)..."
docker exec -d "${CONTAINER}" bash -c \
  "source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && timeout --signal=INT --kill-after=5 $((DURATION + 30)) ros2 bag record -o ${BAG_PATH} /camera/camera/infra1/image_rect_raw /camera/camera/infra2/image_rect_raw /camera/camera/imu > ${LOG_PATH} 2>&1"

# Wait until the recorder has subscribed to all three topics. This aligns the
# cue timer with the first usable data instead of the process start (DDS
# discovery previously took ~7 s and silently ate the first motion phase).
READY=0
for _ in $(seq 1 40); do
  if docker exec "${CONTAINER}" grep -q "All requested topics are subscribed" "${LOG_PATH}" 2>/dev/null; then
    READY=1
    break
  fi
  sleep 0.5
done
if [[ ${READY} -ne 1 ]]; then
  echo "Recorder did not become ready in time; see ${LOG_PATH} in container" >&2
  docker exec "${CONTAINER}" cat "${LOG_PATH}" >&2 || true
  docker exec "${CONTAINER}" bash -c 'pkill -f "[r]ealsense2_camera_node" || true'
  exit 1
fi
sleep 0.3

echo "Recording live for ${DURATION}s — FOLLOW THE CUES BELOW"
motion_timer

echo "Stopping recording..."
docker exec "${CONTAINER}" bash -c "pkill -INT -f '[r]os2 bag record -o ${BAG_PATH}' || true"

# Wait for rosbag2 to finalize metadata.yaml.
for _ in $(seq 1 30); do
  if docker exec "${CONTAINER}" test -f "${BAG_PATH}/metadata.yaml"; then
    break
  fi
  sleep 0.5
done
sleep 1

docker exec "${CONTAINER}" bash -c 'pkill -f "[r]ealsense2_camera_node" || true'
echo "Recording finished. Bag saved in container at ${BAG_PATH}"
echo "Host path: /home/ubuntu/yolo-dpu-aware/${BAG_NAME}"
docker exec "${CONTAINER}" tail -6 "${LOG_PATH}" || true
