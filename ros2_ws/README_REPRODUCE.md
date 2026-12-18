# Clean Reproduction Guide — OpenVINS + RealSense D455 on Kria KV260

Minimal, exact commands to reproduce the working OpenVINS + RealSense D455 setup on `kv260-ros2`.

---

## 1. Host Setup (Kria)
```bash
sudo fallocate -l 4G /swapfile && sudo chmod 600 /swapfile && sudo mkswap /swapfile && sudo swapon /swapfile
docker start kv260-ros2
docker exec -it kv260-ros2 bash
```

---

## 2. Build Dependencies (Inside `kv260-ros2`)

### `librealsense2` (v2.59.2, RSUSB)
```bash
mkdir -p /root/libraries && cd /root/libraries
git clone --depth 1 --branch v2.59.2 https://github.com/IntelRealSense/librealsense.git
mkdir -p librealsense/build && cd librealsense/build
cmake .. -DFORCE_RSUSB_BACKEND=ON -DCMAKE_BUILD_TYPE=Release -DBUILD_EXAMPLES=false -DBUILD_GRAPHICAL_EXAMPLES=false -DBUILD_TOOLS=false
make -j$(nproc) && make install && ldconfig
```

### `ceres-solver` (2.1.0)
```bash
cd /root/libraries
git clone --depth 1 --branch 2.1.0 https://ceres-solver.googlesource.com/ceres-solver
mkdir -p ceres-solver/build && cd ceres-solver/build
cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF
make -j$(nproc) && make install && ldconfig
```

### `realsense-ros` & `open_vins`
```bash
cd /workspace/ros2_ws/src
git clone --depth 1 --branch ros2-master https://github.com/IntelRealSense/realsense-ros.git
git clone https://github.com/rpng/open_vins.git

# Fix Boost 1.80 vs 1.74 header conflict
mv /usr/local/include/boost /usr/local/include/boost.bak 2>/dev/null || true

# Patch OpenVINS for KV260 single-threaded subscriber timing (prevents IMU/camera race)
sed -i 's/use_multi_threading_subs = true/use_multi_threading_subs = false/g' \
  /workspace/ros2_ws/src/open_vins/ov_msckf/src/run_subscribe_msckf.cpp

cd /workspace/ros2_ws
source /opt/ros/humble/setup.bash
colcon build --packages-select realsense2_camera_msgs realsense2_camera ov_core ov_init ov_msckf \
  --cmake-args -DCMAKE_BUILD_TYPE=Release -DENABLE_ARUCO_TAGS=OFF -DBoost_DIR=/usr/lib/aarch64-linux-gnu/cmake/Boost-1.74.0

apt-get update && apt-get install -y ros-humble-foxglove-bridge
```

---

## 3. Config (`rs_d455`)
Copy the calibrated `kalibr_imucam_chain.yaml` and tuned `estimator_config.yaml` (`max_clones: 9`, `max_slam: 25`, `max_slam_in_update: 10`, `max_msckf_in_update: 20`, `num_pts: 150`, `grid_x: 4`, `grid_y: 4`, `histogram_method: NONE`, `pyr_levels: 3`, `fast_threshold: 20`, `num_opencv_threads: 4`, `downsample_cameras: true`) into:
- `/workspace/ros2_ws/src/open_vins/config/rs_d455/`
- `/workspace/ros2_ws/install/ov_msckf/share/ov_msckf/config/rs_d455/`

### Track 1 Benchmark (`calib_clean2` @ 1.5x / 22.5 Hz)
| Step (Cumulative) | Frames (of 907) | `p50` | `p95` | Final `p_IinG` (m) |
| :--- | :--- | :--- | :--- | :--- |
| `performance` governor | 699 | 45.3 ms | 61.8 ms | `[-0.031, 0.121, -0.067]` |
| + `fast_threshold: 20` | 707 | 45.1 ms | 62.3 ms | `[-0.023, 0.101, -0.076]` |
| + `num_opencv_threads: 4` | 753 | 42.4 ms | 60.2 ms | `[0.030, 0.168, -0.103]` |
| + `downsample_cameras: true` | **895** | **27.1 ms** | **46.3 ms** | `[-0.005, 0.133, -0.099]` |

---

## 4. Run

### Option A: OpenVINS + Foxglove (`tmux`)
```bash
sudo swapon /swapfile 2>/dev/null || true
docker start kv260-ros2
docker exec -it kv260-ros2 /workspace/ros2_ws/scripts/run_openvins_tmux.sh --fps 5
```

### Option B: YOLO / DPU Defect Inspection (`tmux`)
```bash
sudo swapon /swapfile 2>/dev/null || true
docker start kv260-ros2
docker exec -it kv260-ros2 /workspace/ros2_ws/scripts/run_inspection_tmux.sh
```

### Option C: Raw Commands (No `tmux`)
```bash
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && ros2 launch realsense2_camera rs_launch.py enable_gyro:=true enable_accel:=true unite_imu_method:=2 enable_infra1:=true enable_infra2:=true enable_color:=true enable_depth:=false depth_module.emitter_enabled:=0 depth_module.infra_profile:=640x480x15 rgb_camera.color_profile:=640x480x15'
sleep 6
docker exec kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && ros2 param set /camera/camera depth_module.emitter_enabled 0'
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && ros2 run tf2_ros static_transform_publisher 0.030 -0.007 -0.016 0 0 0 imu camera_link'
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && ros2 launch ov_msckf subscribe.launch.py config:=rs_d455'
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && LD_PRELOAD=/usr/local/lib/libxrt_shim.so:/usr/local/lib/libglog.so.0.5.0 ros2 launch defect_perception_node inspection_pipeline.launch.py'
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && ros2 run foxglove_bridge foxglove_bridge --ros-args -p port:=8765 -p "topic_whitelist:=[\"/ov_msckf/.*\",\"/tf\",\"/tf_static\",\"/facade/.*\"]"'
```

---

## 5. Visualize (PC)
1. Forward port `8765`:
   ```powershell
   ssh -N -L 8765:localhost:8765 ubuntu@<KRIA_IP>
   ```
2. Open Foxglove Web (`https://app.foxglove.dev`) → `ws://localhost:8765`.
3. Add a **3D** panel (`Display frame: global`, enable `/ov_msckf/pathimu`, `/ov_msckf/odomimu`, and `/tf` under Transforms).
4. Hold the camera still for 2–3s, give one short brisk jerk to trigger `[init]: successful initialization`, then move smoothly.
