#include "test_harness.hpp"

#include <sstream>
#include <string>
#include <vector>

#include "app/cli.hpp"
#include "kv260/stream/config.hpp"

namespace kv260::stream::test {
namespace {

CliResult parse(std::vector<std::string> args, std::ostringstream& out,
                std::ostringstream& err) {
  std::vector<char*> argv;
  argv.reserve(args.size());
  for (auto& s : args) argv.push_back(s.data());
  return parse_cli(static_cast<int>(argv.size()), argv.data(), out, err);
}

void parses_all_flags() {
  std::ostringstream out;
  std::ostringstream err;
  auto r = parse({"prog",
                  "model.xmodel",
                  "--source",
                  "cam.mp4",
                  "--conf",
                  "0.5",
                  "--iou",
                  "0.6",
                  "--track",
                  "--report-interval",
                  "2.5",
                  "--no-json",
                  "--zmq-pub",
                  "tcp://*:5555",
                  "--export-masks",
                  "--save-snapshots",
                  "snaps",
                  "--stream-udp",
                  "127.0.0.1:5000",
                  "--stream-scale",
                  "0.25",
                  "--stream-fps",
                  "5",
                  "--save-video",
                  "out.mp4"},
                 out, err);

  CHECK(r.should_run);
  CHECK_EQ(r.exit_code, 0);
  CHECK_EQ(r.config.inference.model_path, std::string("model.xmodel"));
  CHECK_EQ(r.config.source.source, std::string("cam.mp4"));
  CHECK(r.config.inference.conf_thresh == 0.5f);
  CHECK(r.config.inference.iou_thresh == 0.6f);
  CHECK(r.config.tracker.enabled);
  CHECK(r.config.report_interval_s == 2.5);
  CHECK(!r.config.output.json_out);
  CHECK_EQ(r.config.output.zmq_endpoint, std::string("tcp://*:5555"));
  CHECK(r.config.output.export_masks);
  CHECK_EQ(r.config.artifacts.save_snapshots, std::string("snaps"));
  CHECK_EQ(r.config.artifacts.stream_udp, std::string("127.0.0.1:5000"));
  CHECK(r.config.artifacts.stream_scale == 0.25f);
  CHECK_EQ(r.config.artifacts.stream_fps, 5);
  CHECK_EQ(r.config.artifacts.save_video, std::string("out.mp4"));
  CHECK(out.str().empty());
  CHECK(err.str().empty());
}

void defaults_are_preserved() {
  std::ostringstream out;
  std::ostringstream err;
  auto r = parse({"prog", "model.xmodel", "--source", "0"}, out, err);

  CHECK(r.should_run);
  CHECK(r.config.inference.conf_thresh == 0.25f);
  CHECK(r.config.inference.iou_thresh == 0.45f);
  CHECK(!r.config.tracker.enabled);
  CHECK(r.config.report_interval_s == 0.0);
  CHECK(r.config.output.json_out);
  CHECK(!r.config.output.export_masks);
  CHECK(r.config.artifacts.stream_scale == 0.5f);
  CHECK_EQ(r.config.artifacts.stream_fps, 10);
  CHECK_EQ(r.config.tracker.high_conf, 0.35f);
  CHECK_EQ(r.config.tracker.low_conf, 0.15f);
  CHECK_EQ(r.config.tracker.min_hits, 3);
  CHECK_EQ(r.config.tracker.max_age, 15);
}

void help_exits_zero() {
  std::ostringstream out;
  std::ostringstream err;
  auto r = parse({"prog", "--help"}, out, err);
  CHECK(!r.should_run);
  CHECK_EQ(r.exit_code, 0);
  CHECK(out.str().find("Usage: prog") != std::string::npos);
}

void no_args_prints_usage_and_fails() {
  std::ostringstream out;
  std::ostringstream err;
  auto r = parse({"prog"}, out, err);
  CHECK(!r.should_run);
  CHECK_EQ(r.exit_code, 1);
  CHECK(out.str().find("Usage: prog") != std::string::npos);
}

void unknown_arg_fails_with_message() {
  std::ostringstream out;
  std::ostringstream err;
  auto r = parse({"prog", "--bogus"}, out, err);
  CHECK(!r.should_run);
  CHECK_EQ(r.exit_code, 1);
  CHECK(err.str().find("Unknown argument: --bogus") != std::string::npos);
}

void missing_source_fails() {
  std::ostringstream out;
  std::ostringstream err;
  auto r = parse({"prog", "model.xmodel"}, out, err);
  CHECK(!r.should_run);
  CHECK_EQ(r.exit_code, 1);
  CHECK(out.str().find("Usage: prog") != std::string::npos);
}

}  // namespace

void run_cli_tests() {
  parses_all_flags();
  defaults_are_preserved();
  help_exits_zero();
  no_args_prints_usage_and_fails();
  unknown_arg_fails_with_message();
  missing_source_fails();
}

}  // namespace kv260::stream::test
