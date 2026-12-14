# ROS 2 Humble Workspace (`ros2_ws`) — KV260 Defect Inspection & Telemetry

Onboard ROS 2 Humble workspace for **AMD Kria KV260** (`B4096` / `B3136` DPU) running Ubuntu 22.04 LTS + Vitis AI 3.5, paired with a standalone Python Ground Station visualizer over Tailscale/LAN.

---

## 1. Architecture & Design Rationale ("Why It's Built This Way")

| Component | Location | Role | Why |
| :--- | :--- | :--- | :--- |
| `inspection_interfaces` | `ros2_ws/src/inspection_interfaces/` | Custom `.msg` contracts (`FacadeGeometry`, `DefectMetric`, `DefectArray`, `DefectRecord`, `LinkHealth`, `DefectAck`, `ProximityAlert`) | Decouples perception, 3D fusion/storage, and telemetry per ICD #1 & #2. |
| `defect_perception_node` | `ros2_ws/src/defect_perception_node/` | YOLOv8-seg DPU inference (`VART`/`XIR`), DFL + bbox-only proto mask decode, physical `cm`/`cm²` quantification | `Release` (`-O3`), 256-entry LUT, `publish_annotated_image: false`, and `max_fps=10.0` achieve **`62.5 ms/frame`** (`infer=44.1 ms, post=18.3 ms`) while leaving CPU headroom for OpenVINS. |
| `defect_fusion_storage_node` | `ros2_ws/src/defect_fusion_storage_node/` | TF2 3D back-projection, 0.30 m spatial deduplication, SQLite3 WAL + JPEG snapshot store | Keeps evidence self-contained onboard even if the wireless link drops. |
| `comm_telemetry_node` | `ros2_ws/src/comm_telemetry_node/` | Built-in `asyncio` RFC 6455 WebSocket server (`:8765`), `1 Hz` `LinkHealth`, `480×360` preview | Built-in `asyncio` avoids `python3-websockets` version mismatches; `json_len=0` WS preview frames work through WSL2 NAT without UDP port forwarding. |
| `ground_station/visualizer.py` | `ground_station/` (PC) | Standalone Python client: receives `[4B len][JSON][JPEG]` records, sends ACKs, overlays live `DefectArray` boxes | Runs directly on PC/WSL2 without ROS 2 or C++ build tools. |

---

## 2. Fresh Kria KV260 Setup (Ubuntu 22.04 LTS)

### 2.1 Initial OS, `apt`, & Xilinx Hardware Setup
1. **Force IPv4 for `apt` (fixes slow/stalled IPv6 mirrors on Kria):**
   ```bash
   echo 'Acquire::ForceIPv4 "true";' | sudo tee /etc/apt/apt.conf.d/99force-ipv4
   sudo apt update && sudo apt upgrade -y
   ```
2. **Install Xilinx Kria config, `xmutil` overlays, and Docker:**
   ```bash
   sudo snap install xlnx-config --classic --channel=2.x
   sudo xlnx-config.sysinit
   sudo apt install -y docker.io git
   sudo usermod -aG docker $USER
   newgrp docker
   ```
3. **Verify DPU overlays:**
   ```bash
   sudo xmutil listapps
   # Expect: kv260-benchmark-b4096, kv260-smartcam (b3136)
   ```

### 2.2 Vitis AI 3.5 Runtime `.deb`s & Docker Image (`kv260-ros2:humble`)
Vitis AI 3.5 ships `.rpm`s for `aarch64`. Convert them to `.deb`s with `alien -d` and place them in `ros2_ws/docker/vitis_ai_debs/` before building:
```bash
cd ~/yolo-dpu-aware/ros2_ws/docker
docker build -f Dockerfile.kv260-ros2 -t kv260-ros2:humble .
```
> **Why `glog 0.5.0`, `boost_filesystem 1.80.0`, and `libxrt_shim.so` are needed:**  
> Vitis AI 3.5's converted `.rpm`s link against `libglog.so.0`, `libboost_filesystem.so.1.80.0`, and `xclIPSetReadRange` (absent in Kria's XRT 2.13.0). `Dockerfile.kv260-ros2` + `libxrt_shim.so` (via `LD_PRELOAD`) resolve all three cleanly.

---

## 3. Building the Workspace

### On `x86_64` PC (Stub Mode + Unit Tests)
```bash
cd ~/yolo-dpu-aware/ros2_ws
source /opt/ros/humble/setup.bash
colcon build --cmake-args -DENABLE_DPU=OFF
colcon test --packages-select defect_perception_node defect_fusion_storage_node
colcon test-result --verbose
```

### On KV260 (Inside `kv260-ros2:humble` Container)
```bash
cd /workspace/ros2_ws
source /opt/ros/humble/setup.bash
colcon build --cmake-args -DENABLE_DPU=ON
```
*(Both C++ packages default `CMAKE_BUILD_TYPE` to `Release` (`-O3`) when unset.)*

---

## 4. Running End-to-End (KV260 ↔ PC)

### Quick Start (Single `tmux` Script Inside Container)
After starting the container (`./ros2_ws/docker/bringup_ros2.sh b4096` or `b3136`), launch all 4 nodes (`perception`, `realsense`, `geometry`, `telemetry`) in one command:
```bash
cd /workspace/ros2_ws
./scripts/run_inspection_tmux.sh --dpu b4096 --gs-ip 192.168.50.2 --fps 15
```
- **Arguments:**
  - `--dpu <b4096|b3136>` — DPU architecture matching the loaded `xmutil` overlay (default: `$DPU_ARCH` or `b4096`)
  - `--gs-ip <ip>` — Ground Station IP for optional UDP preview (default: `192.168.50.2`; WebSocket `:8765` binds to `0.0.0.0`)
  - `--fps <15|30>` — RealSense D455 color/depth profile FPS (default: `15`)
- **Controls:** `Ctrl+b` then `0`–`3` (switch windows), `Ctrl+b` then `d` (detach), `tmux attach -t kv260` (reattach), `tmux kill-session -t kv260` (stop all).

On your PC:
```bash
python3 ground_station/visualizer.py --host <KV260_IP>
```

---

### Manual Multi-Terminal Setup (Alternative)

### Terminal 1 (KV260 — Docker + Perception & Storage)
```bash
cd ~/yolo-dpu-aware
./ros2_ws/docker/bringup_ros2.sh b4096
```
Inside the container:
```bash
cd /workspace/ros2_ws
source /opt/ros/humble/setup.bash && source install/setup.bash
LD_PRELOAD=/usr/local/lib/libxrt_shim.so ros2 launch defect_perception_node inspection_pipeline.launch.py dpu_arch:=b4096 mock_geometry:=true
```

### Terminal 2 (KV260 — RealSense D455 @ 15 Hz)
```bash
docker exec -it $(docker ps -q --filter ancestor=kv260-ros2:humble | head -n1) bash
source /opt/ros/humble/setup.bash
ros2 launch realsense2_camera rs_launch.py \
  camera_namespace:=/ camera_name:=camera \
  rgb_camera.color_profile:=640x480x15 \
  depth_module.depth_profile:=640x480x15
```

### Terminal 3 (KV260 — Mock `/facade/geometry` until Sub-system 2 is connected)
```bash
docker exec -it $(docker ps -q --filter ancestor=kv260-ros2:humble | head -n1) bash
source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash
ros2 topic pub -r 10 /facade/geometry inspection_interfaces/msg/FacadeGeometry \
  "{is_valid: true, distance_m: 1.5, gsd_mm_per_px: 1.0, tilt_angle_rad: 0.0}"
```

### Terminal 4 (KV260 — Telemetry Bridge)
```bash
docker exec -it $(docker ps -q --filter ancestor=kv260-ros2:humble | head -n1) bash
source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash
ros2 run comm_telemetry_node telemetry_bridge_node --ros-args -p preview_fps:=15.0
# Default preview_fps is 30.0; use 15.0 on Wi-Fi to avoid USB3/Wi-Fi saturation.
```

### Terminal 5 (PC — Ground Station Visualizer)
```bash
pip install websockets opencv-python
python3 ground_station/visualizer.py --host <KV260_IP>
```
*(Snapshots are saved to `ground_station/received_defects/`. Use `--headless` if no X11/GUI display is available.)*

### Optional: Local PC Test (Dummy Data, No KV260)
```bash
# Terminal 1: ros2 run comm_telemetry_node telemetry_bridge_node
# Terminal 2: python3 ground_station/dummy_publisher.py
# Terminal 3: python3 ground_station/visualizer.py --host 127.0.0.1
```

### Optional: Terminal 4 (KV260 — Stream `test_concrete_pan.mp4` at 30 FPS)
```bash
docker exec -it $(docker ps -q --filter ancestor=kv260-ros2:humble | head -n1) bash -c "
source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash
python3 - << 'PY'
import array, time, cv2, rclpy
from sensor_msgs.msg import Image, CameraInfo
from inspection_interfaces.msg import FacadeGeometry
from rclpy.qos import qos_profile_sensor_data
rclpy.init()
n = rclpy.create_node('pan_streamer')
p_img = n.create_publisher(Image, '/camera/color/image_raw', qos_profile_sensor_data)
p_geom = n.create_publisher(FacadeGeometry, '/facade/geometry', 10)
p_info = n.create_publisher(CameraInfo, '/camera/color/camera_info', 10)
g = FacadeGeometry(); g.is_valid = True; g.distance_m = 1.5; g.gsd_mm_per_px = 1.0; g.tilt_angle_rad = 0.0
ci = CameraInfo(); ci.k = [600.0,0.0,320.0, 0.0,600.0,240.0, 0.0,0.0,1.0]
cap = cv2.VideoCapture('/workspace/test_image/test_concrete_pan.mp4')
msg = Image(); msg.height, msg.width = 480, 640; msg.encoding = 'bgr8'; msg.step = 640*3; msg.header.frame_id = 'camera_color_optical_frame'
while rclpy.ok():
    ok, bgr = cap.read()
    if not ok:
        cap.set(cv2.CAP_PROP_POS_FRAMES, 0)
        continue
    bgr = cv2.resize(bgr, (640, 480))
    arr = array.array('B'); arr.frombytes(bgr.tobytes())
    msg._data = arr; msg.header.stamp = n.get_clock().now().to_msg()
    p_geom.publish(g); p_info.publish(ci); p_img.publish(msg)
    time.sleep(0.033)
rclpy.shutdown()
PY
"
```

---

## 5. Troubleshooting

| Symptom | Cause | Fix |
| :--- | :--- | :--- |
| `libglog.so.0` or `libboost_filesystem.so.1.80.0` not found | Ephemeral container missing Vitis AI 3.5 deps | Install `glog 0.5.0` / `boost_filesystem 1.80.0`, run `ldconfig`, and `docker commit` to `kv260-ros2:humble`. |
| `undefined symbol: xclIPSetReadRange` | Vitis AI 3.5 `libvart-xrt-device-handle.so.3` vs XRT 2.13.0 | Preload `/usr/local/lib/libxrt_shim.so` via `LD_PRELOAD=/usr/local/lib/libxrt_shim.so`. |
| **1,079 random overlapping boxes** | Wrong `.xmodel` (80-class COCO) loaded or `xmodel_path` used instead of `model_path` | Use `model_path:=...` (or default `b4096`/`b3136` which now points to `yolov8n_seg_concrete_2cls_kv260_*.xmodel`). |
| **Low FPS (~5 FPS) on `b4096`** | Unoptimized `-O0` CMake build | Ensure `CMAKE_BUILD_TYPE=Release` (`-O3`, now default in `CMakeLists.txt`). |
| **Python test publisher stuck at 1.0 FPS** | `rclpy` `msg.data = bytes` copies byte-by-byte in Python | Use `array.array('B')` (`msg._data = arr`) in Python publishers. |
| **No preview video in WSL2** | `SensorDataQoS` mismatch or WSL2 NAT blocking UDP `:5600` | `telemetry_bridge_node` now uses `SensorDataQoS` and streams `json_len=0` preview frames over WebSocket. |
