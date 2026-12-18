# PoC Demo Guide — YOLO Perception + OpenVINS + 3D Deduplication

Step-by-step guide to demonstrate **YOLO defect perception**, **OpenVINS 6-DOF positioning**, and **3D spatial deduplication** working together on the Kria KV260.

---

## 1. Automated Unit Test (Spatial Deduplication)
Verify `SpatialDeduplicator` (0.30 m 3D merge radius) directly inside `kv260-ros2`:
```bash
docker exec -it kv260-ros2 bash -c \
  "source /opt/ros/humble/setup.bash && cd /workspace/ros2_ws && colcon test --packages-select defect_fusion_storage_node --event-handlers console_direct+"
```
- Confirms detections within **0.30 m** merge into a single `DefectRecord`, while detections **> 0.30 m** apart create new records.

---

## 2. Live PoC Demo (YOLO + OpenVINS + Deduplication)

### 2.1 Start All Subsystems on Kria
```bash
sudo swapon /swapfile 2>/dev/null || true
docker start kv260-ros2
docker exec -it kv260-ros2 /workspace/ros2_ws/scripts/run_openvins_tmux.sh
```
*(In a separate terminal, if `/facade/geometry` is not being published by a rangefinder, publish a fixed facade distance for 3D back-projection:)*
```bash
docker exec -d kv260-ros2 bash -c \
  "source /opt/ros/humble/setup.bash && source /workspace/ros2_ws/install/setup.bash && ros2 topic pub -r 10 /facade/geometry inspection_interfaces/msg/FacadeGeometry '{is_valid: true, distance_m: 1.5, gsd_mm_per_px: 1.0, tilt_angle_rad: 0.0}'"
```

### 2.2 Initialize OpenVINS
1. Place the RealSense D455 **completely still** for **2–3 seconds** facing a textured scene.
2. Give **one short, brisk jerk** to trigger `[init]: successful initialization`, then move smoothly.

### 2.3 Demonstrate Deduplication (Slow Pan / Scan)
1. **First pass**: Pan the D455 slowly (matching a steady drone/inspection scan) across **Defect A** (e.g., a printed crack/spall image). YOLO detects it across multiple frames (~10 Hz).
2. **Second pass**: Pan away slightly and return to **Defect A** from a slightly different angle.
   - **Expected result**: `defect_fusion_storage_node` projects each detection into `global` 3D coordinates via OpenVINS TF (`global` → `imu` → `camera_link` → `camera_color_optical_frame`) and **merges them into 1 unique record** (instead of 20+ duplicates).
3. **Move > 0.30 m** to **Defect B**:
   - **Expected result**: A **2nd unique record** is created with its own 3D coordinates and JPEG snapshot.

---

## 3. Inspecting the Results
- **Ground Station Visualizer** (on PC):
  ```bash
  python3 ground_station/visualizer.py
  ```
  Shows live `DefectArray` overlays and the deduplicated `DefectRecord` list.
- **SQLite Database** (on Kria, inside `kv260-ros2`):
  Check the stored unique defect count and 3D coordinates directly in the SQLite3 WAL database.

---

## 4. Demo Without OpenVINS (Moving Monitor Video + `mock_pan_tf.py`)
If you are pointing a **stationary** D455 at a **playing test video** on your monitor (no OpenVINS):
- **Use a moving test video** (rather than a static image) so the defects pan across the frame in sync with `mock_pan_tf.py`.
- Start the YOLO + deduplication stack:
  ```bash
  docker exec -it kv260-ros2 /workspace/ros2_ws/scripts/run_inspection_tmux.sh
  ```
- In another terminal, run [mock_pan_tf.py](file:///home/vicosilalahi/programming/yolo-dpu-aware/ros2_ws/scripts/mock_pan_tf.py) (adjust `--speed` in m/s and `--span` in meters to match your video):
  ```bash
  docker exec -it kv260-ros2 bash -c "source /opt/ros/humble/setup.bash && python3 /workspace/ros2_ws/scripts/mock_pan_tf.py --speed 0.2 --span 2.0"
  ```
