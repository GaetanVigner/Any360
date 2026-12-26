#include "any360/sys/time_base.h"
#include "any360/sys/time_base_check.h"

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
constinit bool g_processor_asked = false;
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
  static TimeBaseClock<time_base::HostSource> clock({}, kTimeBaseHz, false);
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

bool UseProcessorTimeBase() {
  if (!Clock().SetProcessor(true)) return false;
  time_base::g_processor_asked = true;
  return true;
}

TimeBaseClock<time_base::HostSource>::Adopted AdoptGuestClock(uint64_t (*clock)(), uint64_t numerator, uint64_t denominator) {
  return Clock().Adopt(clock, numerator, denominator);
}

namespace {
// The counter's clock compared with the host's: the title's own where it reads the counter, else one beside it.
TimeBaseCheck<time_base::HostSource>& Check() {
  static TimeBaseClock<time_base::HostSource> beside({}, g_rate, true);
  static TimeBaseCheck<time_base::HostSource> check(ProcessorTimeBaseAsked() ? Clock() : beside);
  return check;
}
}  // namespace

bool StartTimeBaseCheck() { return Check().Start(); }

uint64_t CheckedTimeBase() {
  thread_local uint32_t reads = 0;
  const bool sampled = ++reads % kTimeBaseCheckEvery == 0;
  if (!sampled) return TimeBase();
  if (ProcessorTimeBaseAsked()) return Check().Sample();
  Check().Sample();
  return Check().Title([] { return TimeBase(); });
}

TimeBaseChecked TimeBaseCheckResult() { return Check().Result(); }

bool TimeBaseFromProcessor() {
  TimeBase();
  return Clock().FromProcessor();
}

}  // namespace any360::sys
