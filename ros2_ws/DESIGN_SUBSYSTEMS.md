# Subsystem Design & Architecture (`ros2_ws` + Ground Station)

Structured by **Level 1 (System)**, **Level 2 (Subsystem Block Diagrams & ISO 5807 Flowcharts)**, and **Level 3 (Deep-Dive ISO 5807 Flowcharts)** for **Sub-system 3 (Defect Perception)**, **Sub-system 4 (Data Fusion, Deduplication & Storage)**, **Sub-system 5 (Communication & Telemetry)**, and the **PC Ground Station**.

---

## Level 1: System Block Diagram (Sectioned Overview)

```mermaid
flowchart LR
    subgraph SENS["Acquisition & Geometry"]
        CAM["RealSense D455 / Streamer<br/>image_raw, geometry, camera_info"]
    end
    subgraph KV260["Onboard Kria KV260 (ros2_ws)"]
        SUB3["Sub-system 3<br/>defect_perception_node"]
        SUB4["Sub-system 4<br/>defect_fusion_storage_node"]
        SUB5["Sub-system 5<br/>comm_telemetry_node"]
    end
    subgraph PC["Ground Station (PC)"]
        GS["visualizer.py<br/>WS (:8765) + UDP (:5600)"]
    end

    CAM --> SUB3
    CAM --> SUB4
    CAM --> SUB5
    SUB3 -->|"/inspection/defects"| SUB4
    SUB3 -->|"/inspection/defects"| SUB5
    SUB4 -->|"/inspection/records"| SUB5
    SUB5 <-->|"WS Binary/JSON + stamp_ns"| GS
```

**Step-by-Step Data Flow:**
1. **Acquisition** publishes `640×480` BGR frames (`/camera/color/image_raw`, `SensorDataQoS`), `/facade/geometry`, and `/camera/color/camera_info`.
2. **Sub-system 3** runs YOLOv8-seg on the DPU (capped at `max_fps=10.0`) and publishes physical metrics on `/inspection/defects`.
3. **Sub-system 4** projects each detection into 3D `building_frame` via TF2, deduplicates within `0.30 m`, saves SQLite3 + JPEG evidence, and publishes `/inspection/records`.
4. **Sub-system 5** streams `480×360` preview frames, `/inspection/defects` overlays, and `/inspection/records` snapshots over WebSocket (`:8765`) to the **PC Ground Station**.

---

## Level 2: Subsystem Block Diagrams & ISO 5807 Flowcharts

### 2.1 Sub-system 3 (`defect_perception_node`) — ISO 5807 Flowchart

```mermaid
flowchart TD
    S(["Start: on_image(msg)"]) --> G{"Elapsed >=<br/>1000 / max_fps?"}
    G -->|"No"| E1(["Return (Drop)"])
    G -->|"Yes"| V{"Valid & fresh<br/>/facade/geometry?"}
    V -->|"No"| E2(["Return (Drop)"])
    V -->|"Yes"| PRE["Letterbox 640x640<br/>+ BGR->RGB + 256-LUT"]
    PRE --> DPU["VART execute_async()<br/>DPUCZDX8G (~43 ms)"]
    DPU --> DEC["seg_decoder +<br/>MetricQuantifier"]
    DEC --> DET{"Detections<br/>empty?"}
    DET -->|"Yes"| E3(["Return"])
    DET -->|"No"| PUB[/"Publish /inspection/defects<br/>(DefectArray)"/]
    PUB --> E4(["End"])
```

**Design Trade-offs:**
- **`max_fps=10.0` + `cv::setNumThreads(1)`:** Prevents OpenCV thread-pool contention with OpenVINS (30 Hz stereo + 200 Hz IMU) on the 4-core ARM Cortex-A53.
- **`Release` (`-O3`) + 256-entry LUT + `publish_masks: false` + `publish_annotated_image: false`:** Cuts total frame time from `186.7 ms` (`5.6 FPS`) down to **`62.5 ms`** (`infer = 44.1 ms`, `post = 18.3 ms`, **16.0 FPS** max). Visual rendering is offloaded to `ground_station/visualizer.py`.

---

### 2.2 Sub-system 4 (`defect_fusion_storage_node`) — ISO 5807 Flowchart

```mermaid
flowchart TD
    S(["Start: on_defects(msg)"]) --> TF{"TF2 Lookup<br/>building_frame?"}
    TF -->|"Fail"| E1(["Return (Warn)"])
    TF -->|"OK"| PROJ["RecordBinder:<br/>Back-project (cx, cy) +<br/>distance_m -> 3D (x,y,z)"]
    PROJ --> DEDUP["SpatialDeduplicator:<br/>3D Radius <= 0.30 m"]
    DEDUP --> SQL[/"SqliteStore (WAL) +<br/>Save JPEG Snapshot"/]
    SQL --> PUB[/"Publish /inspection/records<br/>(DefectRecord)"/]
    PUB --> E2(["End"])
```

---

### 2.3 Sub-system 5 (`comm_telemetry_node`) & Ground Station — Sequence Diagram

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

---

## Level 3: Deep-Dive ISO 5807 Flowcharts

### 3.1 `seg_decoder` & `MetricQuantifier` (Inside Sub-system 3)

```mermaid
flowchart TD
    S(["Start: decode_segmentation()"]) --> STR["Loop 3 Strides (8, 16, 32)<br/>& Grid Cells (y, x)"]
    STR --> CONF{"max(sigmoid(cls))<br/>>= conf_thresh?"}
    CONF -->|"No"| STR
    CONF -->|"Yes"| DFL["Decode 4-sided DFL<br/>(16-bin Softmax) +<br/>Un-letterbox"]
    DFL --> NMS["cv::dnn::NMSBoxes<br/>(iou_thresh = 0.45)"]
    NMS --> LOOP["For Each Surviving Box"]
    LOOP --> PROTO["Dequantize & Dot-Product<br/>32 Proto Coeffs<br/>(Bbox ROI Only in 160x160)"]
    PROTO --> RSZ["Resize ROI -> Bbox Size<br/>& Threshold (> 0.0)"]
    RSZ --> ROI["MetricQuantifier:<br/>Crop Mask to Bbox ROI"]
    ROI --> FNZ["cv::findNonZero() +<br/>cv::minAreaRect()"]
    FNZ --> CONV["Compute length_cm,<br/>area_cm2, centroid_px<br/>using gsd_mm_per_px"]
    CONV --> E(["Return Detections + Metrics"])
```

### 3.2 `SpatialDeduplicator` & `SqliteStore` (Inside Sub-system 4)

```mermaid
flowchart TD
    S(["Start: deduplicate(pt_3d, class_id)"]) --> SCAN["Scan Active Defects<br/>in Memory / SQLite"]
    SCAN --> MATCH{"Same class_id AND<br/>||p - pt_3d|| <= 0.30 m?"}
    MATCH -->|"Yes"| MERGE["Merge: Update EMA Position,<br/>Max Metrics, is_update=true,<br/>Keep Existing UUIDv4"]
    MATCH -->|"No"| NEW["Assign New UUIDv4,<br/>is_update=false"]
    MERGE --> DB[/"SQLite3 WAL UPSERT +<br/>Write Annotated JPEG"/]
    NEW --> DB
    DB --> E(["Return DefectRecord"])
```
