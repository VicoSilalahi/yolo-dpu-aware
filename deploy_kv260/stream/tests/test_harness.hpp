#pragma once

// Minimal test harness (no gtest).

#include <iostream>

namespace kv260::stream::test {

extern int failures;
extern int checks;

inline void check(bool ok, const char* expr, const char* file, int line) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << file << ":" << line << ": CHECK failed: " << expr << "\n";
  }
}

template <typename A, typename B>
void check_eq(const A& a, const B& b, const char* expr, const char* file,
              int line) {
  ++checks;
  if (!(a == b)) {
    ++failures;
    std::cerr << file << ":" << line << ": CHECK_EQ failed: " << expr << " ("
              << a << " != " << b << ")\n";
  }
}

void run_json_tests();
void run_letterbox_tests();
void run_tracker_tests();
void run_cli_tests();
void run_decoder_tests();

}  // namespace kv260::stream::test

#define CHECK(cond) \
  ::kv260::stream::test::check((cond), #cond, __FILE__, __LINE__)
#define CHECK_EQ(a, b) \
  ::kv260::stream::test::check_eq((a), (b), #a " == " #b, __FILE__, __LINE__)
