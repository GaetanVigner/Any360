#include <rex/ppc/context.h>
#include "any360/xdk/crt.h"
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
#define DEFINE_REX_FUNC(name) extern "C" __attribute__((noinline)) void name(PPCContext& __restrict ctx, uint8_t* base)
#define REX_FUNC_PROLOGUE() ((void)0)
#define REX_PHYS_HOST_OFFSET(addr) 0u
#define REX_LOAD_U8(x) (*(volatile u8*)(base + (u32)(x)))
#define REX_LOAD_U16(x) __builtin_bswap16(*(volatile u16*)(base + (u32)(x)))
#define REX_LOAD_U32(x) __builtin_bswap32(*(volatile u32*)(base + (u32)(x)))
#define REX_LOAD_U64(x) __builtin_bswap64(*(volatile u64*)(base + (u32)(x)))
#define REX_STORE_U8(x, y)  (*(volatile u8*)(base + (u32)(x)) = (y))
#define REX_STORE_U16(x, y) (*(volatile u16*)(base + (u32)(x)) = __builtin_bswap16(y))
#define REX_STORE_U32(x, y) (*(volatile u32*)(base + (u32)(x)) = __builtin_bswap32(y))
#define REX_STORE_U64(x, y) (*(volatile u64*)(base + (u32)(x)) = __builtin_bswap64(y))
#include "original.inc"

constexpr u32 kRegion = 0x10000000, kSize = 0x400000, kStack = kRegion + kSize - 0x1000;
int main(int argc, char** argv) {
  uint8_t* base = (uint8_t*)VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS);
  VirtualAlloc(base + kRegion, kSize, MEM_COMMIT, PAGE_READWRITE);
  any360::xdk::Memory m{base};
  std::mt19937_64 rng(1234);
  std::vector<uint8_t> pattern(kSize), after(kSize);
  for (auto& b : pattern) b = uint8_t(rng());
  long cases = 0, accepted = 0, differences = 0;
  for (int i = 0; i < 200300; ++i) {
    u32 n = i >= 200000 ? 8192 + u32(rng() % (262144 - 8192)) : (i % 4 == 0) ? u32(rng() % 8192) : u32(rng() % 300);
    u32 src = kRegion + 0x1000 + u32(rng() % 0x100000);
    u32 dest;
    if (i % 5 == 0) dest = src + u32(rng() % 64) - 32; else dest = kRegion + 0x200000 + u32(rng() % (i >= 200000 ? 0x100000 : 0x100000));
    u64 upper = (i % 7 == 0) ? (rng() & 0xFFFFFFFF00000000ull) : 0;
    if (!any360::xdk::CrtMemcpyAccepts(dest, src, n)) continue;
    ++cases;
    std::memcpy(base + kRegion, pattern.data(), kSize);
    PPCContext c{}; c.r1.u64 = kStack; c.r3.u64 = upper | dest; c.r4.u64 = src; c.r5.u64 = n;
    original_memcpy_18a0(c, base);
    std::memcpy(after.data(), base + kRegion, kSize);
    const u64 r3_original = c.r3.u64;
    std::memcpy(base + kRegion, pattern.data(), kSize);
    PPCContext d{}; d.r1.u64 = kStack; d.r3.u64 = upper | dest; d.r4.u64 = src; d.r5.u64 = n;
    accepted += any360::xdk::CrtMemcpy(m, d.r3.u64, d.r4.u32, d.r5.u32, d.r1.u32);
    if (std::memcmp(after.data(), base + kRegion, kSize) != 0 || r3_original != d.r3.u64) {
      if (++differences < 10) std::printf("differs: dest %08X src %08X n %u upper %llx\n", dest, src, n, (unsigned long long)upper);
    }
  }
  std::printf("memcpy 18a0 build (sizes 0-8191, then 300 of 8 KiB-256 KiB): %ld calls, %ld accepted by the native, %ld differences (memory, r3, the save at r1-8)\n", cases, accepted, differences);
  // Timing, best of 7, per size, aligned and misaligned.
  for (u32 n : {16u, 64u, 256u, 1024u, 4096u, 65536u}) {
    for (u32 mis : {0u, 3u}) {
      const u32 src = kRegion + 0x1000 + mis, dest = kRegion + 0x200000;
      double best_o = 1e18, best_n = 1e18, best_h = 1e18;
      const int reps = n >= 4096 ? 2000 : 200000;
      for (int r = 0; r < 7; ++r) {
        PPCContext c{}; c.r1.u64 = kStack;
        auto t0 = std::chrono::steady_clock::now();
        for (int k = 0; k < reps; ++k) { c.r3.u64 = dest; c.r4.u64 = src; c.r5.u64 = n; original_memcpy_18a0(c, base); }
        auto t1 = std::chrono::steady_clock::now();
        for (int k = 0; k < reps; ++k) { any360::xdk::CrtMemcpy(m, dest, src, n, kStack); asm volatile("" ::: "memory"); }
        auto t2 = std::chrono::steady_clock::now();
        for (int k = 0; k < reps; ++k) { std::memcpy(base + dest, base + src, n); asm volatile("" ::: "memory"); }
        auto t3 = std::chrono::steady_clock::now();
        best_h = std::min(best_h, std::chrono::duration<double, std::nano>(t3 - t2).count() / reps);
        best_o = std::min(best_o, std::chrono::duration<double, std::nano>(t1 - t0).count() / reps);
        best_n = std::min(best_n, std::chrono::duration<double, std::nano>(t2 - t1).count() / reps);
      }
      std::printf("  %6u B src+%u: original %9.2f ns, native %8.2f ns, %6.1fx, host memcpy %8.2f ns (native at %3.0f%% of the bound, bound %6.1fx)\n", n, mis, best_o, best_n, best_o / best_n, best_h, 100.0 * best_h / best_n, best_o / best_h);
    }
  }
  return differences ? 1 : 0;
}
