# `stream/` — modular KV260 streaming runner

This directory contains the refactored 2-class (`crack`, `spalling`) streaming
runner. It builds into `build/stream/libkv260stream.a` and a thin executable
`./run_kv260_stream` at the parent directory. All code lives in namespace
`kv260::stream` and targets C++17.

## Layout

```text
include/kv260/stream/
  core.hpp            Detection, FrameTiming, FrameResult, VideoFrame, constants
  config.hpp          StreamConfig + Source/Inference/Tracker/Output/Artifact configs
  frame_source.hpp    FrameSource interface + make_frame_source factory
  dpu_engine.hpp      DpuEngine interface (XIR/VART hidden behind pimpl)
  byte_tracker.hpp    ByteTrack-style tracker (moved from the repository root)
  tracking_stage.hpp  TrackingStage wrapper
  result_sink.hpp     ResultSink interface + make_result_sink factory
  artifacts.hpp       ArtifactPipeline interface (snapshots/video/UDP)
  stream_app.hpp      StreamApp orchestrator

src/
  input/     VideoCaptureSource, RealSenseSource, make_frame_source
  model/     DpuEngine, letterbox math, pure seg_decoder (DFL/NMS/proto mask)
  tracking/  TrackingStage (mask/area preservation, unique_total)
  output/    JSON serializer, NDJSON/ZMQ/composite sinks
  render/    AnnotationRenderer
  artifacts/ ArtifactPipeline (snapshots, save-video, stream-udp, rate limit)
  app/       CLI parser and StreamApp event loop
app/main.cpp thin entry point (parse, run, catch, return codes)
tests/       minimal no-gtest unit tests for pure modules
```

## Module responsibilities

| Module | Responsibility |
| :--- | :--- |
| `core.hpp` | Plain value types and constants; no behavior. |
| `config.hpp` | Configuration with the same defaults as the original CLI. |
| `frame_source` | Uniform `next(VideoFrame&)` input abstraction. |
| `dpu_engine` | Owns the XIR graph, VART runner and preallocated buffers; performs letterbox, quantize, execute and delegates decoding. |
| `seg_decoder` | Pure DFL box decode, NMS and proto-mask decode; no XIR/VART includes. |
| `tracking_stage` | Wraps `ByteTracker`, copies masks/area from the matching raw detection and sets `unique_total`. |
| `result_sink` | Decoupled per-frame publishing; `NdjsonSink`, `ZmqPubSink`, `CompositeSink`. |
| `artifacts` | Lazily opens video writers, applies the UDP rate limit, writes snapshots and decides when annotations are needed. |
| `app/cli` | Parses every original flag and prints the original usage text. |
| `app/stream_app` | Wires dependencies and runs the single-threaded loop. |

## Build

From `deploy_kv260/`:

```bash
make stream                       # full runner (needs VART/XIR + OpenCV)
make stream USE_REALSENSE=1       # optional RealSense input
make stream USE_ZMQ=1             # optional ZeroMQ PUB output
make stream-test                  # pure modules only (no VART needed)
make clean
```

Feature macros are confined to implementation files: `HAVE_REALSENSE` only in
`src/input/realsense_source.cpp`, `HAVE_ZMQ` only in `src/output/sinks.cpp`,
plus the top-level `Makefile`. Toggling either flag updates
`build/stream/.flags`, which rebuilds the stream objects.

## Extension points

### Add an input source

1. Implement `kv260::stream::FrameSource` (`next(VideoFrame&)` and
   `description()`), e.g. `stream/src/input/my_source.cpp`.
2. Add it to the `make_frame_source` dispatch in
   `stream/src/input/realsense_source.cpp` (the file that owns the factory so
   feature macros stay localized).
3. Extend `SourceConfig`/CLI parsing if the source needs extra parameters.
4. Add the `.cpp` to `STREAM_LIB_SRCS` in the top-level `Makefile`.

### Add an output sink

1. Implement `kv260::stream::ResultSink` (`publish`, optional `flush`).
2. Keep vendor headers and feature macros inside your `.cpp`.
3. Register it in `make_result_sink` in `stream/src/output/sinks.cpp`, gated by
   a field in `OutputConfig` or a new config struct.
4. Add the `.cpp` to `STREAM_LIB_SRCS`.

### Add an artifact target

Extend `ArtifactConfig` and `ArtifactPipeline::Impl::write` in
`stream/src/artifacts/artifact_pipeline.cpp`. Preserve the existing
`need_annotated` decision so annotation work is only paid when an enabled
artifact needs it.

### Add a pure module test

Put assertions in `stream/tests/test_*.cpp`, declare a `run_*_tests()` function
in `stream/tests/test_harness.hpp`, call it from `test_main.cpp`, and add the
test source (plus any pure implementation file) to `STREAM_TEST_SRCS`.

## Behavior notes

- The CLI flags, defaults, NDJSON field ordering, ZMQ multipart layout,
  snapshot filenames (`fault_<track_id>_<class>.jpg` / `_mask.png`), UDP
  GStreamer pipeline string and tracker float matching intentionally match the
  original implementation.
- The original monolith is archived at `old/run_kv260_stream.cpp`; the untouched
  backup is `old/run_kv260_stream.original.cpp`.
