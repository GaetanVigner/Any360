#include "any360/sys/time_base.h"

#include <cpuid.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <time.h>

#include <fstream>
#include <string>
#endif

namespace any360::sys {
namespace time_base {
namespace {

// The processor says its counter runs at one rate in every state, and has rdtscp.
bool InvariantCounter() {
#if defined(__x86_64__) || defined(_M_X64)
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (!__get_cpuid(0x80000001u, &a, &b, &c, &d) || !(d & (1u << 27))) return false;
  if (!__get_cpuid(0x80000007u, &a, &b, &c, &d)) return false;
  return d & (1u << 8);
#else
  return false;
#endif
}

}  // namespace

#if defined(_WIN32)
uint64_t HostSource::Host() {
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  return uint64_t(now.QuadPart);
}

uint64_t HostSource::HostHz() {
  static const uint64_t hz = [] {
    LARGE_INTEGER rate;
    QueryPerformanceFrequency(&rate);
    return uint64_t(rate.QuadPart);
  }();
  return hz;
}

// Windows reports 10 MHz when its performance counter is the processor's; the rate of another timer otherwise.
bool HostSource::Steady() { return HostHz() == 10'000'000 && InvariantCounter(); }
#else
uint64_t HostSource::Host() {
  timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return uint64_t(now.tv_sec) * 1'000'000'000u + uint64_t(now.tv_nsec);
}

uint64_t HostSource::HostHz() { return 1'000'000'000; }

// The kernel keeps its clock on the processor's counter only while it finds the cores' counters agree.
bool HostSource::Steady() {
  std::ifstream file("/sys/devices/system/clocksource/clocksource0/current_clocksource");
  std::string name;
  return file >> name && name == "tsc" && InvariantCounter();
}
#endif

}  // namespace time_base

namespace {
TimeBaseClock<time_base::HostSource>& Clock() {
  static TimeBaseClock<time_base::HostSource> clock;
  return clock;
}
constinit uint64_t g_rate = kTimeBaseHz;
[[maybe_unused]] const bool g_started = (Clock(), true);
}  // namespace

uint64_t TimeBase() { return Clock().Read(); }

uint64_t TimeBaseHz() { return g_rate; }

bool SetTimeBaseHz(uint64_t rate) {
  if ((rate != kTimeBaseHz && rate != kTimeBaseHzInTitles) || !Clock().SetRate(rate)) return false;
  g_rate = rate;
  return true;
}

bool TimeBaseFromProcessor() {
  TimeBase();
  return Clock().FromProcessor();
}

}  // namespace any360::sys
