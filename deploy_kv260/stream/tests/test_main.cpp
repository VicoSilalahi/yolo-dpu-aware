#include <iostream>

#include "test_harness.hpp"

namespace kv260::stream::test {
int failures = 0;
int checks = 0;
}  // namespace kv260::stream::test

int main() {
  kv260::stream::test::run_json_tests();
  kv260::stream::test::run_letterbox_tests();
  kv260::stream::test::run_tracker_tests();
  kv260::stream::test::run_cli_tests();
  kv260::stream::test::run_decoder_tests();

  using namespace kv260::stream::test;
  std::cout << checks << " checks, " << failures << " failure(s)\n";
  return failures == 0 ? 0 : 1;
}
