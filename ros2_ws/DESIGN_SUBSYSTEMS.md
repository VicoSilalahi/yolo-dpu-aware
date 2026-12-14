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
    S(["Start: New Camera Frame"]) --> G{"Time Since Last<br/>Inference >= 100 ms?"}
    G -->|"No"| E1(["Drop Frame"])
    G -->|"Yes"| V{"Valid Facade<br/>Geometry Available?"}
    V -->|"No"| E2(["Drop Frame"])
    V -->|"Yes"| PRE["Letterbox 640x640<br/>+ RGB + 256-LUT"]
    PRE --> DPU["Run DPU Inference<br/>(DPUCZDX8G ~43 ms)"]
    DPU --> DEC["Decode Masks &<br/>Quantify Metrics"]
    DEC --> DET{"Any Defects<br/>Detected?"}
    DET -->|"Yes"| PUB[/"Publish DefectArray<br/>(/inspection/defects)"/]
    DET -->|"No"| E3(["End"])
    PUB --> E4(["End"])
```

**Design Trade-offs:**
- **`max_fps=10.0` + `cv::setNumThreads(1)`:** Prevents OpenCV thread-pool contention with OpenVINS (30 Hz stereo + 200 Hz IMU) on the 4-core ARM Cortex-A53.
- **`Release` (`-O3`) + 256-entry LUT + `publish_masks: false` + `publish_annotated_image: false`:** Cuts total frame time from `186.7 ms` (`5.6 FPS`) down to **`62.5 ms`** (`infer = 44.1 ms`, `post = 18.3 ms`, **16.0 FPS** max). Visual rendering is offloaded to `ground_station/visualizer.py`.

---

### 2.2 Sub-system 4 (`defect_fusion_storage_node`) — ISO 5807 Flowchart

```mermaid
flowchart TD
    S(["Start: New DefectArray"]) --> TF{"TF2 Transform to<br/>Building Frame Ready?"}
    TF -->|"No"| E1(["Skip Frame"])
    TF -->|"Yes"| PROJ["Back-project 2D Centroid<br/>+ Depth to 3D (x, y, z)"]
    PROJ --> DEDUP["3D Spatial Deduplication<br/>(Radius <= 0.30 m)"]
    DEDUP --> SQL[/"Save to SQLite (WAL)<br/>+ JPEG Snapshot"/]
    SQL --> PUB[/"Publish DefectRecord<br/>(/inspection/records)"/]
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
    S(["Start: DPU Outputs +<br/>Frame & Facade Geometry"]) --> SCAN

    subgraph DEC["seg_decoder"]
        direction TB
        SCAN["Scan 3 Feature Scales (Strides 8, 16, 32):<br/>Filter by Confidence & Decode Boxes"] --> NMS["Suppress Overlapping Boxes<br/>(Non-Maximum Suppression)"]
        NMS --> DET{"Any Surviving<br/>Detections?"}
        DET -->|"Yes"| MASK["Reconstruct Binary Mask Inside Each<br/>Detection's Box (160x160 Prototype)"]
    end

    DET -->|"No"| E0(["End: No Defects"])
    MASK --> CROP

    subgraph QUANT["MetricQuantifier"]
        direction TB
        CROP["For Each Detection: Crop Mask to Box<br/>& Find Foreground Pixels"] --> PX{"Foreground<br/>Pixels Found?"}
        PX -->|"No"| FB["Fallback: Use Box Center<br/>(Area = 0, Length = 0)"]
        PX -->|"Yes"| METRICS["Compute Centroid, Area (cm2), Length (cm)<br/>& Angle (Rotated Rect, GSD + Tilt)"]
    end

    FB --> E(["End: Return Detections & Metrics"])
    METRICS --> E
```

### 3.2 `SpatialDeduplicator` & `SqliteStore` (Inside Sub-system 4)

```mermaid
flowchart TD
    S(["Start: Deduplicate 3D Defect"]) --> SCAN["Compare Against<br/>Active 3D Defects"]
    SCAN --> MATCH{"Same Class AND<br/>Distance <= 0.30 m?"}
    MATCH -->|"Yes"| MERGE["Merge: Update Position<br/>& Max Metrics<br/>(Keep Existing UUID)"]
    MATCH -->|"No"| NEW["Create New Defect<br/>(Assign New UUID)"]
    MERGE --> DB[/"Upsert SQLite (WAL)<br/>+ Write JPEG"/]
    NEW --> DB
    DB --> E(["Return DefectRecord"])
```
