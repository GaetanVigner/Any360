// The time of the translated branches, traps, mfmsr and mftb in three forms (tools/flow_bench.py), built for x86-64-v3:
// ReXGlue's statements, Any360's translation and, where there is one, x86-64 written by hand. Each instruction is a
// function of its own, called through a pointer; ns = its time less that of a function holding only the fall-through
// mark, called the same way with the same context set before each call. The forms are interleaved; the median of the
// runs' differences and the lowest. The driver draws one pseudo-random word a call and sets the condition from it, the
// same instructions whether the branch is never, always or at random taken.
//
// What the instructions call:
// - mftb: ReXGlue's is the reference runtime's rex::chrono::Clock::QueryGuestTickCount, the real function. Any360's is
//   any360::sys::TimeBase() on the runtime's clock, adopted as the Any360 host does by default; the host's override of
//   QueryGuestTickCount (one more call and a test of the check flag) is not linked. "mftb (processor)" reads a
//   TimeBaseClock on the processor's counter. Hand: rdtsc times a fixed fraction, without the clock's segments, so a
//   floor only.
// - mfmsr: ReXGlue takes the runtime's global lock (rex::thread::global_critical_region, real) and read a lock count
//   declared here as the title's generated header declares it. Any360 reads the context's msr, no lock; its
//   "mfmsr (reservation)" row is without the fence. Hand: a locked no-op and the count, which does not wait for a
//   holder, so a floor only. Timed with no other thread. The value the console gives in MSR's other bits: unknown.
// - traps: ppc_trap is a stand-in that counts a conditional trap taken; of the conditional traps only the path where
//   the trap is not taken is timed. "twi" (31, r0, imm) always traps: its time is the call into the stand-in.
// - bctr, bctrl, blrl, bnectr: the indirect call is a stand-in (cpu_dispatch_bench times the dispatch itself).
// - jumps to a label and returns ("b", "blr") compile to the host's own control flow.
//
//   cpu_flow_bench [runs] [processor mask] [row name ...]
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <x86intrin.h>

#include <rex/chrono/clock.h>
#include <rex/ppc/context.h>
#include <rex/thread/mutex.h>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/time_base.h"
#include "any360/xdk/ppc_status.h"

namespace {

constexpr long kCalls = 100'000;
constexpr double kCapSeconds = 240;  // rows not reached by then are reported as not measured

uint64_t g_trap_hits = 0;
uint64_t g_tsc_scale = 0;  // time base ticks a cycle, a 64-bit fraction
any360::sys::TimeBaseClock<any360::sys::time_base::HostSource>* g_counter_clock = nullptr;

inline std::atomic<int32_t>& ppc_global_lock_count_() {
  static std::atomic<int32_t> count{0};
  return count;
}

[[gnu::noinline, gnu::cold]] void TrapTaken(uint16_t type) {
  __asm__ volatile("");
  if (type == 0) ++g_trap_hits;  // a conditional trap; a type is twi 31's service code
}
inline void ppc_trap(PPCContext&, uint8_t*, uint16_t type) { TrapTaken(type); }

[[gnu::noinline]] void IndirectTarget(PPCContext&, uint8_t*, uint32_t) { __asm__ volatile(""); }
void (*volatile g_indirect)(PPCContext&, uint8_t*, uint32_t) = &IndirectTarget;

inline uint64_t TscTicks() { return any360::sys::time_base::MultiplyHigh(__rdtsc(), g_tsc_scale); }
inline uint64_t CounterTimeBase() { return g_counter_clock->Read(); }

}  // namespace

// The runtime's macros, as the title's generated header defines them (ReXGlue, templates/codegen/pch_h.inja).
#define REX_QUERY_TIMEBASE() rex::chrono::Clock::QueryGuestTickCount()
#define REX_CHECK_GLOBAL_LOCK()                                        \
  ([&]() -> uint64_t {                                                 \
    auto lock_ = rex::thread::global_critical_region::AcquireDirect(); \
    return ppc_global_lock_count_().load() ? 0 : 0x8000;               \
  }())
#define REX_CALL_INDIRECT_FUNC(x) g_indirect(ctx, base, uint32_t(x))

// Any360's hooks: those any360/cpu/rexglue_bind.h gives a title, but the time base, which is the layer's own.
#define ANY360_CPU_CHECK_GLOBAL_LOCK() REX_CHECK_GLOBAL_LOCK()
#define ANY360_CPU_GLOBAL_LOCK_STATE() uint64_t(ppc_global_lock_count_().load() ? 0 : 0x8000)
#define ANY360_CPU_QUERY_TIMEBASE() any360::sys::TimeBase()
#define ANY360_CPU_TRAP(ctx, base, type) ppc_trap(ctx, base, type)
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) g_indirect(ctx, base, uint32_t(target))

// r3 marks the path a call took: 0 a return inside the statements, 1 the fall-through, 2 a label's block.
#define ANY360_FALL __asm__ volatile("movq $1, %0 # fall" : "=m"(ctx.r3.u64))
#define ANY360_TAKEN(label) __asm__ volatile("movq $2, %0 # " label : "=m"(ctx.r3.u64))

namespace {

using Run = void (*)(PPCContext& __restrict, uint8_t*);

enum class Modes { single, conditional, trap, table };
enum class Expect { bit, all, none };  // the calls that leave by the fall-through

// The bit a call draws is (random & keep) | force.
struct Mode {
  const char* name;
  uint32_t keep, force;
};

struct Counts {
  long fell = 0, clear_bits = 0;
};

using Sampler = double (*)(Run, Mode, long, Counts&);

struct Forms {
  Run rexglue, any360, hand;
};

struct Row {
  const char* name;
  Sampler sample;
  Forms forms;
  Modes modes;
  Expect expect;
};

alignas(64) PPCContext g_ctx;
alignas(64) uint8_t g_memory[64];

[[gnu::noinline]] void Baseline(PPCContext& __restrict ctx, uint8_t*) { ANY360_FALL; }

[[gnu::noinline]] void sub_82000010(PPCContext& __restrict ctx, uint8_t*) { ANY360_TAKEN("callee"); }
[[gnu::noinline]] void sub_00000010(PPCContext& __restrict ctx, uint8_t*) { ANY360_TAKEN("absolute"); }

// ns a call. The pointer is read through a volatile, so every form is called the same way.
template <auto Drive>
double Sample(Run run, Mode mode, long calls, Counts& counts) {
  Run volatile target = run;
  const Run fn = target;
  uint32_t state = 0x9E3779B9u;
  long fell = 0, clear_bits = 0;
  const auto start = std::chrono::steady_clock::now();
  for (long i = 0; i < calls; ++i) {
    state ^= state << 13, state ^= state >> 17, state ^= state << 5;
    const uint32_t bit = (state & mode.keep) | mode.force;
    Drive(g_ctx, bit, state);
    g_ctx.r3.u64 = 0;
    fn(g_ctx, g_memory);
    fell += g_ctx.r3.u64 == 1;
    clear_bits += bit ^ 1u;
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  counts = {fell, clear_bits};
  return ns / double(calls);
}

}  // namespace

#include "cpu_flow_forms.h"

namespace {

std::vector<Mode> ModesOf(Modes modes) {
  switch (modes) {
    case Modes::conditional:
      return {{"never taken", 0, 0}, {"always taken", 0, 1}, {"random", 1, 0}};
    case Modes::trap:
      return {{"not taken", 0, 0}};
    case Modes::table:
      return {{"case 0", 0, 0}, {"random case", 0, 1}};
    default:
      return {{"-", 0, 0}};
  }
}

double Median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

bool Wanted(const Row& row, int argc, char** argv) {
  if (argc <= 3) return true;
  for (int a = 3; a < argc; ++a)
    if (std::string(argv[a]) == row.name) return true;
  return false;
}

// Time base ticks a cycle of the processor's counter, over 20 ms of the host's clock.
uint64_t TscScale() {
  const auto t0 = std::chrono::steady_clock::now();
  const uint64_t c0 = __rdtsc();
  while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(20)) {
  }
  const uint64_t cycles = __rdtsc() - c0;
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
  return any360::sys::time_base::Fraction(uint64_t(ns * double(any360::sys::kTimeBaseHz) / 1e9), cycles);
}

}  // namespace

int main(int argc, char** argv) {
  const auto started = std::chrono::steady_clock::now();
  const int runs = argc > 1 ? std::max(1, std::atoi(argv[1])) : 15;
  const uint64_t mask = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0x100;
  SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(mask & (~mask + 1)));
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

  rex::chrono::Clock::set_guest_tick_frequency(any360::sys::kTimeBaseHz);
  const auto [numerator, denominator] = rex::chrono::Clock::guest_tick_ratio();
  const auto adopted =
      any360::sys::AdoptGuestClock(&rex::chrono::Clock::QueryGuestTickCount, numerator, denominator);
  static any360::sys::TimeBaseClock<any360::sys::time_base::HostSource> counter_clock;
  g_counter_clock = &counter_clock;
  counter_clock.Read();
  g_tsc_scale = TscScale();

  using Adopted = any360::sys::TimeBaseClock<any360::sys::time_base::HostSource>::Adopted;
  std::printf("cpu_flow_bench: ns an instruction over a marked empty function, x86-64-v3, %d interleaved runs of %ld "
              "calls; median (lowest)\n",
              runs, kCalls);
  std::printf("cpu_flow_bench: Any360's time base: %s; the clock of mftb (processor) %s the processor's counter\n",
              adopted == Adopted::kComputed ? "computed as the runtime's clock counts"
              : adopted == Adopted::kCalled ? "calls the runtime's clock"
                                            : "not adopted (read before the start)",
              counter_clock.FromProcessor() ? "reads" : "does NOT read");
  std::printf("  %-20s %-12s | %8s | %16s | %16s | %16s | %s\n", "instruction", "branch", "empty", "ReXGlue", "Any360",
              "hand", "bytes / allocations a call: ReXGlue, Any360, hand");

  int failures = 0, unmeasured = 0;
  for (const Row& row : kTable) {
    if (!Wanted(row, argc, argv)) continue;
    const Run forms[3] = {row.forms.rexglue, row.forms.any360, row.forms.hand};
    double fixed[3] = {}, random[3] = {};  // the mean of the two predictable medians and the random one, a form
    for (const Mode& mode : ModesOf(row.modes)) {
      std::vector<double> empty, over[3];
      any360::sys::AllocCounts spent[3] = {};
      bool wrong[3] = {};
      for (int r = 0; r < runs; ++r) {
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() > kCapSeconds) break;
        Counts counts;
        row.sample(&Baseline, mode, 2000, counts);
        double base = 1e30;
        for (int again = 0; again < 5; ++again) base = std::min(base, row.sample(&Baseline, mode, kCalls, counts));
        empty.push_back(base);
        for (int k = 0; k < 3; ++k) {
          if (!forms[k]) continue;
          row.sample(forms[k], mode, 2000, counts);
          const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
          double best = 1e30;
          for (int again = 0; again < 5; ++again) best = std::min(best, row.sample(forms[k], mode, kCalls, counts));
          over[k].push_back(best - base);
          const any360::sys::AllocCounts used = any360::sys::ThreadAllocations() - before;
          spent[k].bytes += used.bytes, spent[k].count += used.count;
          const long expected = row.expect == Expect::bit ? counts.clear_bits : row.expect == Expect::all ? kCalls : 0;
          wrong[k] |= counts.fell != expected;
        }
      }
      if (int(empty.size()) < runs) {
        std::printf("  %-20s %-12s | not measured: time cap\n", row.name, mode.name);
        ++unmeasured;
        continue;
      }
      char text[3][32], memory[3][48];
      for (int k = 0; k < 3; ++k) {
        std::snprintf(text[k], sizeof text[k], "-");
        std::snprintf(memory[k], sizeof memory[k], "-");
        if (over[k].empty()) continue;
        const double median = Median(over[k]);
        const bool is_random = std::string(mode.name) == "random";
        if (is_random) random[k] = median;
        else fixed[k] += median / 2;
        const double low = *std::min_element(over[k].begin(), over[k].end());
        std::snprintf(text[k], sizeof text[k], "%.3f (%.3f)", median, low);
        const double calls = 5.0 * double(runs) * double(kCalls);
        std::snprintf(memory[k], sizeof memory[k], "%.3g / %.3g", double(spent[k].bytes) / calls,
                      double(spent[k].count) / calls);
      }
      std::printf("  %-20s %-12s | %8.3f | %16s | %16s | %16s | %s, %s, %s\n", row.name, mode.name, Median(empty),
                  text[0], text[1], text[2], memory[0], memory[1], memory[2]);
      for (int k = 0; k < 3; ++k) {
        if (!wrong[k]) continue;
        std::printf("FAILED %s, %s, form %d: the paths taken are not the drawn condition's\n", row.name, mode.name, k);
        ++failures;
      }
      std::fflush(stdout);
    }
    if (row.modes != Modes::conditional) continue;
    for (int k = 0; k < 3; ++k) {
      if (forms[k] && random[k] != 0 && random[k] - fixed[k] < 0.5) {
        std::printf("SUSPECT %s, form %d: a random condition costs less than 0.5 ns over a predictable one; check the "
                    "branch is in the code\n",
                    row.name, k);
      }
    }
  }
  if (g_trap_hits) {
    std::printf("FAILED %llu traps taken\n", static_cast<unsigned long long>(g_trap_hits));
    ++failures;
  }
  std::printf("cpu_flow_bench: %s, %d lines not measured\n", failures ? "FAILED" : "every path as drawn", unmeasured);
  return failures ? 1 : unmeasured ? 2 : 0;
}
