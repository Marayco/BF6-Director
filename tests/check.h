#pragma once

// Minimal check macro shared by the test executables. Each test is its own program with its
// own main; it prints one line per failure and a summary, and exits non-zero on any failure.

#include <cstdio>

namespace test {

inline int g_checks = 0;
inline int g_failures = 0;

inline void Record(bool ok, const char* expr, const char* file, int line) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("FAIL %s:%d  %s\n", file, line, expr);
  }
}

inline int Finish(const char* name) {
  if (g_failures == 0) {
    std::printf("PASS %s (%d checks)\n", name, g_checks);
    return 0;
  }
  std::printf("FAIL %s (%d of %d checks failed)\n", name, g_failures, g_checks);
  return 1;
}

}  // namespace test

#define CHECK(expr) ::test::Record(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
