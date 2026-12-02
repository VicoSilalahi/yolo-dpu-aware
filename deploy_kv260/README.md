# KV260 deployment

Copy this directory and the `.xmodel` you want to run into `~/deploy_kv260` on
the KV260. The C++ runner is the primary path; the Python scripts are small
fallbacks.

| File | Purpose |
| :--- | :--- |
| `run_kv260_dpu.cpp` | Single-image VART/XIR runner with DFL decode, NMS, masks, timing, and annotated JPEG output |
| `stream/` | Modularized streaming runner: static library (`build/stream/libkv260stream.a`) + thin `run_kv260_stream` app |
| `stream/include/kv260/stream/` | Public interfaces (`core`, `config`, `frame_source`, `dpu_engine`, `tracking_stage`, `result_sink`, `artifacts`, `stream_app`, `byte_tracker`) |
| `stream/src/` | Implementation modules (`input`, `model`, `tracking`, `output`, `render`, `artifacts`, `app`) |
| `byte_tracker.hpp` | Forwarding header; implementation moved to `stream/include/kv260/stream/byte_tracker.hpp` |
| `bringup.sh` | Loads `kv260-smartcam` (B3136) or `kv260-benchmark-b4096` (B4096) and launches `xilinx/smartcam:2022.1` |
| `Makefile` | Builds `run_kv260_dpu` (`make`), `run_kv260_stream` (`make stream`) and pure-module tests (`make stream-test`) |
| `old/` | Archived originals, including `run_kv260_stream.cpp` and `run_kv260_stream.original.cpp` |
| `run_kv260_dpu.py` | Lightweight raw-tensor sanity runner |
| `postprocess_b3136.py` | Standalone Python DFL/NMS/mask decoder |

## Get an xmodel

The base COCO builds are tracked in `../checkpoints/`:

```text
checkpoints/compiled_kv260_b3136/yolov8n_seg_kv260_b3136.xmodel
checkpoints/compiled_kv260_b4096/yolov8n_seg_kv260_b4096.xmodel
```

The 2-class concrete builds are release assets:

```bash
gh release download kv260-2cls-v1 --repo VicoSilalahi/yolo-dpu-aware \
  --pattern 'yolov8n_seg_concrete_2cls_kv260_b3136.xmodel' \
  --dir checkpoints
```

See [`checkpoints/README.md`](../checkpoints/README.md) for the full artifact
table, hashes, and download commands.

## Build the C++ runner

Build on the KV260 (`aarch64`) **inside** the `xilinx/smartcam:2022.1` container
so the binary links against the container's `libstdc++` and OpenCV ABI (a binary
compiled on the Ubuntu 22.04 host will segfault inside the container):

```bash
cd /workspace
apt-get update && apt-get install -y g++ make pkg-config libopencv-dev libgoogle-glog-dev
make clean && make
make stream
make stream-test   # pure modules only; no VART/XIR or /dev/dpu required
# Optional RealSense + ZeroMQ PUB support:
# make stream USE_REALSENSE=1 USE_ZMQ=1
```

To rebuild the streaming runner after toggling `USE_REALSENSE`/`USE_ZMQ`, just
re-run `make stream`; the Makefile stores the feature flags in
`build/stream/.flags` and recompiles the affected objects automatically.

The streaming target is built as an object tree under `build/stream/obj`,
archived into `build/stream/libkv260stream.a`, and linked against the thin
`stream/app/main.cpp` object to produce `./run_kv260_stream`.

> **Note:** `run_kv260_dpu.cpp` is currently absent from this directory (only
> the archived copy under `old/` exists), so `make`/`make inspect` cannot build
> `run_kv260_dpu` until that source is restored. `make stream` and
> `make stream-test` do not depend on it.

You only need to install those build packages once; the compiled `run_kv260_dpu`
binary is saved in `~/deploy_kv260` on the host and persists across container
restarts.

The Makefile prefers the system VART/XIR headers and falls back to the Vitis AI
conda environment. It accepts either `pkg-config opencv4` or
`pkg-config opencv`. Override the environment if needed:

```bash
make VAI_ENV=/path/to/vitis-ai-env
```

`--inspect` only reads XIR metadata and works without `/dev/dpu`, so it is useful
on a workstation:

```bash
make inspect MODEL=../checkpoints/compiled_kv260_b3136/yolov8n_seg_kv260_b3136.xmodel
```

## Run on the board

```bash
./run_kv260_dpu yolov8n_seg_concrete_2cls_kv260_b3136.xmodel "$IMAGE" \
  -o result_concrete_2cls.jpg \
  --classes crack,spalling
```

Useful options:

```text
-o/--output <path>   annotated image (default result_cpp.jpg)
-c/--conf <float>    confidence threshold (default 0.25)
-i/--iou <float>     NMS IoU threshold (default 0.45)
--classes a,b,c      class names; otherwise CLASSES or class_0...
--inspect            print the DPU I/O layout and exit
--no-draw            benchmark only, write no image
```

The runner prints the DPU input/output layout, warmup and timed iterations
(`--bench`, `--warmup`), mean/p50/p90/FPS, then writes the annotated JPEG.

Observed hardware benchmarks (KV260, `test.jpg`):

| Runner | Model | Target | Latency | FPS |
| :--- | :--- | :--- | :--- | :---: |
| C++ (`run_kv260_dpu`, 10 runs) | 2-class concrete | B3136 | 42.80 ms p50 DPU (mean 42.79 ms, p90 42.83 ms) | **23.37** |
| C++ (`run_kv260_dpu`, 10 runs) | 2-class concrete | B4096 | 27.97 ms p50 DPU (mean 27.96 ms, p90 28.03 ms) | **35.77** |
| C++ (`run_kv260_stream --track --no-json --report-interval 1.0`) | 2-class concrete (`test_concrete_pan.mp4`, end-to-end) | B4096 | ~20.9 ms pre + ~28.1 ms DPU + ~4.8–13.9 ms post+mask+track | **14.7–16.7** |
| C++ (`run_kv260_stream --track --save-snapshots`) | 2-class concrete (`test_concrete_pan.mp4`, end-to-end) | B4096 | Inference + tracking + JPEG/PNG snapshot on new unique faults | **13.8–16.7** |
| C++ (`run_kv260_stream --track --stream-udp ...`) | 2-class concrete (`test_concrete_pan.mp4`, end-to-end) | B4096 | Inference + tracking + 0.5x MJPEG/RTP UDP stream (`10` FPS cap) | **12.1–14.0** |
| Python (`run_kv260_dpu.py`) | 2-class concrete | B3136 | 72.79 ms DPU | **13.7** |
| Python (`run_kv260_dpu.py`) | 80-class COCO | B3136 | 80.33 ms DPU | **12.4** |

## Streaming 2-class runner (`run_kv260_stream`)

The streaming runner is implemented under `stream/` in the `kv260::stream`
namespace as a small static library plus a thin executable. The original
single-file source is archived at `old/run_kv260_stream.cpp` (the untouched
pre-refactor backup remains `old/run_kv260_stream.original.cpp`).

Data flow is single-threaded and uses pre-allocated DPU buffers:

```text
FrameSource::next(VideoFrame)
  -> DpuEngine::infer (letterbox, quantize, VART execute, DFL/NMS/proto decode)
  -> TrackingStage::update (optional ByteTrack, mask/area preservation)
  -> ResultSink::publish (NDJSON stdout, optional ZMQ multipart JSON + mask PNGs)
  -> ArtifactPipeline::write (snapshots, --save-video, --stream-udp)
```

- **Input** (`frame_source.hpp`, `src/input/`): `VideoCaptureSource` (`.mp4`, image directory/glob, V4L2 camera index) and optional `RealSenseSource` (`--source realsense` with `USE_REALSENSE=1`).
- **Model** (`dpu_engine.hpp`, `src/model/`): `DpuEngine` owns the XIR graph, VART runner and pre-allocated buffers; `seg_decoder` is a pure DFL/NMS/proto-mask decoder with the original output mapping and detection ordering.
- **Tracking** (`tracking_stage.hpp`, `src/tracking/`): `TrackingStage` wraps `ByteTracker` (`--track`) and keeps the original mask/area preservation and `unique_total` logic.
- **Output** (`result_sink.hpp`, `src/output/`): per-frame NDJSON to `stdout` (or `--zmq-pub tcp://*:5555` with `USE_ZMQ=1`, sending multipart `[JSON, mask_png_0, ...]` on new unique faults or every frame with `--export-masks`).
- **Artifacts** (`artifacts.hpp`, `src/artifacts/`): `--save-snapshots <dir>` (annotated JPEG + lossless mask PNG on `is_new_unique`), `--stream-udp <host:port>` (`--stream-scale 0.5 --stream-fps 10` MJPEG/RTP stream) and optional `--save-video out.mp4`; annotations are rendered only when needed.
- **Reports**: `--no-json --report-interval 1.0` keeps the low-overhead periodic summary on `stdout`.

```bash
# Bring up B4096 + container on host:
./bringup.sh -b4096

# Inside container (tracking + unique-fault snapshots + live UDP stream):
./run_kv260_stream yolov8n_seg_concrete_2cls_kv260_b4096.xmodel \
  --source test_concrete_pan.mp4 --track --no-json --report-interval 1.0 \
  --save-snapshots snapshots/ --stream-udp <HOST_IP>:5000 --stream-scale 0.5 --stream-fps 10
```

To view the MJPEG/RTP stream on the ground station:

```bash
printf "v=0\no=- 0 0 IN IP4 127.0.0.1\ns=Stream\nc=IN IP4 0.0.0.0\nt=0 0\nm=video 5000 RTP/AVP 26\n" > stream.sdp
ffplay -protocol_whitelist file,rtp,udp -fflags nobuffer -flags low_delay stream.sdp
```

## Python fallbacks

Raw tensors and latency:

```bash
python3 run_kv260_dpu.py yolov8n_seg_concrete_2cls_kv260_b3136.xmodel "$IMAGE"
```

Decoded result:

```bash
python3 postprocess_b3136.py \
  yolov8n_seg_concrete_2cls_kv260_b3136.xmodel "$IMAGE" \
  -o result_concrete_2cls.jpg \
  --classes crack,spalling
```

`postprocess_b3136.py` reads the class count from the xmodel. `--classes` and
the `CLASSES` environment variable are interchangeable; both fall back to COCO
names when unset. The file name is historical: it works with the B3136 and B4096
builds and with any class count.

## Container

```bash
cd ~/deploy_kv260
docker run --rm -it --privileged \
  -v /dev:/dev -v /sys:/sys \
  -v /lib/firmware/xilinx:/lib/firmware/xilinx \
  -v "$PWD":/workspace -w /workspace \
  -e PYTHONPATH=/workspace/python_libs \
  -e XLNX_VART_FIRMWARE=/lib/firmware/xilinx/kv260-smartcam/kv260-smartcam.xclbin \
  xilinx/smartcam:2022.1 bash
```
*(For `kv260-benchmark-b4096`, set `XLNX_VART_FIRMWARE=/lib/firmware/xilinx/kv260-benchmark-b4096/kv260-benchmark-b4096.xclbin`.)*

Load the overlay before running:

```bash
sudo xmutil unloadapp 0
sudo xmutil loadapp kv260-smartcam        # B3136
# or: sudo xmutil loadapp kv260-benchmark-b4096
xbutil examine
```

## Sample image

`test.jpg` is a local, gitignored convenience file. Use your own image through
`$IMAGE`, or the committed 2-class example under `assets/` when it is available.
Do not assume a fresh clone contains `deploy_kv260/test.jpg`.

## Target notes

- B3136 matches `kv260-smartcam`, fingerprint `0x101000016010406`.
- B4096 matches the DPU-only `kv260-benchmark-b4096` overlay, fingerprint
  `0x101000016010407`.
- Match the xmodel to the loaded overlay. `--inspect` prints the target recorded
  in `meta.json`; `xdputil query` prints the target on the board.
