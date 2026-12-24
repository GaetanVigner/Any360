// any360::sys::KeepTimerResolution: with the process's only window minimized, a 1 ms sleep takes about 1-2 ms after
// it, not the 15.6 ms default period Windows falls back to for a minimized window's process.
// Run: sys_timer_resolution_tests
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "any360/sys/timer_resolution.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

void Pump() {
  MSG m;
  while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

double MeanSleepMs() {
  constexpr int kSleeps = 40;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kSleeps; ++i) {
    Pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / kSleeps;
}

}  // namespace

int main() {
  const std::string done = any360::sys::KeepTimerResolution();
  std::printf("sys_timer_resolution_tests: %s\n", done.c_str());
  HWND window = CreateWindowExW(0, L"STATIC", L"sys_timer_resolution_tests", WS_OVERLAPPEDWINDOW, 0, 0, 160, 80,
                                nullptr, nullptr, nullptr, nullptr);
  if (!window) {
    std::printf("FAILED: no window\n");
    return 1;
  }
  ShowWindow(window, SW_SHOWMINNOACTIVE);
  for (int i = 0; i < 100; ++i) {
    Pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  const double ms = MeanSleepMs();
  DestroyWindow(window);
  std::printf("sys_timer_resolution_tests: minimized, a 1 ms sleep takes %.2f ms\n", ms);
  int failures = 0;
  if (done.find("kept while minimized") == std::string::npos) {
    std::printf("FAILED: the opt-out was refused\n");
    ++failures;
  }
  if (ms > 6.0) {
    std::printf("FAILED: a 1 ms sleep takes %.2f ms while minimized (at most 6)\n", ms);
    ++failures;
  }
  std::printf("sys_timer_resolution_tests: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
#else
int main() {
  std::printf("sys_timer_resolution_tests: %s\n", any360::sys::KeepTimerResolution().c_str());
  return 0;
}
#endif
