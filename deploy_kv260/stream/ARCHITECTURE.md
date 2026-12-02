# `kv260::stream` Block Diagram

## Level 0 — System Context

- **Inputs:** CLI flags, `.xmodel`, Video / Camera / RealSense frames
- **System:** `kv260::stream` (`stream/app/main.cpp`)
- **Outputs:** NDJSON stdout, ZeroMQ PUB, periodic `[report]`, fault snapshots, annotated video, UDP stream

---

## Level 1 — System Pipeline

Synchronous, single-threaded per-frame loop orchestrated by `StreamApp::run()` (`stream/src/app/stream_app.cpp`).

```mermaid
flowchart LR
    IN["Inputs<br/>(CLI args, .xmodel,<br/>Video / Camera / RealSense)"]
    CLI["CLI Parser<br/>(app/cli)"]
    SRC["FrameSource<br/>(input/)"]
    DPU["DpuEngine<br/>(model/)"]
    TRK["TrackingStage<br/>(tracking/, optional)"]
    SINK["ResultSink<br/>(output/)"]
    ART["ArtifactPipeline<br/>(artifacts/ + render/)"]
    OUT["Outputs<br/>(NDJSON, ZMQ, Snapshots,<br/>Video, UDP, Report)"]

    IN --> CLI
    CLI -->|StreamConfig| SRC
    CLI -->|StreamConfig| DPU
    CLI -->|StreamConfig| TRK
    CLI -->|StreamConfig| SINK
    CLI -->|StreamConfig| ART

    SRC -->|VideoFrame| DPU
    DPU -->|FrameResult: detections + timing| TRK
    TRK -->|FrameResult + track_id + unique_total| SINK
    DPU -.->|if tracker disabled| SINK
    TRK -->|FrameResult| ART
    SRC -->|frame.bgr| ART

    SINK --> OUT
    ART --> OUT
```

---

## Level 2 — Subsystem Internals

Breakdown of each Level 1 block into its concrete modules under `stream/src/`.

```mermaid
flowchart TB
    subgraph INPUT["1. FrameSource (src/input/)"]
        direction TB
        F_FAC["make_frame_source()"]
        V_SRC["VideoCaptureSource<br/>(file / V4L2 / GStreamer)"]
        R_SRC["RealSenseSource<br/>(optional HAVE_REALSENSE)"]
        F_FAC --> V_SRC
        F_FAC --> R_SRC
    end

    subgraph MODEL["2. DpuEngine (src/model/)"]
        direction TB
        LB["letterbox.hpp<br/>(resize + pad)"]
        VART["DpuEngine (XIR / VART)<br/>(quantize + DPU execute)"]
        DEC["seg_decoder<br/>(DFL box + NMS + proto mask)"]
        LB --> VART --> DEC
    end

    subgraph TRACK["3. TrackingStage (src/tracking/)"]
        direction TB
        BT["ByteTracker<br/>(byte_tracker.hpp)"]
        PRES["Mask & Area Preservation<br/>+ unique_total"]
        BT --> PRES
    end

    subgraph OUTPUT["4. ResultSink (src/output/)"]
        direction TB
        S_FAC["make_result_sink()"]
        JSON["json_serializer"]
        NDJSON["NdjsonSink (stdout)"]
        ZMQ["ZmqPubSink (HAVE_ZMQ)"]
        COMP["CompositeSink"]
        S_FAC --> COMP
        COMP --> NDJSON
        COMP --> ZMQ
        NDJSON --> JSON
        ZMQ --> JSON
    end

    subgraph ARTIFACTS["5. ArtifactPipeline & Render (src/artifacts/, src/render/)"]
        direction TB
        GATE{"need_annotated?"}
        ANN["AnnotationRenderer<br/>(annotator)"]
        SNAP["Fault Snapshots<br/>(.jpg + _mask.png)"]
        VID["VideoWriter<br/>(save-video)"]
        UDP["UDP GStreamer<br/>(rate-limited)"]
        GATE -->|yes| ANN
        ANN --> SNAP
        ANN --> VID
        ANN --> UDP
    end

    INPUT -->|VideoFrame| MODEL
    MODEL -->|detections + timing| TRACK
    TRACK -->|FrameResult| OUTPUT
    TRACK -->|FrameResult| ARTIFACTS
    INPUT -->|frame.bgr| ARTIFACTS
```

---

## Runtime Execution Flowchart (Level 1.5 — Startup & Per-Frame Loop)

Shows the control flow in `main()` (`stream/app/main.cpp`) and `StreamApp::run()` (`stream/src/app/stream_app.cpp`), including conditional branches for tracking, periodic reporting, and artifact generation.

```mermaid
flowchart TD
    START([Start: run_kv260_stream]) --> PARSE["Parse CLI args<br/>(app/cli)"]
    PARSE -->|parse error / --help| EXIT_ERR([Return non-zero / 0])
    PARSE -->|valid StreamConfig| INIT["Construct dependencies:<br/>1. DpuEngine (load .xmodel)<br/>2. FrameSource<br/>3. ResultSink<br/>4. TrackingStage (if enabled)<br/>5. ArtifactPipeline"]
    INIT -->|startup exception| EXIT_ERR
    INIT --> LOOP{"frame_source->next(frame)<br/>got frame?"}

    LOOP -->|No / EOF| FLUSH["sink->flush()"]
    FLUSH --> EXIT_OK([Return 0])

    LOOP -->|Yes| RESET["Reset per-frame fields<br/>(frame_id++, timestamp_ms, unique_total=0)"]
    RESET --> INFER["engine.infer()<br/>(letterbox -> DPU -> seg_decoder)"]
    INFER --> TRK_CHK{"tracking enabled?"}
    TRK_CHK -->|Yes| TRK_RUN["tracking->update(res)<br/>(ByteTracker + mask/area + unique_total)"]
    TRK_CHK -->|No| PUB
    TRK_RUN --> PUB["sink->publish(res)<br/>(NDJSON / ZMQ)"]

    PUB --> REP_CHK{"report_interval_s > 0<br/>and elapsed >= interval?"}
    REP_CHK -->|Yes| REP_OUT["Print [report] fps/dets/unique_total<br/>Reset window counters"]
    REP_CHK -->|No| ART_CHK
    REP_OUT --> ART_CHK{"Any artifact enabled<br/>(snapshots / save-video / stream-udp)?"}

    ART_CHK -->|No| LOOP
    ART_CHK -->|Yes| ANN_CHK{"need_annotated?"}
    ANN_CHK -->|Yes| ANN_RUN["AnnotationRenderer<br/>(draw boxes, masks, HUD)"]
    ANN_CHK -->|No| ART_WRITE["Write enabled artifacts<br/>(snapshots / video / rate-limited UDP)"]
    ANN_RUN --> ART_WRITE
    ART_WRITE --> LOOP
```

---

## Level 2 — Subsystem Flowcharts

### 1. FrameSource (`src/input/`)

```mermaid
flowchart TD
    IN([SourceConfig]) --> FAC["make_frame_source()"]
    FAC --> SRC_DEC{"RealSense enabled<br/>& HAVE_REALSENSE?"}
    SRC_DEC -->|No| VCAP["VideoCaptureSource<br/>(OpenCV VideoCapture)"]
    SRC_DEC -->|Yes| RS["RealSenseSource<br/>(librealsense2 pipeline)"]
    VCAP --> NEXT{"next(VideoFrame&)"}
    RS --> NEXT
    NEXT -->|frame available| OK(["Return true<br/>(frame.bgr + timestamp_ms)"])
    NEXT -->|EOF / error| EOF(["Return false"])
```

### 2. DpuEngine (`src/model/`)

```mermaid
flowchart TD
    IN(["frame.bgr + InferenceConfig"]) --> LB["letterbox()<br/>Resize & pad to DPU input shape"]
    LB --> QUANT["Quantize input tensor<br/>(input scale)"]
    QUANT --> EXEC["VART Runner execute_async()<br/>+ wait()"]
    EXEC --> DEQUANT["Dequantize output tensors<br/>(detection + proto heads)"]
    DEQUANT --> DFL["seg_decoder: DFL box decode<br/>+ class score filter"]
    DFL --> NMS["seg_decoder: NMS"]
    NMS --> MASK["seg_decoder: proto-mask decode<br/>& crop to box"]
    MASK --> OUT(["detections + FrameTiming"])
```

### 3. TrackingStage (`src/tracking/`)

```mermaid
flowchart TD
    IN(["FrameResult (raw detections)"]) --> BT["ByteTracker::update()<br/>(Kalman predict + IoU association)"]
    BT --> LOOP{"For each active track"}
    LOOP -->|match raw detection| PRES["Copy mask & area<br/>from matched raw detection"]
    PRES --> UNIQ["Update unique_total<br/>(seen track IDs)"]
    UNIQ --> LOOP
    LOOP -->|done| OUT(["FrameResult<br/>(with track_id + unique_total)"])
```

### 4. ResultSink (`src/output/`)

```mermaid
flowchart TD
    IN(["OutputConfig"]) --> FAC["make_result_sink()"]
    FAC --> COMP["CompositeSink"]
    COMP --> NDJSON["NdjsonSink"]
    COMP --> ZMQ_DEC{"ZMQ enabled<br/>& HAVE_ZMQ?"}
    ZMQ_DEC -->|Yes| ZMQ["ZmqPubSink"]

    PUB(["publish(FrameResult)"]) --> COMP
    NDJSON --> SER["json_serializer::to_json()"]
    ZMQ --> SER
    SER --> STDOUT(["Write NDJSON line to stdout"])
    SER --> ZMQPUB(["Send multipart ZMQ PUB message"])
```

### 5. ArtifactPipeline & Render (`src/artifacts/`, `src/render/`)

```mermaid
flowchart TD
    IN(["frame.bgr + FrameResult"]) --> GATE{"need_annotated?<br/>(save-video / stream-udp /<br/>new unique fault snapshot)"}
    GATE -->|Yes| ANN["AnnotationRenderer::render()<br/>(boxes, masks, track IDs, HUD)"]
    GATE -->|No| SKIP(["Return (no-op)"])

    ANN --> SNAP_CHK{"New unique track_id<br/>& snapshots enabled?"}
    SNAP_CHK -->|Yes| SNAP["Write fault_<id>_<class>.jpg<br/>+ _mask.png"]
    SNAP_CHK -->|No| VID_CHK
    SNAP --> VID_CHK{"save-video enabled?"}

    VID_CHK -->|Yes| VID["Lazy-open VideoWriter<br/>& write annotated frame"]
    VID_CHK -->|No| UDP_CHK
    VID --> UDP_CHK{"stream-udp enabled<br/>& rate-limit elapsed?"}

    UDP_CHK -->|Yes| UDP["Lazy-open GStreamer UDP<br/>& push annotated frame"]
    UDP_CHK -->|No| DONE(["Done"])
    UDP --> DONE
```
