#pragma once

#include <iosfwd>

#include "kv260/stream/config.hpp"

namespace kv260::stream {

// -----------------------------------------------------------------------------
// Command-line parser
// -----------------------------------------------------------------------------
// parse_cli() turns argv into a CliResult. Contract:
//   should_run == true  -> main() should call StreamApp::run() and use exit 0
//   should_run == false -> do not run; return `exit_code` as the process status
//   exit_code 0         -> clean exit (help printed)
//   exit_code 1         -> usage error / unknown argument / missing required arg
struct CliResult {
  bool should_run = false;
  int exit_code = 0;
  StreamConfig config;
};

void print_usage(std::ostream& out, const char* prog);

// Convenience overload writing to std::cout / std::cerr.
CliResult parse_cli(int argc, char** argv);
// Testable overload with injectable output streams.
CliResult parse_cli(int argc, char** argv, std::ostream& out, std::ostream& err);

}  // namespace kv260::stream
