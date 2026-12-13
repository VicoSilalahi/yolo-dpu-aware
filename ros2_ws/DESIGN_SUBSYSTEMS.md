# Subsystem Design & Architecture (`ros2_ws` + Ground Station)

Comprehensive Level-2 and Level-3 architecture for **Sub-system 3 (Defect Perception)**, **Sub-system 4 (Data Fusion, Deduplication & Storage)**, **Sub-system 5 (Communication & Telemetry)**, and the **PC Ground Station Visualizer**.

---

## 1. End-to-End System Overview (Level 2)

```mermaid
flowchart LR
    CAM["RealSense D455 / Pan Streamer<br/>/camera/color/image_raw (SensorDataQoS)<br/>/facade/geometry, /camera/color/camera_info"]
    SUB3["Sub-system 3: defect_perception_node<br/>DPUCZDX8G (B4096/B3136) + max_fps=10.0"]
    SUB4["Sub-system 4: defect_fusion_storage_node<br/>TF2 3D Projection + 0.30m Deduplication + SQLite3"]
    SUB5["Sub-system 5: comm_telemetry_node<br/>Asyncio RFC6455 WS (:8765) + UDP (:5600)"]
    GS["PC Ground Station<br/>ground_station/visualizer.py"]

    CAM --> SUB3
    CAM --> SUB4
    CAM --> SUB5
    SUB3 -->|"/inspection/defects (DefectArray)"| SUB4
    SUB3 -->|"/inspection/defects (DefectArray)"| SUB5
    SUB4 -->|"/inspection/records (DefectRecord)"| SUB5
    SUB5 <-->|"WS Binary/JSON + stamp_ns"| GS
```

---

## 2. Sub-system 3: Defect Perception (`defect_perception_node`) — Level 3

- **CPU Headroom:** `cv::setNumThreads(1)` prevents OpenCV from spawning 4 worker threads that would contend with OpenVINS; `max_fps` (`10.0` default) decouples DPU rate from 30 Hz camera input.
- **DPU Engine (`Release` `-O3`):** Pre-allocated `vart::TensorBuffer`s, 256-entry `in_lut_` quantization (`uint8 → int8`), and channel validation (`c == 64, 2, 32`).
- **Post-Processing:** Bbox-only proto mask dot product (`seg_decoder.cpp`), bbox-ROI `cv::findNonZero` + `minAreaRect` (`metric_quantifier.cpp`), and `publish_masks: false` to avoid `750 KB/frame` unused mask copies.

```mermaid
flowchart TD
    IN["/camera/color/image_raw (640x480 BGR)"] --> RL{"max_fps Gate<br/>(10.0 Hz)"}
    RL -->|"Skip"| DROP["Drop Frame"]
    RL -->|"Pass"| LB["Letterbox 640x640 + BGR->RGB"]
    LB --> LUT["256-Entry LUT Quantize (int8)"]
    LUT --> DPU["VART execute_async() on DPUCZDX8G<br/>(Pre-allocated TensorBuffers, ~43 ms)"]
    DPU --> DEC["seg_decoder: DFL + NMS + Bbox-Only Proto Mask"]
    DEC --> MQ["MetricQuantifier: Bbox-ROI findNonZero + minAreaRect<br/>(length_cm, area_cm2, centroid_px)"]
    MQ --> PUB["Publish /inspection/defects (DefectArray)"]
```

---

## 3. Sub-system 4: Data Fusion, Deduplication & Storage (`defect_fusion_storage_node`) — Level 3

```mermaid
flowchart TD
    DA["/inspection/defects (DefectArray)"] --> RB["RecordBinder<br/>Back-project (cx, cy) + distance_m -> camera_frame"]
    TF["TF2 Lookup<br/>camera_frame -> building_frame"] --> RB
    RB --> DEDUP["SpatialDeduplicator<br/>3D Euclidean r <= 0.30 m in building_frame"]
    DEDUP -->|"New / Updated Defect"| SQL["SqliteStore (WAL Mode)<br/>+ Save Annotated JPEG Snapshot"]
    SQL --> REC["Publish /inspection/records (DefectRecord)"]
```

---

## 4. Sub-system 5 (`comm_telemetry_node`) & Ground Station — Level 3

- **Built-in `asyncio` RFC 6455 WebSocket Server (`:8765`):** Zero external `websockets` dependency on KV260.
- **Timestamp-Synced Preview:** `telemetry_bridge_node` subscribes with `SensorDataQoS` and tags both preview frames (`[4B 0][8B stamp_ns][JPEG]`) and `DefectArray` JSON (`{"type":"defects","stamp_ns":...}`) with `header.stamp`. `visualizer.py` matches `stamp_ns` when available and falls back to `latest_defects` on intermediate frames.

```mermaid
sequenceDiagram
    participant CAM as Camera / Streamer
    participant PERC as defect_perception_node
    participant STOR as defect_fusion_storage_node
    participant COMM as telemetry_bridge_node
    participant GS as ground_station/visualizer.py

    CAM->>PERC: Image (stamp_ns)
    CAM->>COMM: Image (stamp_ns, SensorDataQoS)
    COMM->>GS: WS Binary [0][stamp_ns][JPEG 480x360]
    PERC->>COMM: DefectArray (stamp_ns)
    COMM->>GS: WS JSON {"type":"defects","stamp_ns":...}
    GS->>GS: Match stamp_ns (or latest_defects) & Draw Overlay
    STOR->>COMM: DefectRecord (snapshot_path)
    COMM->>GS: WS Binary [len][JSON][JPEG]
    GS->>COMM: WS JSON ACK {"defect_id","sha256","accepted":true}
    COMM->>STOR: /telemetry/defect_ack (DefectAck)
```
