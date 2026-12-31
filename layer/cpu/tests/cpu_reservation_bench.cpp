// The benchmark of reservation sections: the instruction cases' sections (isa_cases.txt: lockfree_add, an atomic add
// that retries until its stwcx. holds, and lockfree_cas_hit, a load then a compare and swap), translated as the titles'
// recompilation runs them, every mfmsr / mtmsrd under the process-wide recursive global lock (ppc_translate.py
// --keep-global-lock), against Any360's translation, which runs a section holding only a reservation without the lock.
// Several host threads run the same section on one guest word, alone and beside a thread that holds the global lock
// now and then (the runtime's other users of it). Prints ns a section, sections a second and allocations a section, and
// checks the word's final value.
//
//   cpu_reservation_bench [sections a thread]
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <x86intrin.h>

#include "any360/sys/alloc_meter.h"
#include "any360/xdk/ppc_model.h"
#include "cpu_space.h"

namespace bench {

inline std::recursive_mutex g_global;
inline std::atomic<int32_t> g_count{0};
inline thread_local int32_t t_depth = 0;

inline uint64_t CheckGlobalLock() {
  std::lock_guard<std::recursive_mutex> hold(g_global);
  return g_count.load() ? 0 : 0x8000;
}
inline void EnterGlobalLock() {
  g_global.lock();
  g_count.fetch_add(1);
  ++t_depth;
}
inline void LeaveGlobalLock() {
  --t_depth;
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
#include "cpu_reservation_locked.h"
#include "cpu_reservation_unchecked.h"

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
using any360::xdk::ppc_model::Load32;
using any360::xdk::ppc_model::Load64;
using any360::xdk::ppc_model::Store64;
using Section = void (*)(Ctx&, const Memory&);

namespace {

constexpr uint32_t kWord = any360::cpu::test::kWindow + 0x100;

struct Result {
  double ns = 0, per_second = 0, bytes = 0, allocations = 0;
  uint64_t word = 0;
};

// The bounds: the least any translation of the section can do on x86-64, written by hand. One locked compare and swap
// on the big-endian guest word after a plain load (the atomic add retries it), and the call alone.
void BoundAdd(Ctx& ctx, const Memory& memory) {
  uint32_t* word = reinterpret_cast<uint32_t*>(memory.base + ctx.r4.u32);
  uint32_t seen = __atomic_load_n(word, __ATOMIC_RELAXED);
  while (!__atomic_compare_exchange_n(word, &seen, std::byteswap(std::byteswap(seen) + 1), false, __ATOMIC_SEQ_CST,
                                      __ATOMIC_RELAXED)) {
  }
}
void BoundCas(Ctx& ctx, const Memory& memory) {
  uint64_t* word = reinterpret_cast<uint64_t*>(memory.base + ctx.r4.u32);
  uint64_t seen = __atomic_load_n(word, __ATOMIC_RELAXED);
  ctx.r3.u64 = seen;
  __atomic_compare_exchange_n(word, &seen, seen, false, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
}
[[gnu::noinline]] void Empty(Ctx&, const Memory&) { asm volatile(""); }

Result Run(Section section, const Memory& memory, int threads, uint64_t sections, bool holder) {
  Store64(memory, kWord, 0);
  std::atomic<int> ready{0};
  std::atomic<bool> go{false}, done{false};
  std::vector<std::thread> pool;
  std::vector<double> seconds(threads);
  std::vector<any360::sys::AllocCounts> spent(threads);
  for (int t = 0; t < threads; ++t) {
    pool.emplace_back([&, t] {
      Ctx ctx;
      ctx.r4.u64 = kWord;
      ctx.r13.u64 = any360::cpu::test::kWindow;
      ready.fetch_add(1);
      while (!go.load()) {
      }
      const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
      const auto start = std::chrono::steady_clock::now();
      for (uint64_t i = 0; i < sections; ++i) section(ctx, memory);
      seconds[t] = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
      spent[t] = any360::sys::ThreadAllocations() - before;
    });
  }
  std::thread other;
  if (holder) {
    other = std::thread([&] {
      while (!go.load()) {
      }
      while (!done.load()) {
        bench::EnterGlobalLock();
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(20);
        while (std::chrono::steady_clock::now() < until) {
        }
        bench::LeaveGlobalLock();
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
    });
  }
  while (ready.load() < threads) {
  }
  go.store(true);
  for (std::thread& t : pool) t.join();
  done.store(true);
  if (other.joinable()) other.join();
  Result r;
  const double longest = *std::max_element(seconds.begin(), seconds.end());
  r.ns = longest * 1e9 / double(sections);
  r.per_second = double(threads) * double(sections) / longest;
  for (const any360::sys::AllocCounts& a : spent) r.bytes += double(a.bytes), r.allocations += double(a.count);
  r.bytes /= double(threads) * double(sections);
  r.allocations /= double(threads) * double(sections);
  r.word = Load64(memory, kWord);
  return r;
}

}  // namespace

int main(int argc, char** argv) {
  const uint64_t sections = argc > 1 ? std::stoull(argv[1]) : 200000;
  any360::cpu::test::Space space(3);
  const Memory memory{space.base()};
  space.Page(kWord / any360::cpu::test::kPage);
  struct Case {
    const char* name;
    Section locked, unchecked, free, bound;
    bool counts;
  };
  const Case cases[] = {
      {"atomic add (lwarx / addi / stwcx.)", &any360::cpu::translated::isa_locked::lockfree_add,
       &any360::cpu::translated::isa_unchecked::lockfree_add, &any360::cpu::translated::isa::lockfree_add, &BoundAdd, true},
      {"compare and swap (ld, ldarx / cmpd / stdcx.)", &any360::cpu::translated::isa_locked::lockfree_cas_hit,
       &any360::cpu::translated::isa_unchecked::lockfree_cas_hit, &any360::cpu::translated::isa::lockfree_cas_hit, &BoundCas, false},
  };
  int failures = 0;
  std::printf("cpu_reservation_bench: %llu sections a thread, the slowest thread's time; original = every section "
              "under the process-wide recursive lock, Any360 = without it, unchecked = Any360's "
              "without the check that the reservation is held (as ReXGlue's statements), bound = one load and one locked compare and swap "
              "by hand; ceiling = original / bound, the most any translation can gain\n",
              (unsigned long long)sections);
  {
    Result call{};
    for (int repeat = 0; repeat < 5; ++repeat) {
      const Result e = Run(&Empty, memory, 1, sections, false);
      if (repeat == 0 || e.ns < call.ns) call = e;
    }
    std::printf("cpu_reservation_bench: the call alone (an empty section through the same pointer): %.2f ns\n", call.ns);
  }
  {
    // mftb's floor: the host's clock read (the runtime's guest time base starts from it, then scales) against the
    // processor's time stamp counter alone.
    double clock_ns = 0, tsc_ns = 0;
    uint64_t sink = 0;
    for (int repeat = 0; repeat < 5; ++repeat) {
      auto start = std::chrono::steady_clock::now();
      for (uint64_t i = 0; i < sections; ++i) sink += uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
      const double c = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / double(sections);
      start = std::chrono::steady_clock::now();
      for (uint64_t i = 0; i < sections; ++i) sink += __rdtsc();
      const double t = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / double(sections);
      if (repeat == 0 || c < clock_ns) clock_ns = c;
      if (repeat == 0 || t < tsc_ns) tsc_ns = t;
    }
    std::printf("cpu_reservation_bench: time base: the host's clock read %.2f ns, the time stamp counter alone %.2f ns "
                "(ceiling %.2fx) [%llu]\n", clock_ns, tsc_ns, clock_ns / tsc_ns, (unsigned long long)(sink & 1));
  }
  std::printf("  %-46s %7s %6s | %11s %11s %9s | %7s %8s %9s | %12s %12s | %13s | %s\n", "section", "threads", "holder",
              "original ns", "Any360 ns", "bound ns", "speed", "ceiling", "of bound", "original /s", "Any360 /s",
              "unchecked ns", "B / allocations a section");
  for (const Case& c : cases) {
    for (bool holder : {false, true}) {
      for (int threads : {1, 2, 4}) {
        Result original{}, unchecked{}, any360{}, bound{};
        for (int repeat = 0; repeat < 3; ++repeat) {
          const Result o = Run(c.locked, memory, threads, sections, holder);
          const Result u = Run(c.unchecked, memory, threads, sections, holder);
          const Result a = Run(c.free, memory, threads, sections, holder);
          const Result b = Run(c.bound, memory, threads, sections, holder);
          if (repeat == 0 || o.ns < original.ns) original = o;
          if (repeat == 0 || a.ns < any360.ns) any360 = a;
          if (repeat == 0 || u.ns < unchecked.ns) unchecked = u;
          if (repeat == 0 || b.ns < bound.ns) bound = b;
          if (c.counts) {
            const uint64_t want = uint64_t(threads) * sections;
            const uint32_t original_word = uint32_t(o.word >> 32), any360_word = uint32_t(a.word >> 32);
            if (original_word != want || any360_word != want) {
              std::printf("FAILED %s, %d threads: the word counts %u / %u, not %llu\n", c.name, threads, original_word,
                          any360_word, (unsigned long long)want);
              ++failures;
            }
          }
        }
        std::printf("  %-46s %7d %6s | %11.1f %11.1f %9.1f | %6.2fx %7.2fx %8.0f%% | %12.0f %12.0f | %13.1f | %.0f / %.0f\n",
                    c.name, threads, holder ? "yes" : "no", original.ns, any360.ns, bound.ns, original.ns / any360.ns,
                    original.ns / bound.ns, 100.0 * bound.ns / any360.ns, original.per_second, any360.per_second,
                    unchecked.ns, any360.bytes, any360.allocations);
      }
    }
  }
  std::printf("cpu_reservation_bench: %s\n", failures ? "FAILED" : "every atomic add counted");
  return failures ? 1 : 0;
}
