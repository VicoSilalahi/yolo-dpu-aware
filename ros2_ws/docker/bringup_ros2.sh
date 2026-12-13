#!/bin/bash
# Bring up the KV260 DPU overlay (B3136 or B4096) and launch the ROS 2 Humble container.
# Usage:
#   ./bringup_ros2.sh          # B3136 (kv260-smartcam)
#   ./bringup_ros2.sh b3136    # B3136 (kv260-smartcam)
#   ./bringup_ros2.sh b4096    # B4096 (kv260-benchmark-b4096)

set -e

ARCH="${1:-b3136}"
ARCH="${ARCH#--}"
ARCH="${ARCH#-}"

case "$ARCH" in
  b3136)
    APP="kv260-smartcam"
    MODEL_PATH="/workspace/checkpoints/compiled_kv260_b3136/yolov8n_seg_kv260_b3136.xmodel"
    ;;
  b4096)
    APP="kv260-benchmark-b4096"
    MODEL_PATH="/workspace/checkpoints/compiled_kv260_b4096/yolov8n_seg_kv260_b4096.xmodel"
    ;;
  *)
    echo "Usage: $0 [b3136|b4096]"
    exit 1
    ;;
esac

sudo xmutil unloadapp || true
sudo xmutil loadapp "$APP"
sudo xmutil listapps

XCLBIN="/lib/firmware/xilinx/${APP}/${APP}.xclbin"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

docker run --rm -it --privileged \
  --network=host \
  --ipc=host \
  -v /dev:/dev \
  -v /lib/firmware/xilinx:/lib/firmware/xilinx \
  -v /usr/lib/libxrt_core.so.2:/usr/lib/libxrt_core.so.2:ro \
  -v /usr/lib/libxrt_coreutil.so.2:/usr/lib/libxrt_coreutil.so.2:ro \
  -v "$REPO_ROOT":/workspace \
  -w /workspace/ros2_ws \
  -e XLNX_VART_FIRMWARE="$XCLBIN" \
  -e DPU_ARCH="$ARCH" \
  -e DEFAULT_MODEL_PATH="$MODEL_PATH" \
  kv260-ros2:humble bash
