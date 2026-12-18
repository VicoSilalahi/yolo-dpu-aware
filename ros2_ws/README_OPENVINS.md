# OpenVINS + RealSense D455 Setup on AMD Kria KV260

Step-by-step guide covering installation, building, and running OpenVINS (`ov_msckf`) alongside the existing YOLO/defect inspection workspace (`ros2_ws`) on the Kria KV260 (`kv260-ros2:humble`).

---

## 1. Prerequisites (Host & Container)

1. **Enable a 4 GB swapfile on the Kria host** (prevents OOM during C++ builds):
   ```bash
   sudo fallocate -l 4G /swapfile
   sudo chmod 600 /swapfile
   sudo mkswap /swapfile
   sudo swapon /swapfile
   ```

2. **Start / enter the `kv260-ros2` container**:
   ```bash
   docker start kv260-ros2
   docker exec -it kv260-ros2 bash
   ```

---

## 2. Install & Build Dependencies (Inside `kv260-ros2`)

### 2.1 `librealsense2` (v2.59.2, RSUSB backend)
```bash
mkdir -p /root/libraries && cd /root/libraries
git clone --depth 1 --branch v2.59.2 https://github.com/IntelRealSense/librealsense.git
cd librealsense && mkdir -p build && cd build
cmake .. \
  -DFORCE_RSUSB_BACKEND=ON \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_EXAMPLES=false \
  -DBUILD_GRAPHICAL_EXAMPLES=false \
  -DBUILD_TOOLS=false
make -j$(nproc)
make install
ldconfig
```

### 2.2 `ceres-solver` (2.1.0)
```bash
cd /root/libraries
git clone --depth 1 --branch 2.1.0 https://ceres-solver.googlesource.com/ceres-solver
cd ceres-solver && mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF
make -j$(nproc)
make install
ldconfig
```

### 2.3 `realsense-ros` (`realsense2_camera` v4.59.2)
```bash
cd /workspace/ros2_ws/src
git clone --depth 1 --branch ros2-master https://github.com/IntelRealSense/realsense-ros.git
cd /workspace/ros2_ws
source /opt/ros/humble/setup.bash
colcon build --packages-select realsense2_camera_msgs realsense2_camera --cmake-args -DCMAKE_BUILD_TYPE=Release
```

### 2.4 `open_vins` (`ov_core`, `ov_init`, `ov_msckf`)
> **Boost 1.80 vs 1.74 fix:** The base image has `/usr/local/include/boost` (1.80) while system libraries are Boost 1.74. Move the 1.80 headers aside before building so `ov_msckf` links cleanly:
```bash
mv /usr/local/include/boost /usr/local/include/boost.bak 2>/dev/null || true

cd /workspace/ros2_ws/src
git clone https://github.com/rpng/open_vins.git

cd /workspace/ros2_ws
source /opt/ros/humble/setup.bash
colcon build --packages-select ov_core ov_init ov_msckf \
  --cmake-args -DCMAKE_BUILD_TYPE=Release -DENABLE_ARUCO_TAGS=OFF -DBoost_DIR=/usr/lib/aarch64-linux-gnu/cmake/Boost-1.74.0
```
*(Note: `ov_eval` is skipped since it is only for offline post-processing.)*

### 2.5 `foxglove_bridge`
```bash
apt-get update && apt-get install -y ros-humble-foxglove-bridge
```

---

## 3. Camera & OpenVINS Configuration (`640x480 @ 15 Hz`)

Using `640x480x15` instead of `1280x720x30` keeps CPU and Wi-Fi/USB bandwidth low.
Ensure `/workspace/ros2_ws/src/open_vins/config/rs_d455/kalibr_imucam_chain.yaml` is set to `640x480` intrinsics, then rebuild `ov_msckf` if edited:
```bash
cd /workspace/ros2_ws
colcon build --packages-select ov_msckf --cmake-args -DCMAKE_BUILD_TYPE=Release -DENABLE_ARUCO_TAGS=OFF -DBoost_DIR=/usr/lib/aarch64-linux-gnu/cmake/Boost-1.74.0
```

---

## 4. Scripts Reference (`ros2_ws/scripts/`)

### 4.1 YOLO / DPU Defect Inspection (`run_inspection_tmux.sh`)
Launches `defect_perception_node` (with `libxrt_shim.so`), `realsense2_camera`, mock `/facade/geometry`, and `telemetry_bridge_node` in `tmux` session `kv260`:
```bash
sudo swapon /swapfile 2>/dev/null || true
docker start kv260-ros2
docker exec -it kv260-ros2 /workspace/ros2_ws/scripts/run_inspection_tmux.sh [--dpu b4096|b3136] [--gs-ip <laptop_ip>] [--fps 15]
```
- **Reattach**: `docker exec -it kv260-ros2 tmux attach -t kv260`
- **Stop all**: `docker exec kv260-ros2 tmux kill-session -t kv260`

### 4.2 OpenVINS + Foxglove (`run_openvins_tmux.sh`)
Launches `realsense2_camera` (`emitter_enabled:=0`), `ov_msckf`, `defect_perception_node`, and `foxglove_bridge` (port `8765`, whitelisted topics) in `tmux` session `openvins`:
```bash
sudo swapon /swapfile 2>/dev/null || true
docker start kv260-ros2
docker exec -it kv260-ros2 /workspace/ros2_ws/scripts/run_openvins_tmux.sh [--fps 15] [--port 8765]
```
- **Detach**: `Ctrl+b`, then `d`
- **Reattach**: `docker exec -it kv260-ros2 tmux attach -t openvins`
- **Stop all**: `docker exec kv260-ros2 tmux kill-session -t openvins`

### 4.3 Record Kalibr Calibration Bag (`record_calib_bag.sh`)
Starts `realsense2_camera` (`424x240x15`, `emitter_enabled:=0`) and records `/camera/camera/infra1/image_rect_raw`, `/camera/camera/infra2/image_rect_raw`, and `/camera/camera/imu` for 45 seconds:
```bash
./yolo-dpu-aware/ros2_ws/scripts/record_calib_bag.sh [bag_name]
```

### 4.4 Raw Commands (Without `tmux`)
```bash
# 1. Start container & swap
sudo swapon /swapfile 2>/dev/null || true
docker start kv260-ros2

# 2. RealSense D455 (640x480x15, IR emitter off)
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && ros2 launch realsense2_camera rs_launch.py enable_gyro:=true enable_accel:=true unite_imu_method:=2 enable_infra1:=true enable_infra2:=true enable_color:=true enable_depth:=false depth_module.emitter_enabled:=0 depth_module.infra_profile:=640x480x15 rgb_camera.color_profile:=640x480x15 > /tmp/rs_640.log 2>&1'

# 3. OpenVINS
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && ros2 launch ov_msckf subscribe.launch.py config:=rs_d455 > /tmp/ov_640.log 2>&1'

# 4. YOLO / Defect Perception (requires host XRT libs)
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && LD_PRELOAD=/usr/local/lib/libxrt_shim.so ros2 launch defect_perception_node inspection_pipeline.launch.py > /tmp/defect.log 2>&1'

# 5. Foxglove Bridge (whitelisted topics)
docker exec -d kv260-ros2 bash -c 'source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && ros2 run foxglove_bridge foxglove_bridge --ros-args -p port:=8765 -p "topic_whitelist:=[\"/ov_msckf/.*\",\"/tf\",\"/tf_static\",\"/facade/.*\"]" > /tmp/foxglove.log 2>&1'
```

### 4.5 Run Kalibr on PC (Convert Bag & Calibrate)
1. **Copy bag from Kria & convert to ROS 1 `.bag` (in WSL2):**
   ```bash
   scp -r ubuntu@<KRIA_IP>:/home/ubuntu/yolo-dpu-aware/calib_bag2 ros2_ws/calibration/
   cd ros2_ws/calibration
   pip install rosbags
   rosbags-convert --src calib_bag2 --dst calib.bag
   ```
2. **Run Kalibr (in Windows PowerShell with Docker Desktop):**
   ```powershell
   mkdir C:\kalibr_data -Force
   copy * C:\kalibr_data\
   docker run --rm -v "C:\kalibr_data:/data" stereolabs/kalibr:latest bash -c "kalibr_calibrate_cameras --bag /data/calib.bag --target /data/checkerboard.yaml --models pinhole-radtan pinhole-radtan --topics /camera/camera/infra1/image_rect_raw /camera/camera/infra2/image_rect_raw --dont-show-report && kalibr_calibrate_imu_camera --bag /data/calib.bag --cam /data/calib-camchain.yaml --imu /data/imu.yaml --target /data/checkerboard.yaml --dont-show-report"
   ```

---

### 4.6 Live Diagnostics & Viewer Scripts (`ov_*.py`)

All run inside `kv260-ros2` after `source /opt/ros/humble/setup.bash` (and workspace install for ROS topic tools). Copies live in `ros2_ws/scripts/` and `/workspace/ros2_ws/scripts/`.

- **`ov_camera_view.py`** — dependency-free browser MJPEG viewer (rclpy + OpenCV + Python `http.server`, container uses host networking so port 8080 is reachable at `10.8.102.216:8080`):
  - `/` HTML page: raw stereo (`infra1` left, `infra2` right) + OpenVINS `/ov_msckf/trackhist` feature overlay below it.
  - `/stream` raw stereo MJPEG, `/tracks` trackhist MJPEG, `/snapshot.jpg`, `/tracks.jpg`.
  - Network-compressed: raw downscaled to 800×300 @ JPEG q45 (~13 KB/frame), tracks 960×360 @ q55 (~31 KB/frame), 10 fps → ~0.4 MB/s total (vs ~1.7 MB/s raw).
  - `trackhist` is published by OpenVINS only while subscribed (`it_pub_tracks`), shows tracked features/history and SLAM highlights; `init` overlay text until initialized.
  - Start: `python3 /workspace/ros2_ws/scripts/ov_camera_view.py --port 8080 > /tmp/ov_camera_view.log 2>&1 &`; stop: `pkill -f ov_camera_view`.
  - If a browser cannot reach the Kria IP, tunnel: `ssh -L 8080:127.0.0.1:8080 ubuntu@10.8.102.216`, open `http://localhost:8080`.
- **`ov_drift_watch.py`** — subscribes `/ov_msckf/odomimu`; 1 Hz terminal summary (`t`, `p`, `disp0`, `path`, rpy, speed, sigma_p), logs CSV at capped rate (`--hz`, default 10) with 1×/s flush (was 160 Hz full flush ~56% CPU — do not restore that), warns `DIVERGING` when `|p−p0| > 10 m` or speed > 3 m/s. It waits for `/ov_msckf/odomimu` (published ~1 s after successful init).
- **`plot_ov_drift.py`** — converts drift CSV to dependency-free SVG (XY trajectory top-down, position vs time, disp0/path vs time, position sigma). Note its XY panel plots `x` vs `y` directly as coordinates.

## 5. Visualizing in Foxglove

`foxglove_bridge` runs on port `8765` with `topic_whitelist` restricted to `["/ov_msckf/.*", "/tf", "/tf_static", "/facade/.*"]` so raw camera streams don't saturate Wi-Fi.

1. **Connect:**
   - **Foxglove Web (`https://app.foxglove.dev`)** (requires SSH tunnel because browsers block `ws://` from HTTPS to non-localhost IPs):
     ```powershell
     ssh -N -L 8765:localhost:8765 ubuntu@<KRIA_IP>
     ```
     Then open `ws://localhost:8765`.
   - **Foxglove Studio Desktop** (works offline on LAN):
     Open `ws://<KRIA_IP>:8765`.

2. **Add panels:**
   - **3D** panel: enable `/ov_msckf/pathimu`, `/ov_msckf/odomimu`, and `/tf`
   - **Image** panel: subscribe to `/ov_msckf/trackhist`

3. **Static initialization:**
   Hold the RealSense D455 completely still for **~2 seconds**, then move it smoothly.

---

## 6. Troubleshooting

- **`libxrt_core.so.2: file too short` / `xclClose` in `defect_perception_node`:** The container needs the host's real XRT libraries bind-mounted; `realsense2_camera`, `ov_msckf`, and `foxglove_bridge` are unaffected.
- **Foxglove shows `Waiting for image messages...`:** Do not subscribe to raw `/camera/camera/...` image topics over Wi-Fi; use `/ov_msckf/trackhist` instead.
- **Kria reboots unexpectedly:** Check the power supply—running the D455 + all ROS 2 nodes can brown out an underpowered USB/barrel supply.

---

## 7. Runtime stability root cause & performance tuning plan (KV260)

> Status as of 17 Dec 2026: **root cause identified, source patch built and verified, front-end tuned (tuned1 restored as final).** 1x bag replay is stable and within the 15 Hz frame budget; live operation is stable when initialized while stationary and no CPU-heavy subscribers run. Live blowups were traced to (1) CPU/queue overflow dropping frames and killing visual updates and (2) initializing while the camera was moving — not calibration. See §7.7 for failure analysis, §7.8 for the live runbook, §4.6 for viewer/diagnostic scripts.

### 7.1 Symptom

After successful initialization, live OpenVINS `/ov_msckf/odomimu` diverges: orientation tumbles and position grows to thousands of metres ("rocket ship", e.g. `p_IinG = 3561,-1205,-3861 | dist = 5536.59 m`), with gyro/accel bias estimates drifting away.

### 7.2 Proof that calibration/config is valid, and that timing/CPU is the trigger

Same bag (`/workspace/calib_clean2`), same installed calibrated config (`rs_d455/kalibr_imucam_chain.yaml`), only playback rate changed:

| Run | Init result | Camera lag (`[TIME] ... ms behind`)* | Trajectory |
|---|---|---|---|
| Bag replay `--rate 0.5` | identical: `q_GtoI = -0.4846,0.5444,-0.4512,0.5150`, `bg = -0.0041,0.0129,-0.0056`, `ba = -0.0053,-0.0422,-0.0027` | stable ~`1.0–1.5` (≈10–15 ms) | stable, `p ≈ 0–0.1 m`, 767 frames, no divergence |
| Bag replay `--rate 1.0` | identical init (`bg = -0.0042,0.0126,-0.0057`) | climbs from `1.39` to `~67` (≈0.67 s) within ~1 s and stays there | diverges: `p = -4.4,-4.0,-1.4` at frame 175 → `-33.6,-12.0,-6.2` at 275 → `-1073,113,-155` at 700 |
| Live | successful init (`orientation = 0.3704,-0.3706,-0.6022,0.6024`, gyro bias `≈ -0.0002,0.0076,-0.0026`, accel bias `≈ 0.0001,0.1846,0.0933`) | same runaway lag behaviour | `p_IinG = 3561,-1205,-3861 | dist = 5536.59 m` |

\* The log prints `100.0 * (timestamp_imu_inC - camera_queue.front().timestamp)` with a `ms behind` label, but the number is **centiseconds**: `67.62` = **0.676 s** behind, `1.39` = **13.9 ms** behind.

Front-end budget observed on KV260 (`[TIME]` log lines, per stereo pair at 15 Hz = **66.7 ms budget**):

- `tracking`: ~15–50 ms (dominant, often 50–70% of budget)
- `propagation`: ~1.5 ms
- `MSCKF update` (e.g. 6–21 feats): ~1–18 ms
- `SLAM update` (up to 50 feats): ~5–7 ms
- `re-tri & marg`: ~17–20 ms
- **Total `feed_measurement_camera`**: **~30–70 ms per frame**, frequently at/near the 66.7 ms camera period → backlog grows and stays ~0.6 s behind.

### 7.3 Code-level root cause: async camera thread races with IMU feed

In `/workspace/ros2_ws/src/open_vins/ov_msckf/src/`:

1. `run_subscribe_msckf.cpp` line ~85 **hardcodes** `params.use_multi_threading_subs = true;` after parsing the config, overriding the `VioManagerOptions` default of `false`.
2. With that flag true, `ROS2Visualizer::callback_inertial()` spawns and **detaches** a thread that calls `_app->feed_measurement_camera(...)` + `visualize()` while IMU callbacks continue calling `_app->feed_measurement_imu(...)` and `visualize_odometry(...)` on the executor thread.
3. There is **no mutex around `_app` / the propagator IMU deque / state**. `thread_update_running` only prevents two camera threads; it does not prevent IMU-vs-camera overlap.
4. On a desktop CPU the camera processing takes a few ms so overlap is tiny. On the KV260, camera processing occupies ~50–100% of the 66.7 ms period, so the detached camera thread runs concurrently with IMU feeding for long stretches. Concurrent push/erase on the propagator's IMU deque + state propagation/update corrupts the estimate → rocket-ship divergence. At `--rate 0.5` the camera thread is mostly idle, so it appears stable.
5. Secondary hazard after making processing synchronous: `ROS2Visualizer`'s IMU subscription uses `rclcpp::SensorDataQoS()` with default `keep_last(5)`. Blocking the executor ~50 ms while processing a stereo pair lets ~10 IMU samples (200 Hz) arrive; depth 5 would drop IMU samples and create gaps.

### 7.4 Patch already applied on Kria (needs rebuild + verification)

Backups: `run_subscribe_msckf.cpp.bak_thread_race`, `ROS2Visualizer.cpp.bak_thread_race`.

- `ov_msckf/src/run_subscribe_msckf.cpp`: set `params.use_multi_threading_subs = false;` so camera processing is `thread.join()`ed inside the IMU callback (causal IMU→camera ordering, no race). Camera init thread in `VioManagerHelper.cpp` also joins when false.
- `ov_msckf/src/ros/ROS2Visualizer.cpp`: IMU subscription QoS changed to `rclcpp::SensorDataQoS().keep_last(1000)` so the ~50 ms synchronous processing window cannot drop 200 Hz IMU samples.

Rebuild inside `kv260-ros2` (use the same flags as initial build):

```bash
docker exec kv260-ros2 bash -lc '
source /opt/ros/humble/setup.bash
cd /workspace/ros2_ws
colcon build --packages-select ov_msckf --cmake-args \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_ARUCO_TAGS=OFF \
  -DBoost_DIR=/usr/lib/aarch64-linux-gnu/cmake/Boost-1.74.0
'
```

Do NOT use bare `colcon build --packages-select ov_msckf --cmake-args -DCMAKE_BUILD_TYPE=Release` here: without `-DENABLE_ARUCO_TAGS=OFF -DBoost_DIR=...` it may pick up the stale Boost 1.80 headers (see §2.4).

### 7.5 Tuning plan (after the race fix)

Even with the race fixed, the front-end is too close to its 66.7 ms budget; long-term margin is needed so lag stays low and no IMU/feature drops occur. Work in phases, change one thing at a time, and keep a log.

#### Phase 0 — Baseline after rebuild (must pass before tuning)

1. Run `ros2 bag play /workspace/calib_clean2 --rate 1.0` against the rebuilt `ov_msckf` for 60–90 s.
2. Pass criteria:
   - No divergence: `p_IinG` bounded (order ~1 m path, not tens/hundreds of m), biases stay realistic.
   - `[TIME] ... ms behind` stable and small (`< ~30` = `<300 ms`, ideally `<15` = `<150 ms`) and not monotonically growing.
   - No `unable to propagate`, no `out of order`, no `chi2` flood, no IMU gap warnings.
3. Then launch live RealSense + OpenVINS and confirm the same after user motion.

#### Phase 1 — Instrument and measure the real budget

- Parse `[TIME]` lines per frame: `tracking`, `propagation`, `MSCKF update`, `SLAM update`, `re-tri & marg`, `total`, and the `behind` value. Target: **total p95 < 40 ms** (≈60% of 66.7 ms) and **steady lag < 20 ms**.
- Confirm IMU continuity during runs: `/camera/camera/imu` ~200 Hz; check for header gaps > 20 ms and for DDS drops (queue depth now 1000).
- Measure CPU: `docker exec kv260-ros2 top -H -p <pid>` / `taskset -pc <pid>`; check governor and thermal throttling on host (`cpufreq-info` or `/sys/devices/system/cpu/cpu*/cpufreq/scaling_governor`, `cat /sys/class/thermal/thermal_zone*/temp`).
- Check whether other workloads (YOLO/DPU, Foxglove bridge, RViz, bag record) run concurrently. During VIO tuning run only `realsense2_camera` + `ov_msckf`.

#### Phase 2 — Front-end cost cuts in `config/rs_d455/estimator_config.yaml`

Ordered by expected benefit / risk (edit source + installed copy, then relay or reinstall):

1. **`num_pts: 300` → `180` (then `120`)** — KLT tracking is the largest cost; keep ≥100–120 for MSCKF/SLAM observability.
2. **`grid_x/grid_y: 5×5` → `4×4` or `3×3`** — fewer extraction cells; small win, low risk.
3. **`max_slam: 50` → `30` (or `20`), `max_slam_in_update: 25` → `10`, `max_msckf_in_update: 40` → `20`, `max_clones: 11` → `8`** — reduces update matrix sizes and marginalization cost (currently `re-tri & marg` ≈ 17–20 ms and SLAM ~5–7 ms).
4. **`num_opencv_threads: 4` → `2`** — test if OpenCV thread sync/contention on the 4×A53 hurt more than it helps; keep 4 if timing improves.
5. **`histogram_method: "HISTOGRAM"`** — cheap already; do not switch to CLAHE (more expensive). If timing is tight try `"NONE"`.
6. **`track_frequency: 31.0`** — note this is used by `callback_stereo` as a drop filter (`1/track_frequency` = 32 ms); lowering to 15.0 risks dropping 15 Hz frames due to jitter. Leave at 31.0 unless changing camera rate. It does not throttle KLT extraction per frame.
7. **`downsample_cameras: true`** — last-resort ~4× tracking/update reduction, but halves working resolution; if used, intrinsics must be scaled consistently (recalibration or explicit scaled config) — do not combine with current Kalibr intrinsics blindly.
8. **`use_multi_threading_pubs: false`** — optional; reduces pthread overhead/contention if publish cost shows up, keep `true` if latency unaffected.
9. Keep `try_zupt: false`, `calib_*: false`, `use_stereo: true`, `gravity_mag: 9.81`.

#### Phase 3 — Shared-CPU operation (no dedicated-core assumption)

The KV260 also runs other workloads (RealSense, perception/YOLO/DPU, Foxglove, telemetry) in normal operation, so **do not rely on pinning OpenVINS to idle cores**. Tuning must leave real headroom on a shared CPU:

- Measure timing under a realistic concurrent load (at least `realsense2_camera` + `ov_msckf`; ideally with `defect_perception_node` or a representative CPU load) — not on an otherwise idle board.
- Target total `feed_measurement_camera` p95 **< 35–40 ms** at 15 Hz with concurrent workloads running, so scheduling jitter cannot push a frame past the 66.7 ms deadline.
- Set CPU governor to `performance` if not already; keep the 4 GB swapfile enabled (prevents OOM, does not fix CPU).
- Avoid heavy concurrent CPU consumers during VIO bring-up (Foxglove bridges, bag recording, desktop-ish extras); YOLO/DPU runs partly on the DPU, but its ARM-side pre/post-processing still competes for CPU.
- If live still lags while replay is clean, compare live message jitter/drops (RealSense timestamps vs header stamps, `[TIME]` behind, IMU dt) — live path has USB/DDS timing not present in bag replay.
- **Fallback if 15 Hz + 640×480 cannot hold headroom on shared CPU: lower the camera FPS** (e.g. `depth_module.infra_profile:=640x480x10` or `6`, keeping 640×480 calibration valid) rather than lowering resolution; this directly raises the per-frame budget to 100 ms (10 Hz) or 167 ms (6 Hz) with zero calibration change. Verify 1x bag replay and live 6-DOF pose after changing FPS. Lowering resolution requires scaled intrinsics/recalibration and is the last resort.

#### Rollback / files

- Source backups: `/workspace/ros2_ws/src/open_vins/ov_msckf/src/run_subscribe_msckf.cpp.bak_thread_race`, `/workspace/ros2_ws/src/open_vins/ov_msckf/src/ros/ROS2Visualizer.cpp.bak_thread_race`.
- Config backups: `estimator_config.yaml.bak_*` (create before tuning), `kalibr_imucam_chain.yaml.bak_stale1280x720`.
- Record every tuning experiment (parameter set, timing p50/p95, lag, p drift, pass/fail) in this section or a new `ros2_ws/calibration/OPENVINS_TUNING_LOG.md`.

### 7.6 Verification results (17 Dec 2026)

Build note: full `ov_msckf` rebuild on KV260 took ~21 minutes with `MAKEFLAGS=-j2` (heavy `ROS2Visualizer.cpp` compile + swap); after every reboot re-enable swap (`sudo swapon /swapfile`) and start the container (`docker start kv260-ros2`). The build completed successfully and the installed binary is newer than the patched sources.

Patch-only result (sync mode, default config), full 1x replay `calib_clean2`:
- No divergence: 451/907 frames processed (lag grew to ~0.66 s, message_filters depth-10 queue capped it -> ~50% frame drop), `p` span `0.43×0.36×0.15 m`, final `|p| = 0.14 m`, path 3.42 m; zero propagation/order warnings.
- Timing still over budget: total p50 ≈ 98 ms, p95 ≈ 151 ms; `[TIME] behind` p50 ≈ 0.51 s, p95 ≈ 0.66 s.

Tuned config values applied on Kria (source + install, backups `*.bak_default_perf`, saved as `ros2_ws/calibration/results/estimator_config_tuned_kv260.yaml`):

| Parameter | Default | Tuned |
|---|---:|---:|
| `max_clones` | 11 | 9 |
| `max_slam` | 50 | 25 |
| `max_slam_in_update` | 25 | 10 |
| `max_msckf_in_update` | 40 | 20 |
| `num_pts` | 300 | 150 |
| `grid_x` / `grid_y` | 5 / 5 | 4 / 4 |
| `num_opencv_threads` | 4 | 2 |

Final result — tuned config on **full 1x bag replay** of `calib_clean2` (60.49 s bag, 907 stereo pairs at 15 Hz):
- **All 907/907 frames processed** (no frame drops), init successful and identical (`orientation = -0.4845, 0.5444, -0.4512, 0.5150`, gyro bias `-0.0041, 0.0130, -0.0055`).
- **Stable 6-DOF pose**: `p` span `0.437×0.371×0.146 m`, path 3.53 m, final `|p| = 0.122 m`; gyro bias stays within `[-0.007..0.001, -0.016..0.007, -0.005..0.001] rad/s`; overlap `ba ≈ (-0.07,-0.03,-0.13) m/s²` settled.
- **Timing within 15 Hz budget (66.7 ms)**: total `[TIME]` p50 **46.5 ms**, p95 **60.9 ms**, mean 43.9 ms (max 159.9 ms transient during init); `behind` p50 **12 ms**, p95 **60 ms** (max 0.25 s only at startup, settles ~1–3 cs).
- **Zero warnings/errors** after init (`unable to propagate`, `out of order`, `chi2` all 0).
- Stage breakdown (DEBUG baseline pre-tuning): tracking p50 27 ms, SLAM update p50 29 ms, re-tri&marg p50 20 ms; after tuning tracking/SLAM/marg all scaled down and total fits budget.

### 7.7 Live runaway analysis and final tuned config (17 Dec 2026)

A live handheld run (15 Hz, ~12 min) initialized and tracked well, then **diverged to `p = 836, 3992, 611 m` (~4 km) within ~3 minutes** after a motion burst. Log analysis of `/tmp/ov_live.log` + `/workspace/ov_drift.csv`:
- Before the burst: stable (`p ≈ 0.03,0,-0.01 m`, stationary drift ~1 mm over 30 s), but `behind` already spiked to **0.68 s = 10 frames at 15 Hz**, exactly the stereo message_filters queue cap, i.e. the node periodically fell behind and dropped bursts of frames.
- During the burst (state ~5900–6300): per-frame `total` p95 reached **80 ms > 66.7 ms** while a second process (`ov_drift_watch.py`, Python, full-rate 160 Hz CSV flush) consumed ~56% CPU; the 10-frame queue filled, frames were dropped, KLT tracks broke, and orientation/position jumped.
- After that (state 6300+): per-frame `total` dropped to **~22 ms** (tracking+propagation only, no MSCKF/SLAM/marg updates) and `bg`/`ba` froze; the filter dead-reckoned on IMU with a ~0.1–0.25 m/s² accel-bias error and a bad attitude, so `p` grew quadratically to km. This is classic VIO loss-of-visual-updates runaway, not calibration error.

Mitigations applied:
1. **`ov_drift_watch.py` made low-CPU**: logs CSV at 10 Hz (was 160 Hz), flushes 1×/s, and raises `DIVERGING` warnings when `|p-p0| > 10 m` or speed > 3 m/s.
2. **Extra front-end headroom experiment (tuned2, later REVERTED)**:

| Parameter | Default | Tuned1 (current/final) | Tuned2 (tested, reverted) |
|---|---:|---:|---:|
| `max_clones` | 11 | 9 | 8 |
| `max_slam` | 50 | 25 | 20 |
| `max_slam_in_update` | 25 | 10 | 8 |
| `max_msckf_in_update` | 40 | 20 | 15 |
| `num_pts` | 300 | 150 | 120 |
| `grid_x` / `grid_y` | 5 / 5 | 4 / 4 | 4 / 4 |
| `num_opencv_threads` | 4 | 2 | 2 |

Tuned2 replay result: all 907/907 frames; stable pose (`p` span `0.446×0.362×0.146 m`, path 3.55 m, final `|p| = 0.116 m`); total p50 40.8 ms, p95 54.7 ms; behind p50 11 ms, p95 20 ms; zero warnings.

**Tuned2 was reverted to tuned1 on 17 Dec 2026** after the next live run diverged within seconds of init. Log analysis (`/tmp/ov_live.log`): processing was fine (`total` p50 33 ms, p95 41 ms, behind ≤ 5 cs — no CPU/lag problem), but the camera was **moving during the 2 s static-init window** (init disparity changed wildly 0.13→16 px), so init completed with a wrong attitude / zero-velocity assumption (`velocity = 0` while physically rotating); `bg`/`ba` stayed frozen and `p` ran to 121 m in ~20 s. To stay conservative on visual constraint count, the config was restored from `*.bak_tuned1` (tuned1 = 150 pts / 25 SLAM / 10 / 20 / 9 clones) and `results/estimator_config_tuned_kv260.yaml` updated to tuned1.

**Failure modes summary:**
1. **CPU/queue overflow**: `behind` grows to 0.68 s (10-frame stereo queue cap) → dropped frame bursts → KLT tracks break → no visual updates (`total` drops to ~22 ms, biases freeze) → IMU dead-reckoning runaway.
2. **Bad initialization**: moving/rotating during the 2 s static init window (disparity unstable in log, then immediate runaway with `total` normal) → restart and keep still during init.
3. **Loss of texture/features**: blank wall with IR emitter off, covered lens, or very fast motion → updates stop → runaway.

FPS note: D455 at 640×480 supports **5, 15, 30, 60, 90 fps only** (no 10 Hz profile). Live stack is currently running **5 Hz** (`depth_module.infra_profile:=640x480x5`) → 200 ms/frame budget, no calibration change needed; verified camera 5.001 Hz, IMU 200.1 Hz. 15 Hz remains an option with tuned1 if CPU-heavy subscribers are avoided. Camera defaults used live match calibration: gyro 200 Hz, accel 100 Hz, `unite_imu_method=2`, sync on, emitter off. OpenVINS workspace was trimmed (~1.15 GB freed): removed `ov_data`, `ov_eval`, non-`rs_d455` configs, test binaries, debug symbols, old logs; kept `build/`, `.git`, calibrated `rs_d455` config, and scripts.

### 7.8 Live operation runbook (Kria, after container stop/restart)

Host (PowerShell or WSL, OpenSSH `ssh`/`scp`):
```bash
ssh ubuntu@10.8.102.216
sudo swapon /swapfile 2>/dev/null || true
docker start kv260-ros2
docker exec -it kv260-ros2 bash
```
Inside container:
```bash
source /opt/ros/humble/setup.bash
source /workspace/ros2_ws/install/setup.bash

# IR emitter off BEFORE starting the camera (helper aborts if device is already claimed)
[ -x /tmp/set_emitter ] && /tmp/set_emitter 0

# Camera (IR stereo: 640x480x5 currently; sync on, color/depth off)
ros2 launch realsense2_camera rs_launch.py \
  initial_reset:=false enable_sync:=true \
  enable_gyro:=true enable_accel:=true unite_imu_method:=2 \
  enable_infra1:=true enable_infra2:=true \
  enable_color:=false enable_depth:=false \
  depth_module.infra_profile:=640x480x5 \
  > /tmp/rs_live.log 2>&1 &
sleep 7

# OpenVINS (foreground log, or redirect to /tmp/ov_live.log)
ros2 launch ov_msckf subscribe.launch.py config:=rs_d455 verbosity:=INFO 2>&1 | tee /tmp/ov_live.log
```
Initialization: point at checkerboard (whole board in both IR views) → **hold completely still 2–3 s** → one short brisk jerk → wait for `[init]: successful initialization` → only then move smoothly. Moving during the hold/jerk window produces a bad init and runaway.

Reload/relaunch OpenVINS only: Ctrl+C the launch, then run the `ros2 launch ov_msckf ...` line again (camera stays up) and re-initialize.

#### Viewing results (from the laptop)

Watch the live OpenVINS log:
```bash
ssh ubuntu@10.8.102.216 "docker exec kv260-ros2 tail -f /tmp/ov_live.log"
```
Filtered (init/state/bias/timing only):
```bash
ssh ubuntu@10.8.102.216 "docker exec kv260-ros2 bash -c \"tail -f /tmp/ov_live.log | grep --line-buffered -E 'init|q_GtoI|bg =|TIME'\""
```

Drift watcher (second terminal; waits for `/ov_msckf/odomimu` published ~1 s after init):
```bash
ssh ubuntu@10.8.102.216
docker exec -it kv260-ros2 bash
source /opt/ros/humble/setup.bash
python3 /workspace/ros2_ws/scripts/ov_drift_watch.py --csv /workspace/ov_drift.csv
```
It prints one line/s (`p`, `disp0`, `path`, rpy, speed, sigma_p), logs CSV at 10 Hz (low CPU), and warns `DIVERGING` if `|p−p0| > 10 m` or speed > 3 m/s. `disp0` = distance from first pose; `path`/`dist` is accumulated path length and creeps ~3 mm/s while still, so judge drift by `disp0`/`p`, not `path`.

Plot the CSV and copy it to the laptop (container `/workspace` = host `/home/ubuntu/yolo-dpu-aware`):
```bash
ssh ubuntu@10.8.102.216 "docker exec kv260-ros2 bash -c \"source /opt/ros/humble/setup.bash && python3 /workspace/ros2_ws/scripts/plot_ov_drift.py /workspace/ov_drift.csv /workspace/ov_drift.svg\""
scp ubuntu@10.8.102.216:/home/ubuntu/yolo-dpu-aware/ov_drift.svg .
```

Inspect topics directly (inside container after sourcing ROS):
```bash
source /opt/ros/humble/setup.bash
source /workspace/ros2_ws/install/setup.bash
ros2 topic echo /ov_msckf/odomimu --once
ros2 topic hz /ov_msckf/odomimu
ros2 topic list | grep ov_msckf
```
Topics: `/ov_msckf/odomimu`, `/ov_msckf/poseimu`, `/ov_msckf/pathimu`, `/ov_msckf/points_msckf`, `/ov_msckf/points_slam`, `/ov_msckf/trackhist`.
Healthy log values at 5 Hz: budget **200 ms/frame**; `total` ~0.01–0.05 s; `behind` small/steady (it is printed in centiseconds: 1.0 ≈ 10 ms); no `unable to propagate` / `out of order` errors.

Camera + tracked-feature viewer (optional; stop it before timing tests — it costs ~0.9 CPU core and makes OpenVINS publish `trackhist` every frame):
```bash
ssh ubuntu@10.8.102.216
docker exec -it kv260-ros2 bash
source /opt/ros/humble/setup.bash
python3 /workspace/ros2_ws/scripts/ov_camera_view.py --port 8080
```
Open `http://10.8.102.216:8080` (raw stereo + feature overlay; `/stream`, `/tracks`, `/snapshot.jpg`, `/tracks.jpg`). If unreachable, tunnel: `ssh -L 8080:127.0.0.1:8080 ubuntu@10.8.102.216` and open `http://localhost:8080`.

Foxglove (later): inside container `ros2 launch foxglove_bridge foxglove_bridge_launch.xml`, connect Foxglove Studio to `ws://10.8.102.216:8765` (or `ssh -N -L 8765:localhost:8765 ubuntu@10.8.102.216` and use `ws://localhost:8765`). See §5.

Note: `dist` in OpenVINS logs is accumulated path length (`∫|v|dt`), so it creeps ~3 mm/s while stationary even with 1 mm position drift; judge drift with `disp0`/`p_IinG`, not `dist`.
