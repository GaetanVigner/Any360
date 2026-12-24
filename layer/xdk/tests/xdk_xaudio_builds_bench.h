// The timing part of xdk_xaudio_mix_builds_tests and xdk_xaudio_i3dl2_builds_tests (their `bench` argument): the
// native and the title's recompiled code, timed `batch` calls at a time (one untimed reset before each batch; the time
// a call is the batch's over `batch`), the two versions' runs alternating; per run the
// average, median and the batches at the 10% and 1% lows (the slowest tenth and hundredth), the process's processor
// share over the run (untimed resets included), and the host heap's bytes and allocations a call. Each run is capped in calls and the whole
// bench stops after 60 s of wall clock (it says so).
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <sys/resource.h>
#endif

#include "xdk_bench.h"

namespace xaudio_builds_bench {

inline double ProcessSeconds() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  const auto seconds = [](FILETIME t) { return double((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 1e-7; };
  return seconds(kernel) + seconds(user);
#else
  rusage u;
  getrusage(RUSAGE_SELF, &u);
  return double(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + 1e-6 * double(u.ru_utime.tv_usec + u.ru_stime.tv_usec);
#endif
}

struct Stats {
  double average = 0, median = 0, low10 = 0, low1 = 0, cpu = 0;
};

inline Stats Summary(std::vector<double> ns, double cpu) {
  std::sort(ns.begin(), ns.end());
  double sum = 0;
  for (double v : ns) sum += v;
  const auto at = [&](double share) { return ns[std::min(ns.size() - 1, size_t(share * double(ns.size())))]; };
  return {sum / double(ns.size()), at(0.5), at(0.9), at(0.99), cpu};
}

// `calls` timed batches of `batch` calls of `call` (one argument: the call's index), `reset` run untimed before each
// batch.
template <class Reset, class Call>
Stats Timed(int calls, Reset&& reset, Call&& call, int batch = 1) {
  std::vector<double> ns(static_cast<size_t>(calls));
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  const double cpu0 = ProcessSeconds();
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < calls; ++i) {
    reset(i);
    const auto a = std::chrono::steady_clock::now();
    for (int k = 0; k < batch; ++k) call(i * batch + k);
    ns[size_t(i)] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count() / batch;
  }
  const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
  xdk_bench::Allocated& al = xdk_bench::g_allocated;
  al.calls += uint64_t(calls) * uint64_t(batch), al.bytes += spent.bytes, al.count += spent.count;
  al.max_bytes_a_call = std::max(al.max_bytes_a_call, double(spent.bytes) / (double(calls) * batch));
  return Summary(std::move(ns), 100.0 * (ProcessSeconds() - cpu0) / wall);
}

// `runs` runs of each version, alternating; prints the table and the index's row ("<function> (<title>)").
template <class Reset, class Native, class Original>
int Bench(const char* function, const char* title, int runs, int calls, Reset&& reset, Native&& native,
          Original&& original, int batch = 1) {
  const auto start = std::chrono::steady_clock::now();
  std::printf("ns a call (%s, %s) |  average   median  10%% low   1%% low |  CPU%%\n", function, title);
  double best_native = 1e30, best_original = 1e30;
  for (int r = 0; r < runs; ++r) {
    if (std::chrono::steady_clock::now() - start > std::chrono::seconds(60)) {
      std::printf("stopped after 60 s, %d runs\n", r);
      break;
    }
    const Stats n = Timed(calls, reset, native, batch);
    const Stats o = Timed(calls, reset, original, batch);
    std::printf("run %d native      | %8.0f %8.0f %8.0f %8.0f | %5.1f\n", r + 1, n.average, n.median, n.low10, n.low1,
                n.cpu);
    std::printf("run %d recompiled  | %8.0f %8.0f %8.0f %8.0f | %5.1f   (%.2fx on the median)\n", r + 1, o.average,
                o.median, o.low10, o.low1, o.cpu, o.median / n.median);
    best_native = std::min(best_native, n.median);
    best_original = std::min(best_original, o.median);
  }
  std::printf("%s (%s), ns a call:\n", function, title);
  std::printf("       1 | %8.1f -> %8.1f (%5.2fx) |\n", best_original, best_native, best_original / best_native);
  xdk_bench::PrintAllocated(function);
  return 0;
}

}  // namespace xaudio_builds_bench
