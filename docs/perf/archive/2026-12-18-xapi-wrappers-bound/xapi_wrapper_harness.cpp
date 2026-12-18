#include <rex/ppc/context.h>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
#define DEFINE_REX_FUNC(name) extern "C" __attribute__((noinline)) void name(PPCContext& __restrict ctx, uint8_t* base)
#define REX_FUNC_PROLOGUE() ((void)0)
#define REX_LOAD_U32(x) __builtin_bswap32(*(volatile u32*)(base + (u32)(x)))
#define REX_STORE_U32(x, y) (*(volatile u32*)(base + (u32)(x)) = __builtin_bswap32(y))
static u32 g_status = 0, g_calls = 0, g_errors = 0;
extern "C" __attribute__((noinline)) void __imp__NtSetEvent(PPCContext& ctx, uint8_t*) { ++g_calls; ctx.r3.u64 = g_status; }
extern "C" __attribute__((noinline)) void __imp__NtClearEvent(PPCContext& ctx, uint8_t*) { ++g_calls; ctx.r3.u64 = g_status; }
extern "C" __attribute__((noinline)) void sub_82346CC8(PPCContext&, uint8_t*) { ++g_errors; }
#include "original.inc"
int main() {
  uint8_t* base = (uint8_t*)VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS);
  VirtualAlloc(base + 0x10000000, 0x100000, MEM_COMMIT, PAGE_READWRITE);
  const int N = 20000000;
  struct Row { const char* name; void (*wrapper)(PPCContext&, uint8_t*); void (*import)(PPCContext&, uint8_t*); };
  for (Row r : {Row{"SetEvent (FC3 sub_8362B630) -> NtSetEvent", &sub_8362B630, &__imp__NtSetEvent},
                Row{"ResetEvent (FC3 sub_8362B670) -> NtClearEvent", &sub_8362B670, &__imp__NtClearEvent}}) {
    double w = 1e18, i = 1e18;
    for (int k = 0; k < 7; ++k) {
      PPCContext c{}; c.r1.u64 = 0x10080000; c.lr = 0x82000000;
      auto t0 = std::chrono::steady_clock::now();
      for (int n = 0; n < N; ++n) { c.r3.u64 = 0x1234; r.wrapper(c, base); }
      auto t1 = std::chrono::steady_clock::now();
      for (int n = 0; n < N; ++n) { c.r3.u64 = 0x1234; r.import(c, base); asm volatile("" ::: "memory"); }
      auto t2 = std::chrono::steady_clock::now();
      w = std::min(w, std::chrono::duration<double, std::nano>(t1 - t0).count() / N);
      i = std::min(i, std::chrono::duration<double, std::nano>(t2 - t1).count() / N);
    }
    std::printf("%-48s wrapper + stub import %5.2f ns, stub import alone %5.2f ns, the wrapper's own work %5.2f ns\n", r.name, w, i, w - i);
  }
  std::printf("calls %u errors %u\n", g_calls, g_errors);
}
