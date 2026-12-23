// sys_handoff_bench: pairs of threads handing a shared word back and forth, each waiting for its turn with zero
// delays through the PowerPC ABI a title calls them by (Any360's KeDelayExecutionThread with a zero interval, or
// NtYieldExecution), as a title's Sleep(0) / SwitchToThread hand-off does. For each variant of the pacer: the hand-off
// latency (from the store to the waiter seeing it: median, 99th percentile), the process CPU burnt (cores) and the
// part of it spent waiting (CPU less the work the threads were given).
//
//   sys_handoff_bench [mask] [seconds] [repeats]   (mask: the process's processors, hex; results kept in
//                                                   docs/perf/archive/<date>-<step>/)
#include <rex/ppc.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#include "any360/sys/exports.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "guest_memory.h"

namespace {

using Function = void (*)(PPCContext& ctx, uint8_t* base);
using Clock = std::chrono::steady_clock;

constexpr uint32_t kPcr = 0x40000000, kThread = 0x40001000, kZero = 0x40002000, kStacks = 0x40100000,
                   kStackSize = 0x10000, kHeap = 0x41000000;

uint8_t* g_base = nullptr;

void Store32(uint32_t at, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(g_base + at, &v, 4);
}

Function Native(const char* name) {
  for (unsigned i = 0; i < any360::sys::kExportCount; ++i) {
    if (!std::strcmp(any360::sys::kExports[i].name, name)) return any360::sys::kExports[i].function;
  }
  std::printf("sys_handoff_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

double ProcessCpuSeconds() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  auto s = [](const FILETIME& f) { return double((uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7; };
  return s(kernel) + s(user);
#else
  return double(std::clock()) / CLOCKS_PER_SEC;
#endif
}

struct Scenario {
  const char* name;
  bool yield;               // NtYieldExecution, else KeDelayExecutionThread(0)
  int work_min_us[2], work_max_us[2];  // each side's work before it hands the word over
  int period_us = 0, jitter_us = 0;    // side 0 hands over at this cadence, give or take the jitter, not after its work
};

struct Variant {
  const char* name;
  bool zero_delay_pacing, only_idle;
};

struct Result {
  double median_us = 0, p99_us = 0, max_us = 0, late = 0, cores = 0, wait_cores = 0, handoffs_per_s = 0;
};

void BusyFor(std::chrono::nanoseconds d) {
  const auto end = Clock::now() + d;
  while (Clock::now() < end) {
  }
}

Result Run(const Scenario& s, int pairs, double seconds) {
  struct alignas(64) Pair {
    std::atomic<uint32_t> turn{0};
    std::atomic<int64_t> stored_ns{0};
  };
  std::vector<Pair> shared(pairs);
  std::atomic<bool> stop{false};
  std::vector<std::vector<float>> latencies(2 * pairs);
  std::vector<double> work_ns(2 * pairs, 0);
  std::vector<uint64_t> handoffs(2 * pairs, 0);
  const Function wait = Native(s.yield ? "NtYieldExecution" : "KeDelayExecutionThread");
  std::vector<std::thread> threads;
  const auto began = Clock::now();
  const double cpu_before = ProcessCpuSeconds();
  for (int p = 0; p < pairs; ++p) {
    for (uint32_t side = 0; side < 2; ++side) {
      const int index = 2 * p + int(side);
      threads.emplace_back([&, p, side, index] {
        Pair& pair = shared[p];
        std::mt19937 random(uint32_t(index * 7919 + 1));
        std::uniform_int_distribution<int> work(s.work_min_us[side], s.work_max_us[side]);
        std::uniform_int_distribution<int> jitter(-s.jitter_us, s.jitter_us);
        auto frame = Clock::now();
        PPCContext ctx{};
        ctx.fpscr.InitHost();
        auto& seen = latencies[index];
        seen.reserve(size_t(seconds * 20000));
        while (!stop.load(std::memory_order_relaxed)) {
          while (pair.turn.load(std::memory_order_acquire) != side) {
            if (stop.load(std::memory_order_relaxed)) return;
            ctx.r3.u64 = 1, ctx.r4.u64 = 0, ctx.r5.u64 = kZero;
            ctx.r1.u64 = kStacks + uint32_t(index + 1) * kStackSize - 0x1000;
            ctx.r13.u64 = kPcr;
            wait(ctx, g_base);
          }
          const int64_t now = Clock::now().time_since_epoch().count();
          const int64_t stored = pair.stored_ns.load(std::memory_order_relaxed);
          if (stored && seen.size() < seen.capacity()) seen.push_back(float((now - stored) / 1e3));
          const int us = work(random);
          if (s.period_us && side == 0) {
            // A frame that is already late starts the cadence again.
            frame = std::max(frame + std::chrono::microseconds(s.period_us), Clock::now());
            const auto until = frame + std::chrono::microseconds(jitter(random)), from = Clock::now();
            while (Clock::now() < until) {
            }
            work_ns[index] += double((Clock::now() - from).count());
          } else if (us > 0) {
            BusyFor(std::chrono::microseconds(us));
            work_ns[index] += us * 1e3;
          }
          ++handoffs[index];
          pair.stored_ns.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
          pair.turn.store(side ^ 1, std::memory_order_release);
        }
      });
    }
  }
  std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
  stop = true;
  for (auto& t : threads) t.join();
  const double wall = std::chrono::duration<double>(Clock::now() - began).count();
  const double cpu = ProcessCpuSeconds() - cpu_before;
  std::vector<float> all;
  double work = 0;
  uint64_t count = 0;
  for (int i = 0; i < 2 * pairs; ++i) {
    all.insert(all.end(), latencies[i].begin(), latencies[i].end());
    work += work_ns[i] / 1e9;
    count += handoffs[i];
  }
  Result r;
  if (!all.empty()) {
    std::sort(all.begin(), all.end());
    r.median_us = all[all.size() / 2];
    r.p99_us = all[std::min(all.size() - 1, all.size() * 99 / 100)];
    r.max_us = all.back();
    r.late = 100.0 * double(all.end() - std::upper_bound(all.begin(), all.end(), 400.0f)) / double(all.size());
  }
  r.cores = cpu / wall;
  r.wait_cores = std::max(0.0, cpu - work) / wall;
  r.handoffs_per_s = double(count) / wall;
  return r;
}

}  // namespace

int main(int argc, char** argv) {
  const unsigned long long mask = argc > 1 ? std::strtoull(argv[1], nullptr, 16) : 0;
  const double seconds = argc > 2 ? std::atof(argv[2]) : 2.0;
  const int repeats = argc > 3 ? std::max(1, std::atoi(argv[3])) : 2;
#if defined(_WIN32)
  if (mask && !SetProcessAffinityMask(GetCurrentProcess(), DWORD_PTR(mask))) {
    std::printf("sys_handoff_bench: affinity 0x%llX refused\n", mask);
    return 2;
  }
  DWORD_PTR process_mask = 0, system_mask = 0;
  GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask);
  const int processors = __builtin_popcountll(process_mask);
#else
  const int processors = int(std::thread::hardware_concurrency());
#endif
  g_base = any360::test::GuestMemory::Get().base();
  std::memset(g_base + kPcr, 0, 0x3000);
  std::memset(g_base + kStacks, 0, 9 * kStackSize);
  std::memset(g_base + kHeap, 0, 0x100000);
  Store32(kPcr + 0x100, kThread);
  any360::sys::Objects().SetKernelHeap(kHeap, 0x100000);
  any360::sys::Objects().SetGuest({g_base});
  any360::sys::Objects().Reset();
  any360::sys::Threads().SetSpinPacing(true);
  any360::sys::Threads().SetIdleBackoff(true);
  any360::sys::Threads().SetYieldPacing(true);

  const Scenario scenarios[] = {
      {"ping-pong, no work (Sleep(0))", false, {0, 0}, {0, 0}},
      {"both sides 0.5-4 ms of work (Sleep(0))", false, {500, 500}, {4000, 4000}},
      {"both sides 0.5-4 ms of work (NtYieldExecution)", true, {500, 500}, {4000, 4000}},
      {"producer 4-12 ms, consumer 0.2 ms (Sleep(0))", false, {4000, 200}, {12000, 200}},
      {"frames 16.13 +- 1 ms, render 4-5 ms (Sleep(0))", false, {0, 4000}, {0, 5000}, 16129, 1000},
  };
  const Variant variants[] = {{"before (idle back-off)", false, false},
                              {"zero-delay pacing", true, false},
                              {"pacing, only when idle", true, true}};
  std::printf("sys_handoff_bench: process mask 0x%llX (%d processors), %.1f s a run, %d alternating repeats; latency "
              "= store to the waiter seeing it; CPU in cores (wait = CPU less the threads' work)\n",
              (unsigned long long)mask, processors, seconds, repeats);
  std::printf("  %-48s %5s %-26s %10s %10s %10s %7s %8s %8s %10s\n", "scenario", "pairs", "variant", "median us", "p99 us",
              "max us", ">0.4ms", "CPU", "wait CPU", "handoffs/s");
  for (const Scenario& s : scenarios) {
    for (const int pairs : {1, 2, 4}) {
      for (int r = 0; r < repeats; ++r) {
        for (int k = 0; k < 3; ++k) {
          const Variant& v = variants[(k + r) % 3];
          any360::sys::Threads().SetZeroDelayPacing(v.zero_delay_pacing, v.only_idle);
          const Result res = Run(s, pairs, seconds);
          std::printf("  %-48s %5d %-26s %10.1f %10.1f %10.1f %6.2f%% %8.2f %8.2f %10.0f\n", s.name, pairs, v.name, res.median_us,
                      res.p99_us, res.max_us, res.late, res.cores, res.wait_cores, res.handoffs_per_s);
          std::fflush(stdout);
        }
      }
    }
  }
  return 0;
}
