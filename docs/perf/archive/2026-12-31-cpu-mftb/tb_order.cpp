// Message passing: a writer publishes a time read, a reader reads the publication then the time. A read earlier than the
// published one is the count going back from one thread to another.
#include <atomic>
#include <cstdio>
#include <thread>
#include <x86intrin.h>
#include "any360/sys/time_base.h"

using namespace any360::sys;
struct Unordered : time_base::HostSource {
  static uint64_t Cycles() { return __rdtsc(); }
};

std::atomic<unsigned long long> g_published{0};
std::atomic<bool> g_stop{false};

template <class F>
void Run(const char* name, F&& read) {
  g_stop = false, g_published = 0;
  std::thread writer([&] {
    while (!g_stop.load(std::memory_order_relaxed)) g_published.store(read(), std::memory_order_release);
  });
  unsigned long long back = 0, worst = 0;
  const unsigned long long seen_total = 200000000ull;
  for (unsigned long long i = 0; i < seen_total; ++i) {
    const unsigned long long before = g_published.load(std::memory_order_acquire);
    const unsigned long long now = read();
    if (now < before) ++back, worst = before - now > worst ? before - now : worst;
  }
  g_stop = true;
  writer.join();
  std::printf("%-16s back %llu of %llu, worst %llu\n", name, back, seen_total, worst);
}

int main() {
  static TimeBaseClock<time_base::HostSource> host({}, kTimeBaseHz, false), counter;
  static TimeBaseClock<Unordered> unordered;
  host.Read(), counter.Read(), unordered.Read();
  std::printf("counter used: %d %d\n", counter.FromProcessor(), unordered.FromProcessor());
  Run("clock, QPC", [] { return host.Read(); });
  Run("clock, rdtscp", [] { return counter.Read(); });
  Run("clock, rdtsc", [] { return unordered.Read(); });
  Run("rdtsc", [] { return (unsigned long long)__rdtsc(); });
  Run("rdtscp", [] { unsigned p; return (unsigned long long)__rdtscp(&p); });
  Run("lfence; rdtsc", [] { _mm_lfence(); return (unsigned long long)__rdtsc(); });
}
