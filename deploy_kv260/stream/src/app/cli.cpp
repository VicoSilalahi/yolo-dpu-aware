#include "cli.hpp"

#include <iostream>
#include <ostream>
#include <string>

namespace kv260::stream {

// -----------------------------------------------------------------------------
// Usage text
// -----------------------------------------------------------------------------
// Defaults shown here must stay in sync with the config structs in config.hpp:
// conf 0.25, iou 0.45, JSON on, stream-scale 0.5, stream-fps 10.
void print_usage(std::ostream& out, const char* prog) {
  out << "Usage: " << prog << " <model.xmodel> --source <src> [options]\n"
      << "  --source <src>       Video file, image dir/glob, camera index, or 'realsense'\n"
      << "  --conf <float>       Confidence threshold (default: 0.25)\n"
      << "  --iou <float>        NMS IoU threshold (default: 0.45)\n"
      << "  --track              Enable ByteTrack-style unique defect tracking\n"
      << "  --report-interval <s> Print periodic summary every <s> seconds (e.g. 1.0)\n"
      << "  --json-out           Emit per-frame NDJSON to stdout (default: on)\n"
      << "  --no-json            Disable stdout NDJSON\n"
      << "  --zmq-pub <endpoint> Publish NDJSON (+PNG masks) on ZeroMQ PUB (USE_ZMQ=1)\n"
      << "  --export-masks       Include PNG masks on every ZMQ frame (default: new unique only)\n"
      << "  --save-snapshots <d> Save annotated JPEG + mask PNG on new unique faults\n"
      << "  --stream-udp <h:p>   Stream downscaled H.264/RTP over UDP to host:port\n"
      << "  --stream-scale <f>   Downscale factor for UDP stream (default: 0.5)\n"
      << "  --stream-fps <int>   Max FPS for UDP stream (default: 10)\n"
      << "  --save-video <path>  Write annotated video to <path>\n";
}

CliResult parse_cli(int argc, char** argv, std::ostream& out,
                    std::ostream& err) {
  CliResult result;
  // No arguments at all: print usage and fail. (argc >= 1 guaranteed by main.)
  if (argc < 2) {
    print_usage(out, argv[0]);
    result.exit_code = 1;
    return result;
  }

  // Flags are parsed left-to-right; later occurrences override earlier ones.
  // Missing values fall through to the error branch below.
  StreamConfig& config = result.config;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "-h" || arg == "--help") {
      // Help is a success path: exit 0, no run.
      print_usage(out, argv[0]);
      result.exit_code = 0;
      return result;
    } else if (arg == "--source" && i + 1 < argc) {
      config.source.source = argv[++i];
    } else if (arg == "--conf" && i + 1 < argc) {
      config.inference.conf_thresh = std::stof(argv[++i]);
    } else if (arg == "--iou" && i + 1 < argc) {
      config.inference.iou_thresh = std::stof(argv[++i]);
    } else if (arg == "--track") {
      config.tracker.enabled = true;
    } else if (arg == "--report-interval" && i + 1 < argc) {
      config.report_interval_s = std::stod(argv[++i]);
    } else if (arg == "--json-out") {
      config.output.json_out = true;
    } else if (arg == "--no-json") {
      config.output.json_out = false;
    } else if (arg == "--zmq-pub" && i + 1 < argc) {
      config.output.zmq_endpoint = argv[++i];
    } else if (arg == "--export-masks") {
      config.output.export_masks = true;
    } else if (arg == "--save-snapshots" && i + 1 < argc) {
      config.artifacts.save_snapshots = argv[++i];
    } else if (arg == "--stream-udp" && i + 1 < argc) {
      config.artifacts.stream_udp = argv[++i];
    } else if (arg == "--stream-scale" && i + 1 < argc) {
      config.artifacts.stream_scale = std::stof(argv[++i]);
    } else if (arg == "--stream-fps" && i + 1 < argc) {
      config.artifacts.stream_fps = std::stoi(argv[++i]);
    } else if (arg == "--save-video" && i + 1 < argc) {
      config.artifacts.save_video = argv[++i];
    } else if (config.inference.model_path.empty() && arg[0] != '-') {
      // First bare (non-flag) token is the model path.
      config.inference.model_path = arg;
    } else {
      // Unknown flag, missing value, or a second bare token.
      err << "Unknown argument: " << arg << "\n";
      result.exit_code = 1;
      return result;
    }
  }

  // Both a model and a source are mandatory to run.
  if (config.inference.model_path.empty() || config.source.source.empty()) {
    print_usage(out, argv[0]);
    result.exit_code = 1;
    return result;
  }

  result.should_run = true;
  result.exit_code = 0;
  return result;
}

// Production overload: real console streams.

CliResult parse_cli(int argc, char** argv) {
  return parse_cli(argc, argv, std::cout, std::cerr);
}

}  // namespace kv260::stream
