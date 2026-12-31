// The reservation of lwarx / ldarx and stwcx. / stdcx. (PEM chapter 8, stdcx. and stwcx.), on the translated
// instructions (isa_cases.txt: reserve32, store32 ...), one at a time so that another thread's store can fall between
// the two: a store conditional stores and gives cr0.eq = 1 only while the reservation holds.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <thread>
#include <vector>

#include <immintrin.h>

#include "any360/xdk/ppc_model.h"
#include "cpu_hooks.h"
#define ANY360_CPU_TRANSLATED(f) (f)
#include "cpu_indirect.h"
#include "cpu_isa_cases.h"
#include "cpu_test.h"

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
using any360::xdk::ppc_model::Load64;
using any360::xdk::ppc_model::Store32;
using any360::xdk::ppc_model::Store64;
namespace isa = any360::cpu::translated::isa;

namespace {

constexpr uint32_t kWord = any360::cpu::test::kWindow + 0x200;
int g_failures = 0;

// `between` runs after the load and reserve, on this thread or another one.
void Case(const char* what, const Memory& m, bool wide, bool reserve, uint32_t offset, bool other_thread, bool stores,
          const std::function<void(Ctx&)>& between) {
  Store64(m, kWord, 0x1111111122222222ull);
  Store64(m, kWord + 0x100, 0x1111111122222222ull);
  Ctx c;
  c.r4.u64 = kWord;
  if (!reserve) std::memcpy(&c.reserved, any360::xdk::ppc_model::Raw(m, kWord), 8);
  if (reserve) (wide ? ANY360_CPU_TRANSLATED(&isa::reserve64) : ANY360_CPU_TRANSLATED(&isa::reserve32))(c, m);
  if (between) {
    if (other_thread) std::thread([&] { Ctx o; between(o); }).join();
    else between(c);
  }
  const uint64_t before = Load64(m, kWord + offset);
  c.r4.u64 = kWord + offset, c.r3.u64 = 0xABCDEF0112345678ull, c.xer.so = 1;
  (wide ? ANY360_CPU_TRANSLATED(&isa::conditional64) : ANY360_CPU_TRANSLATED(&isa::conditional32))(c, m);
  const uint64_t want = !stores ? before : wide ? c.r3.u64 : (c.r3.u64 << 32 | (before & 0xFFFFFFFFu));
  const uint64_t after = Load64(m, kWord + offset);
  const bool right = c.cr0.eq == stores && !c.cr0.lt && !c.cr0.gt && c.cr0.so == 1 && after == want;
  g_failures += !right;
  std::printf("cpu_reservation_tests: %s, %s: eq %d, memory %016llX -> %016llX%s\n", wide ? "stdcx." : "stwcx.", what,
              c.cr0.eq, (unsigned long long)before, (unsigned long long)after, right ? "" : " FAILED");
}

// Two threads each store 1 to their own word, sync, and load the other's: at least one of them sees the 1. Without a
// full barrier x86 lets the load pass the store, and both can read 0.
void SyncOrdersStoreBeforeLoad(const Memory& m) {
  constexpr uint32_t kRounds = 400000;
  constexpr uint32_t kFirst = kWord + 0x200, kSecond = kWord + 0x300;
  std::atomic<uint32_t> start{0}, done{0};
  uint32_t seen[2] = {};
  const auto side = [&](int self, uint32_t mine, uint32_t theirs, uint32_t round) {
    Ctx c;
    c.r3.u64 = 1, c.r4.u64 = mine, c.r6.u64 = theirs;
    while (start.load(std::memory_order_acquire) != round) _mm_pause();
    ANY360_CPU_TRANSLATED(&isa::store_sync_load)(c, m);
    seen[self] = c.r5.u32;
  };
  std::thread other([&] {
    for (uint32_t round = 1; round <= kRounds; ++round) {
      side(1, kSecond, kFirst, round);
      done.store(round, std::memory_order_release);
    }
  });
  uint32_t both_missed = 0;
  for (uint32_t round = 1; round <= kRounds; ++round) {
    Store32(m, kFirst, 0), Store32(m, kSecond, 0);
    start.store(round, std::memory_order_release);
    side(0, kFirst, kSecond, round);
    while (done.load(std::memory_order_acquire) != round) _mm_pause();
    both_missed += !seen[0] && !seen[1];
  }
  other.join();
  g_failures += both_missed != 0;
  std::printf("cpu_reservation_tests: sync between a store and a load, two threads, %u rounds: both loads passed their "
              "stores %u times%s\n", kRounds, both_missed, both_missed ? " FAILED" : "");
}

}  // namespace

int main() {
  any360::cpu::test::Space space(3);
  const Memory m{space.base()};
  space.Page(kWord / any360::cpu::test::kPage);
  SyncOrdersStoreBeforeLoad(m);
  for (bool wide : {false, true}) {
    Case("the reservation held", m, wide, true, 0, false, true, nullptr);
    Case("no reservation, the memory equal to the last value loaded", m, wide, false, 0, false, false, nullptr);
    Case("a reservation on another address", m, wide, true, 0x100, false, false, nullptr);
    Case("another thread stored another value", m, wide, true, 0, true, false, [&](Ctx&) { Store32(m, kWord, 7); });
    Case("a store conditional ran in between", m, wide, true, 0, false, false, [&](Ctx& c) {
      Ctx scratch = c;
      scratch.r4.u64 = kWord + 0x80;
      ANY360_CPU_TRANSLATED(&isa::conditional32)(scratch, m);
    });
    Case("a later reservation of the other width", m, wide, true, 0, false, false, [&](Ctx& c) {
      Ctx scratch = c;
      (wide ? ANY360_CPU_TRANSLATED(&isa::reserve32) : ANY360_CPU_TRANSLATED(&isa::reserve64))(scratch, m);
    });
    Case("another thread's own reservation", m, wide, true, 0, true, true, [&](Ctx& o) {
      o.r4.u64 = kWord;
      ANY360_CPU_TRANSLATED(&isa::reserve32)(o, m);
    });
    // The console loses the reservation here: the known difference of isa_differences.json, checked so that it is seen
    // the day it changes.
    Case("another thread stored the same value back (the console: eq 0)", m, wide, true, 0, true, true, [&](Ctx&) {
      Store32(m, kWord, 7);
      Store32(m, kWord, 0x11111111u);
    });
  }
  // Threads that each add 1 until their store conditional holds: every lost reservation is seen, or the sum is short.
  constexpr int kThreads = 4, kAdds = 100000;
  Store64(m, kWord, 0);
  std::atomic<uint64_t> lost{0};
  std::vector<std::thread> pool;
  for (int t = 0; t < kThreads; ++t) {
    pool.emplace_back([&] {
      Ctx c;
      c.r4.u64 = kWord;
      uint64_t retries = 0;
      for (int i = 0; i < kAdds; ++i) {
        do {
          ANY360_CPU_TRANSLATED(&isa::reserve32)(c, m);
          c.r3.u64 = c.r3.u32 + 1;
          ANY360_CPU_TRANSLATED(&isa::conditional32)(c, m);
          retries += !c.cr0.eq;
        } while (!c.cr0.eq);
      }
      lost += retries;
    });
  }
  for (std::thread& t : pool) t.join();
  const uint32_t sum = uint32_t(Load64(m, kWord) >> 32);
  g_failures += sum != uint32_t(kThreads) * kAdds;
  std::printf("cpu_reservation_tests: %d threads, %d adds each: %u, %llu reservations lost%s\n", kThreads, kAdds, sum,
              (unsigned long long)lost.load(), sum == uint32_t(kThreads) * kAdds ? "" : " FAILED");
  std::printf("cpu_reservation_tests: %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
