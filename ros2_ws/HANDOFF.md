# Agent Handoff Document (`feat/ros2-subsystems`)

**Last Updated:** 2026-12-14  
**Branch:** `feat/ros2-subsystems` (do **not** modify `main` or `deploy_kv260/`)  
**Target Hardware:** AMD Kria KV260 (`ubuntu@100.125.199.11` over Tailscale, Ubuntu 22.04 LTS, XRT 2.13.0, Vitis AI 3.5)

---

## 1. Current State (Verified & Working)

- **Docker Image on KV260:** `kv260-ros2:humble` (committed with ROS 2 Humble, Vitis AI 3.5 `.deb`s, `glog 0.5.0`, `boost_filesystem 1.80.0`, and `/usr/local/lib/libxrt_shim.so`).
- **ROS 2 Packages (`ros2_ws/src/`):**
  - `inspection_interfaces`: `FacadeGeometry`, `DefectMetric`, `DefectArray`, `DefectRecord`, `LinkHealth`, `DefectAck`, `ProximityAlert`.
  - `defect_perception_node`: `Release` (`-O3`), `cv::setNumThreads(1)`, `max_fps=10.0`, `publish_annotated_image: false`, `publish_masks: false`, 256-entry LUT, bbox-only proto mask + `MetricQuantifier` ROI crop.
    - **Measured KV260 `B4096` latency:** `infer = 44.1 ms`, `post = 18.3 ms`, **`total = 62.5 ms`** (`16.0 FPS` max; `13.3 FPS` verified end-to-end).
  - `defect_fusion_storage_node`: TF2 3D projection (`building_frame`), `0.30 m` spatial deduplication, SQLite3 WAL + JPEG snapshots.
  - `comm_telemetry_node`: Built-in `asyncio` RFC 6455 WebSocket server (`:8765`), `SensorDataQoS` `/camera/color/image_raw` subscription, `stamp_ns`-tagged `480×360` preview + `DefectArray` JSON + `DefectRecord`/`DefectAck`.
- **Ground Station (`ground_station/`):**
  - `visualizer.py`: Connects to `ws://<kv260_ip>:8765/ws`, syncs detections by `stamp_ns` (with `latest_defects` fallback), saves snapshots, sends ACKs.
  - `dummy_publisher.py`: Local PC dummy ROS 2 source.
- **Documentation:** [ros2_ws/README.md](README.md) and [ros2_ws/DESIGN_SUBSYSTEMS.md](DESIGN_SUBSYSTEMS.md) are up to date.

---

## 2. Key Gotchas & Constraints

1. **Always use `array.array('B')` (`msg._data = arr`)** in Python `rclpy` `Image` publishers (`msg.data = bytes` takes ~1s/frame on ARM).
2. **Preload `libxrt_shim.so`** (`LD_PRELOAD=/usr/local/lib/libxrt_shim.so`) when launching `defect_perception_node` on KV260 (provides `xclIPSetReadRange` for Vitis AI 3.5).
3. **Single PL Overlay Constraint:** `xmutil` loads one `.xclbin` at a time. If OpenVINS uses a PL-accelerated frontend, it must be compiled together with `DPUCZDX8G` into a single `.xclbin`.

---

## 3. Next Steps for Future Agents

1. **RealSense D455 Integration:** Connect `realsense2_camera` (`640×480 @ 15 Hz` RGB/Depth, `30 Hz` Stereo + `200 Hz` IMU) and remap `/sensor/camera/...` topics per ICD-01..04.
2. **Sub-system 1 & 2 (OpenVINS + Facade Proximity):**
   - Integrate OpenVINS (`/ov_msckf/odomimu` → `/localization/building_pose`) and `FacadeGeometry` (`/facade/geometry`).
   - Pin OpenVINS + RealSense to CPU cores `0–1` and `defect_perception_node` / `defect_fusion_storage_node` / `comm_telemetry_node` to cores `2–3` (`taskset`).
3. **Production Flight Mode:** Keep `preview_fps=10.0` (or `5.0`) and `mock_geometry:=false`.
