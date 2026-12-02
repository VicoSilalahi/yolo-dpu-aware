#include <exception>
#include <iostream>
#include <utility>

#include "app/cli.hpp"
#include "kv260/stream/stream_app.hpp"

// -----------------------------------------------------------------------------
// Entry point: thin parse -> run -> catch wrapper
// -----------------------------------------------------------------------------
// parse_cli() owns argument validation and exit codes. If it says not to run
// (help/usage/unknown arg) we return its exit_code directly. Otherwise run and
// let any runtime failure surface as a single message with exit code 1.
int main(int argc, char** argv) {
  kv260::stream::CliResult cli = kv260::stream::parse_cli(argc, argv);
  if (!cli.should_run) {
    return cli.exit_code;
  }

  try {
    // Config is moved into the app; StreamApp::run() returns 0 on clean EOF.
    kv260::stream::StreamApp app(std::move(cli.config));
    return app.run();
  } catch (const std::exception& e) {
    std::cerr << "Error: " << e.what() << "\n";
    return 1;
  }
}
