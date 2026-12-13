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

**Design Trade-offs & Explanation:**
- **Why built-in `asyncio` RFC 6455 WebSocket:** Zero external `python3-websockets` dependency on KV260 and no version mismatch with newer clients on the PC.
- **Why `stamp_ns` matching + `latest_defects` fallback:** Prevents bounding-box lag when `preview_fps` (`10–30 Hz`) runs faster than `max_fps` (`10 Hz`), while keeping intermediate frames smooth.
- **Why `json_len=0` WS preview:** Works seamlessly through Tailscale + WSL2 NAT without requiring UDP `:5600` port forwarding.
