#include <cstdio>
#include <x86intrin.h>
#include "any360/sys/time_base.h"

using namespace any360::sys;
struct Unordered : time_base::HostSource {
  static uint64_t Cycles() { return __rdtsc(); }
};

template <class F>
void Time(const char* name, F&& f) {
  double best = 1e9;
  uint64_t sink = 0;
  for (int run = 0; run < 15; ++run) {
    unsigned p;
    const uint64_t c0 = __rdtscp(&p), h0 = time_base::HostSource::Host();
    for (int i = 0; i < 1000000; ++i) {
      sink += f();
      asm volatile("" : "+r"(sink));
    }
    const double ns = double(time_base::HostSource::Host() - h0) * 1e9 / double(time_base::HostSource::HostHz()) / 1e6;
    if (ns < best) best = ns;
    (void)c0;
  }
  std::printf("%-28s %7.3f ns (lowest of 15)\n", name, best);
}

int main() {
  static TimeBaseClock<time_base::HostSource> host({}, kTimeBaseHz, false), ordered;
  static TimeBaseClock<Unordered> unordered;
  host.Read(), ordered.Read(), unordered.Read();
  Time("empty", [] { return uint64_t(1); });
  Time("rdtsc", [] { return uint64_t(__rdtsc()); });
  Time("rdtscp", [] { unsigned p; return uint64_t(__rdtscp(&p)); });
  Time("lfence; rdtsc", [] { _mm_lfence(); return uint64_t(__rdtsc()); });
  Time("clock, host's (QPC)", [&] { return host.Read(); });
  Time("clock, counter, rdtscp", [&] { return ordered.Read(); });
  Time("clock, counter, rdtsc", [&] { return unordered.Read(); });
  Time("TimeBase()", [] { return TimeBase(); });
  std::printf("counter used: %d\n", ordered.FromProcessor());
}
