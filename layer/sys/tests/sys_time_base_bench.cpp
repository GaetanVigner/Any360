// The guest's time base (any360/sys/time_base.h) against what it is made of: nanoseconds a read, the fastest of the
// runs, the empty loop taken out. "host's clock scaled" is the read where the processor's counter is not trusted.
// Run: sys_time_base_bench [runs]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/time_base.h"

using namespace any360::sys;

namespace {

int g_runs = 21;
double g_floor = 0;

template <typename F>
double Time(const char* name, F&& f) {
  constexpr uint32_t kReads = 500'000;
  double best = 1e30;
  uint64_t bytes = 0, count = 0;
  for (int r = 0; r < g_runs; ++r) {
    const auto before = ThreadAllocations();
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < kReads; ++i) {
      const uint64_t v = f();
      asm volatile("" : : "r"(v));
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    const auto spent = ThreadAllocations() - before;
    bytes += spent.bytes, count += spent.count;
    best = std::min(best, ns / kReads);
  }
  std::printf("  %-44s | %7.2f ns | %llu bytes, %llu allocations\n", name, best - g_floor, (unsigned long long)bytes,
              (unsigned long long)count);
  return best;
}

struct Untrusted : time_base::HostSource {
  static bool Steady() { return false; }
};

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) g_runs = std::max(1, std::atoi(argv[1]));
  TimeBase();
  std::printf("sys_time_base_bench: %d runs, from the %s\n", g_runs,
              TimeBaseFromProcessor() ? "processor's counter" : "host's clock");
  g_floor = Time("empty loop", [] { return uint64_t(1); });
  Time("TimeBase()", [] { return TimeBase(); });
  Time("the counter alone, after the loads before it", [] { return time_base::HostSource::Cycles(); });
#if defined(__x86_64__) || defined(_M_X64)
  Time("the counter alone, in any order", [] { return uint64_t(__rdtsc()); });
#endif
  Time("the host's clock", [] { return time_base::HostSource::Host(); });
  static TimeBaseClock<Untrusted> untrusted;
  Time("the host's clock scaled", [] { return untrusted.Read(); });
  return 0;
}
