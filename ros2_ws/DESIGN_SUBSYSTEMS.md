# Subsystem Design & Architecture (`ros2_ws` + Ground Station)

Comprehensive Level-2 and Level-3 architecture for **Sub-system 3 (Defect Perception)**, **Sub-system 4 (Data Fusion, Deduplication & Storage)**, **Sub-system 5 (Communication & Telemetry)**, and the **PC Ground Station Visualizer**.

---

## 1. End-to-End System Overview (Level 2)

```mermaid
flowchart LR
    CAM["RealSense D455 / Streamer<br/>image_raw (SensorDataQoS)<br/>geometry + camera_info"]
    SUB3["Sub-system 3<br/>defect_perception_node<br/>DPU B4096/B3136 (10 FPS)"]
    SUB4["Sub-system 4<br/>defect_fusion_storage_node<br/>TF2 + 0.30m Dedup + SQLite"]
    SUB5["Sub-system 5<br/>comm_telemetry_node<br/>WS (:8765) + UDP (:5600)"]
    GS["PC Ground Station<br/>visualizer.py"]

    CAM --> SUB3
    CAM --> SUB4
    CAM --> SUB5
    SUB3 -->|"/inspection/defects"| SUB4
    SUB3 -->|"/inspection/defects"| SUB5
    SUB4 -->|"/inspection/records"| SUB5
    SUB5 <-->|"WS Binary/JSON + stamp_ns"| GS
```

**Step-by-Step Data Flow:**
1. **Camera / Streamer** publishes `640×480` BGR frames (`/camera/color/image_raw` with `SensorDataQoS`), `/facade/geometry`, and `/camera/color/camera_info`.
2. **Sub-system 3 (`defect_perception_node`)** runs YOLOv8-seg on the DPU (up to `max_fps=10.0`) and publishes physical metrics (`length_cm`, `area_cm2`, `bbox_xyxy`, `centroid_px`) on `/inspection/defects`.
3. **Sub-system 4 (`defect_fusion_storage_node`)** projects each detection into 3D `building_frame` via TF2, deduplicates within `0.30 m`, saves SQLite3 + JPEG evidence, and publishes `/inspection/records`.
4. **Sub-system 5 (`comm_telemetry_node`)** streams `480×360` preview frames, `/inspection/defects` overlays, and `/inspection/records` snapshots over WebSocket (`:8765`) to the **PC Ground Station (`visualizer.py`)**.

**Design Trade-offs:**
- **Onboard vs. Ground Station:** Raw `640×480` inference and SQLite/JPEG evidence stay onboard the KV260 so no data is lost during wireless outages; only compressed `480×360` preview frames and lightweight `DefectArray`/`DefectRecord` payloads cross the network.

---

## 2. Sub-system 3: Defect Perception (`defect_perception_node`) — Level 3

```mermaid
flowchart TD
    IN["/camera/color/image_raw<br/>(640x480 BGR)"] --> RL{"max_fps Gate<br/>(10.0 Hz)"}
    RL -->|"Skip"| DROP["Drop Frame"]
    RL -->|"Pass"| LB["Letterbox 640x640<br/>+ BGR to RGB"]
    LB --> LUT["256-Entry LUT<br/>Quantize (int8)"]
    LUT --> DPU["VART execute_async()<br/>DPUCZDX8G (~43 ms)"]
    DPU --> DEC["seg_decoder<br/>DFL + NMS + Bbox Mask"]
    DEC --> MQ["MetricQuantifier<br/>Bbox-ROI findNonZero<br/>+ minAreaRect"]
    MQ --> PUB["Publish /inspection/defects<br/>(DefectArray)"]
```

**Step-by-Step Pipeline:**
1. **`max_fps` Gate:** Drops incoming 30 Hz frames if `< 100 ms` has elapsed since the last inference (`max_fps=10.0`).
2. **Letterbox + `BGR→RGB`:** Resizes `640×480` to `640×640` with grey `114` padding.
3. **256-Entry LUT Quantization:** Maps `uint8` RGB `[0..255]` to `int8` `[-128..127]` via `in_lut_[]` (zero per-pixel float math).
4. **VART `execute_async()`:** Runs DPU inference using pre-allocated `TensorBuffer`s (`~43 ms` on `B4096`).
5. **`seg_decoder`:** Decodes DFL boxes, runs `cv::dnn::NMSBoxes`, and reconstructs binary masks only inside each surviving bbox in `160×160` proto space.
6. **`MetricQuantifier`:** Crops the mask to the bbox ROI, runs `cv::findNonZero` + `cv::minAreaRect`, and converts pixels to `cm`/`cm²` using `gsd_mm_per_px`.

**Design Trade-offs & Explanation:**
- **Why `max_fps=10.0` + `cv::setNumThreads(1)`:** The KV260 shares 4 ARM Cortex-A53 cores with OpenVINS (30 Hz stereo + 200 Hz IMU). Capping YOLO at 10 Hz and restricting OpenCV to 1 thread prevents thread-pool contention and leaves CPU headroom for VIO.
- **Why `Release` (`-O3`), 256-entry LUT, and bbox-only mask decode:** Eliminates per-frame `TensorBuffer` allocations, `1.23M` float `lrint` calls, and full `160×160×32` proto matmuls—cutting total frame time from `186.7 ms` (`5.6 FPS`) down to `73–83 ms` (`13.3 FPS`).
- **Why `publish_masks: false`:** Avoids copying `~750 KB/frame` of unused `mono8` masks into `DefectArray` (physical `length_cm` and `area_cm2` are already computed).

---

## 3. Sub-system 4: Data Fusion, Deduplication & Storage (`defect_fusion_storage_node`) — Level 3

```mermaid
flowchart TD
    DA["/inspection/defects<br/>(DefectArray)"] --> RB["RecordBinder<br/>Back-project (cx, cy)<br/>+ distance_m"]
    TF["TF2 Lookup<br/>camera -> building_frame"] --> RB
    RB --> DEDUP["SpatialDeduplicator<br/>3D Radius <= 0.30 m"]
    DEDUP -->|"New or Updated"| SQL["SqliteStore (WAL)<br/>+ Save JPEG Snapshot"]
    SQL --> REC["Publish /inspection/records<br/>(DefectRecord)"]
```

**Step-by-Step Pipeline:**
1. **`RecordBinder`:** Subscribes to `/inspection/defects` and back-projects each 2D `(cx, cy)` centroid using `CameraInfo` (`fx, fy, cx, cy`) and `FacadeGeometry.distance_m` into `camera_color_optical_frame`.
2. **TF2 Transform:** Transforms the 3D point from `camera_color_optical_frame` into `building_frame` (ENU, meters).
3. **`SpatialDeduplicator`:** Checks if an existing defect of the same class lies within `r ≤ 0.30 m`; if so, merges/updates it, otherwise assigns a new `UUIDv4`.
4. **`SqliteStore`:** Writes the metadata row to SQLite3 (WAL mode), saves the annotated JPEG snapshot to disk, and publishes `/inspection/records`.

**Design Trade-offs & Explanation:**
- **Why 3D deduplication in `building_frame`:** Prevents saving duplicate snapshots of the same crack/spalling across consecutive frames as the UAV hovers or pans slowly.
- **Why SQLite3 WAL + local JPEGs:** Enables persistent store-and-forward (`≤ 3 Hz` nominal) so records can be drained to the Ground Station after temporary link outages.

---

## 4. Sub-system 5 (`comm_telemetry_node`) & Ground Station — Level 3

```mermaid
sequenceDiagram
    participant CAM as Camera / Streamer
    participant PERC as defect_perception_node
    participant STOR as defect_fusion_storage_node
    participant COMM as telemetry_bridge_node
    participant GS as visualizer.py

    CAM->>PERC: Image (stamp_ns)
    CAM->>COMM: Image (stamp_ns, SensorDataQoS)
    COMM->>GS: WS Binary [0][stamp_ns][JPEG 480x360]
    PERC->>COMM: DefectArray (stamp_ns)
    COMM->>GS: WS JSON {"type":"defects","stamp_ns":...}
    GS->>GS: Match stamp_ns (or latest_defects) & Draw
    STOR->>COMM: DefectRecord (snapshot_path)
    COMM->>GS: WS Binary [len][JSON][JPEG]
    GS->>COMM: WS JSON ACK {"defect_id","sha256","accepted":true}
    COMM->>STOR: /telemetry/defect_ack (DefectAck)
```

**Step-by-Step Sequence:**
1. **Preview Stream:** `telemetry_bridge_node` receives `/camera/color/image_raw` (`SensorDataQoS`), resizes to `480×360` JPEG (quality `60`), and sends `[4B 0][8B stamp_ns][JPEG]` over WebSocket.
2. **Live Detections:** When `defect_perception_node` finishes inference, `telemetry_bridge_node` sends `{"type":"defects","stamp_ns":...,"defects":[...]}` over WebSocket.
3. **Ground Station Sync:** `visualizer.py` matches `stamp_ns` (or falls back to `latest_defects` on intermediate frames) and draws bounding boxes + `L=...cm` labels.
4. **Reliable Record & ACK:** `defect_fusion_storage_node` publishes `/inspection/records` → `telemetry_bridge_node` sends `[4B len][JSON][JPEG]` → `visualizer.py` saves the snapshot and replies with a JSON ACK → `telemetry_bridge_node` publishes `/telemetry/defect_ack`.

**Design Trade-offs & Explanation:**
- **Why built-in `asyncio` RFC 6455 WebSocket:** Zero external `python3-websockets` dependency on KV260 and no version mismatch with newer clients on the PC.
- **Why `stamp_ns` matching + `latest_defects` fallback:** Prevents bounding-box lag when `preview_fps` (`10–30 Hz`) runs faster than `max_fps` (`10 Hz`), while keeping intermediate frames smooth.
- **Why `json_len=0` WS preview:** Works seamlessly through Tailscale + WSL2 NAT without requiring UDP `:5600` port forwarding.
