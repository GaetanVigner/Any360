// How long a thread waits for the process-wide recursive lock while other threads run the instruction cases' atomic add
// (isa_cases.txt: lockfree_add), with mfmsr / mtmsrd under that lock (ppc_translate.py --keep-global-lock --rexglue-rules) and with
// Any360's translation, which runs a section holding only a reservation without it. A taker thread locks it at a
// steady pace and times each wait; some loopers yield between sections, as a guest spin does.
//
//   cpu_global_lock_wait_tests [seconds a case] [affinity mask, hex]
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

#include "any360/xdk/ppc_model.h"
#include "cpu_space.h"

namespace bench {

inline std::recursive_mutex g_global;
inline std::atomic<int32_t> g_count{0};
inline thread_local uint64_t t_locks = 0;

inline uint64_t CheckGlobalLock() {
  ++t_locks;
  std::lock_guard<std::recursive_mutex> hold(g_global);
  return g_count.load() ? 0 : 0x8000;
}
inline void EnterGlobalLock() {
  ++t_locks;
  g_global.lock();
  g_count.fetch_add(1);
}
inline void LeaveGlobalLock() {
  g_count.fetch_sub(1);
  g_global.unlock();
}
inline uint64_t GlobalLockState() { return g_count.load() ? 0 : 0x8000; }

}  // namespace bench

#define ANY360_CPU_CHECK_GLOBAL_LOCK() ::bench::CheckGlobalLock()
#define ANY360_CPU_ENTER_GLOBAL_LOCK() ::bench::EnterGlobalLock()
#define ANY360_CPU_LEAVE_GLOBAL_LOCK() ::bench::LeaveGlobalLock()
#define ANY360_CPU_GLOBAL_LOCK_STATE() ::bench::GlobalLockState()
#define ANY360_CPU_QUERY_TIMEBASE() 0ull
#define ANY360_CPU_TRAP(ctx, base, type) ((void)0)
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) ((void)0)
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) ((void)0)
#define ANY360_CPU_MM_LOAD8(base, address) ::any360::xdk::ppc_model::Load8(base, address)
#define ANY360_CPU_MM_LOAD16(base, address) ::any360::xdk::ppc_model::Load16(base, address)
#define ANY360_CPU_MM_LOAD32(base, address) ::any360::xdk::ppc_model::Load32(base, address)
#define ANY360_CPU_MM_LOAD64(base, address) ::any360::xdk::ppc_model::Load64(base, address)
#define ANY360_CPU_MM_STORE8(base, address, value) ::any360::xdk::ppc_model::Store8(base, address, value)
#define ANY360_CPU_MM_STORE16(base, address, value) ::any360::xdk::ppc_model::Store16(base, address, value)
#define ANY360_CPU_MM_STORE32(base, address, value) ::any360::xdk::ppc_model::Store32(base, address, value)
#define ANY360_CPU_MM_STORE64(base, address, value) ::any360::xdk::ppc_model::Store64(base, address, value)
#define ANY360_CPU_SETJMP(buffer) 0
#define ANY360_CPU_LONGJMP(ctx, base, buffer, value) std::abort()

#include "cpu_isa_cases.h"
#include "cpu_lock_wait_rexglue.h"

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
using any360::xdk::ppc_model::Load64;
using any360::xdk::ppc_model::Store64;
using Section = void (*)(Ctx&, const Memory&);
using Clock = std::chrono::steady_clock;

namespace {

constexpr uint32_t kWord = any360::cpu::test::kWindow + 0x100;
constexpr auto kPace = std::chrono::microseconds(250);

struct Result {
  uint64_t takes = 0, over_1ms = 0, over_100ms = 0, sections = 0, looper_locks = 0;
  double longest_ms = 0;
  bool counted = false;
};

Result Run(Section section, const Memory& memory, int loopers, int yielding, double seconds) {
  Store64(memory, kWord, 0);
  std::atomic<bool> done{false};
  std::atomic<uint64_t> sections{0}, locks{0};
  std::vector<std::thread> pool;
  for (int t = 0; t < loopers; ++t) {
    pool.emplace_back([&, t] {
      Ctx ctx;
      ctx.r4.u64 = kWord;
      ctx.r13.u64 = any360::cpu::test::kWindow;
      uint64_t ran = 0;
      while (!done.load(std::memory_order_relaxed)) {
        section(ctx, memory);
        ++ran;
        if (t < yielding) std::this_thread::yield();
      }
      sections += ran;
      locks += bench::t_locks;
    });
  }
  Result r;
  const auto end = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
  while (Clock::now() < end) {
    const auto asked = Clock::now();
    bench::EnterGlobalLock();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - asked).count();
    bench::LeaveGlobalLock();
    ++r.takes;
    r.longest_ms = std::max(r.longest_ms, ms);
    r.over_1ms += ms > 1;
    r.over_100ms += ms > 100;
    const auto next = Clock::now() + kPace;
    while (Clock::now() < next) std::this_thread::yield();
  }
  done = true;
  for (std::thread& t : pool) t.join();
  r.sections = sections;
  r.looper_locks = locks;
  r.counted = uint32_t(Load64(memory, kWord) >> 32) == uint32_t(sections.load());
  return r;
}

}  // namespace

int main(int argc, char** argv) {
  const double seconds = argc > 1 ? std::stod(argv[1]) : 0.5;
#ifdef _WIN32
  if (argc > 2) SetProcessAffinityMask(GetCurrentProcess(), DWORD_PTR(std::stoull(argv[2], nullptr, 16)));
#endif
  any360::cpu::test::Space space(3);
  const Memory memory{space.base()};
  space.Page(kWord / any360::cpu::test::kPage);
  int failures = 0;
  std::printf("%-8s %7s %8s | %9s %10s %7s %9s | %12s %14s\n", "form", "loopers", "yielding", "takes", "longest ms",
              ">1 ms", ">100 ms", "sections/s", "looper locks");
  const struct {
    int loopers, yielding;
  } cases[] = {{3, 0}, {6, 0}, {6, 2}, {12, 4}};
  for (const auto& c : cases) {
    for (const bool locked : {true, false}) {
      const Section section = locked ? &any360::cpu::translated::isa_locked::lockfree_add
                                     : &any360::cpu::translated::isa::lockfree_add;
      const Result r = Run(section, memory, c.loopers, c.yielding, seconds);
      std::printf("%-8s %7d %8d | %9llu %10.2f %7llu %9llu | %12.0f %14llu\n", locked ? "locked" : "Any360", c.loopers,
                  c.yielding, (unsigned long long)r.takes, r.longest_ms, (unsigned long long)r.over_1ms,
                  (unsigned long long)r.over_100ms, double(r.sections) / seconds, (unsigned long long)r.looper_locks);
      std::fflush(stdout);
      if (!r.counted) std::printf("FAILED: the word does not count every section\n"), ++failures;
      if (!locked && r.looper_locks) std::printf("FAILED: a reservation section took the global lock\n"), ++failures;
    }
  }
  std::printf("cpu_global_lock_wait_tests: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
