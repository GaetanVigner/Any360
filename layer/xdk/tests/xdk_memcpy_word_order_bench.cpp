// memcpy, ns a call: the title's own recompiled memcpy (XDK_MEMCPY_FUNCTION, through the PowerPC ABI, modelled by
// tools/ppc_model.py at build time), crt.h's memcpy as it was before the aligned-piece copy (xdk_copy_before.h) and
// as it is (xdk::CrtMemcpy). Size by size (xdk_crt_bench's sizes, Black Ops' 14,864 and SvR 2009's 262,160) at varied
// alignments and with source and destination 16-byte aligned, then the titles' mixes (xdk_crt_mixes.h) at varied
// alignments and with the addresses rounded down to 8; then memmove's backward copy and XMemCpy, before and now.
//
//   xdk_memcpy_word_order_bench_<title> [repeats]     (the fastest of `repeats` runs of each case, default 9)
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "any360/xdk/crt.h"
#include "any360/xdk/xapi.h"
#include "xdk_bench.h"
#include "xdk_copy_before.h"
#include "xdk_crt_mixes.h"
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include XDK_MEMCPY_HEADER

namespace {

using namespace xdk_bench;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;

Memory g_memory;

bool MapArena() {
#if defined(_WIN32)
  auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_NOACCESS));
  if (!base || !VirtualAlloc(base, kArena, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
  auto* base = static_cast<uint8_t*>(mmap(nullptr, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  if (base == MAP_FAILED || mprotect(base, kArena, PROT_READ | PROT_WRITE)) return false;
#endif
  std::memset(base, 1, kArena);
  g_memory.base = base;
  return true;
}

NOINLINE uint32_t Original(const Call& c) {
  Ctx ctx{};
  ctx.r1.u64 = kStack, ctx.r3.u64 = c.dest, ctx.r4.u64 = c.source, ctx.r5.u64 = c.size;
  XDK_MEMCPY_FUNCTION(ctx, g_memory);
  return uint32_t(ctx.r3.u64);
}
NOINLINE uint32_t Before(const Call& c) {
  if (!xdk::CrtMemcpyAccepts(c.dest, c.source, c.size)) return 0;
  xdk::detail::Store64(g_memory.Host(kStack - 8), xdk::detail::ByteSwap64(c.dest));
  xdk::before::Move(g_memory.Host(c.dest), g_memory.Host(c.source), c.size);
  return 1;
}
NOINLINE uint32_t Now(const Call& c) { return uint32_t(xdk::CrtMemcpy(g_memory, c.dest, c.source, c.size, kStack)); }

NOINLINE uint32_t BeforeBackward(const Call& c) {
  if (!xdk::CrtMemmoveAccepts(c.dest, c.source, c.size)) return 0;
  xdk::before::Move(g_memory.Host(c.dest), g_memory.Host(c.source), c.size);
  return 1;
}
NOINLINE uint32_t NowBackward(const Call& c) {
  return uint32_t(xdk::CrtMemmove(g_memory, c.dest, c.source, c.size, kStack));
}
NOINLINE uint32_t BeforeXMemCpy(const Call& c) {
  if (!xdk::XMemCpyAccepts(c.dest, c.source, c.size, true)) return 0;
  std::memmove(g_memory.Host(c.dest), g_memory.Host(c.source), c.size);
  return 1;
}
NOINLINE uint32_t NowXMemCpy(const Call& c) { return uint32_t(xdk::XMemCpy(g_memory, c.dest, c.source, c.size, true)); }

std::vector<Call> Aligned(std::vector<Call> calls, uint32_t to) {
  for (Call& c : calls) c.dest &= ~(to - 1), c.source &= ~(to - 1);
  return calls;
}

struct Three {
  double original, before, now;
};
Three Time(const std::vector<Call>& calls, uint32_t repeats) {
  const double original = Fastest(calls, std::max(1u, repeats / 3), Original);
  const auto [before, now] = FastestOfBoth(calls, repeats, Before, Now);
  return {original, before, now};
}
void PrintRow(const char* what, uint32_t size, const Three& t) {
  std::printf("%-10s %9u | %10.2f %9.2f %9.2f | %7.2fx %7.2fx %6.2f\n", what, size, t.original, t.before, t.now,
              t.original / t.now, t.before / t.now, t.now / t.before);
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t repeats = argc > 1 ? uint32_t(std::atoi(argv[1])) : 9;
  if (!MapArena()) {
    std::printf("xdk_memcpy_word_order_bench: could not map the guest arena\n");
    return 1;
  }
  std::printf("xdk_memcpy_word_order_bench (%s %s): ns a call, fastest of %u runs\n", XDK_MEMCPY_TITLE,
              XDK_MEMCPY_ADDRESS, repeats);
  std::printf("%-10s %9s | %10s %9s %9s | %8s %8s %6s\n", "addresses", "size", "original", "before", "now",
              "orig/now", "bef/now", "cost");
  const uint32_t sizes[] = {0,  1,   3,   4,   7,   8,    12,   16,   24,    32,    48,    64,     96,
                            104, 128, 192, 256, 512, 1024, 4096, 14864, 16384, 65536, 262160, 1u << 20};
  for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
    const std::vector<Call> calls = CallsOfSize(sizes[i], uint32_t(i) + 1);
    PrintRow("varied", sizes[i], Time(calls, repeats));
    PrintRow("16-aligned", sizes[i], Time(Aligned(calls, 16), repeats));
  }

  std::printf("the titles' mixes (ns a call, three draws each):\n");
  for (uint32_t align : {1u, 8u}) {
    Three all{};
    for (const Title& title : kTitles) {
      Three sum{};
      for (uint32_t draw = 0; draw < 3; ++draw) {
        const std::vector<Call> calls = Aligned(CallsOfMix(title, false, 16384, 100 + draw), align);
        const Three t = Time(calls, repeats);
        sum.original += t.original / 3, sum.before += t.before / 3, sum.now += t.now / 3;
      }
      std::printf("  %-22s %-15s original %8.2f, before %7.2f, now %7.2f (%.2fx the original, %.2fx before)\n",
                  title.name, align == 1 ? "varied" : "rounded to 8", sum.original, sum.before, sum.now,
                  sum.original / sum.now, sum.before / sum.now);
      all.original += sum.original, all.before += sum.before, all.now += sum.now;
    }
    std::printf("  %-22s %-15s original %8.2f, before %7.2f, now %7.2f (%.2fx the original, %.2fx before)\n",
                "all three", align == 1 ? "varied" : "rounded to 8", all.original / 3, all.before / 3, all.now / 3,
                all.original / all.now, all.before / all.now);
  }

  std::printf("memmove's backward copy (destination 8 bytes above its source) and XMemCpy, ns a call, before -> now:\n");
  for (uint32_t size : {8u, 16u, 64u, 100u, 128u, 256u, 1024u, 1536u, 4096u, 14864u, 65536u}) {
    std::vector<Call> backward = CallsOfSize(size, 50 + size);
    for (Call& c : backward) c.source = c.dest - 8;
    const auto [bb, bn] = FastestOfBoth(backward, repeats, BeforeBackward, NowBackward);
    const std::vector<Call> apart = CallsOfSize(size, 80 + size);
    const auto [xb, xn] = FastestOfBoth(apart, repeats, BeforeXMemCpy, NowXMemCpy);
    std::printf("%9u | memmove %8.2f -> %8.2f (%.2fx) | XMemCpy %8.2f -> %8.2f (%.2fx)\n", size, bb, bn, bb / bn, xb, xn,
                xb / xn);
  }
  PrintAllocated("xdk_memcpy_word_order_bench");
  return int(g_sink & 0);
}
