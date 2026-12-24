// memcpy, ns a call: the title's own recompiled memcpy (XDK_MEMCPY_FUNCTION, through the PowerPC ABI, modelled by
// tools/ppc_model.py at build time), crt.h's memcpy as it was before the aligned-piece copy (xdk_copy_before.h) and
// as it is (xdk::CrtMemcpy). Size by size (xdk_crt_bench's sizes, Black Ops' 14,864 and SvR 2009's 262,160) at varied
// alignments and with source and destination 16-byte aligned, then the titles' mixes (xdk_crt_mixes.h) at varied
// alignments and with the addresses rounded down to 8; then memmove's backward copy and XMemCpy, before and now.
//
//   xdk_memcpy_word_order_bench_<title> [repeats]     (`repeats` interleaved runs of each case, default 7)
#include <algorithm>
#include <utility>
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

// The destination moved to `apart` mod `to` from its source.
std::vector<Call> Apart(std::vector<Call> calls, uint32_t apart, uint32_t to) {
  for (Call& c : calls) c.dest = (c.dest & ~(to - 1)) | ((c.source + apart) & (to - 1));
  return calls;
}
std::vector<Call> Aligned(std::vector<Call> calls, uint32_t to) {
  for (Call& c : calls) c.dest &= ~(to - 1), c.source &= ~(to - 1);
  return calls;
}

// The runs of one version: the fastest and the median, ns a call.
struct Timed {
  double fastest = 0, median = 0;
  double Spread() const { return fastest > 0 ? 100.0 * (median - fastest) / fastest : 0; }
};
Timed Of(std::vector<double> runs) {
  std::sort(runs.begin(), runs.end());
  return {runs.front(), runs[runs.size() / 2]};
}

// The three versions on the same calls, their runs interleaved.
struct Three {
  Timed original, before, now;
};
Three Time(const std::vector<Call>& calls, uint32_t repeats) {
  const uint32_t rounds = Rounds(calls);
  std::vector<double> original, before, now;
  for (uint32_t r = 0; r < repeats; ++r) {
    original.push_back(Run(calls, rounds, Original));
    before.push_back(Run(calls, rounds, Before));
    now.push_back(Run(calls, rounds, Now));
  }
  return {Of(original), Of(before), Of(now)};
}
std::pair<Timed, Timed> TimeTwo(const std::vector<Call>& calls, uint32_t repeats, uint32_t (*a)(const Call&),
                                uint32_t (*b)(const Call&)) {
  const uint32_t rounds = Rounds(calls);
  std::vector<double> first, second;
  for (uint32_t r = 0; r < repeats; ++r) {
    first.push_back(Run(calls, rounds, a));
    second.push_back(Run(calls, rounds, b));
  }
  return {Of(first), Of(second)};
}

uint32_t g_slower_than_original = 0;
void PrintRow(const char* what, uint32_t size, const Three& t) {
  const bool slower = t.now.fastest > t.original.fastest;
  g_slower_than_original += slower;
  std::printf("%-12s %9u | %10.2f %4.1f%% | %9.2f %4.1f%% | %9.2f %4.1f%% | %7.2fx %7.2fx %s\n", what, size,
              t.original.fastest, t.original.Spread(), t.before.fastest, t.before.Spread(), t.now.fastest,
              t.now.Spread(), t.original.fastest / t.now.fastest, t.before.fastest / t.now.fastest,
              slower ? "SLOWER THAN THE ORIGINAL" : "");
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t repeats = argc > 1 ? uint32_t(std::atoi(argv[1])) : 7;
  if (!MapArena()) {
    std::printf("xdk_memcpy_word_order_bench: could not map the guest arena\n");
    return 1;
  }
  std::printf("xdk_memcpy_word_order_bench (%s %s): ns a call, the fastest of %u interleaved runs and the median's "
              "spread above it\n",
              XDK_MEMCPY_TITLE, XDK_MEMCPY_ADDRESS, repeats);
  std::printf("%-12s %9s | %16s | %15s | %15s | %8s %8s\n", "addresses", "size", "original", "before", "now",
              "orig/now", "bef/now");
  const uint32_t sizes[] = {0,  1,   3,   4,   7,   8,    12,   16,   24,    32,    48,    64,     96,
                            104, 128, 192, 256, 512, 1024, 4096, 14864, 16384, 65536, 262160, 1u << 20};
  for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
    const std::vector<Call> calls = CallsOfSize(sizes[i], uint32_t(i) + 1);
    PrintRow("varied", sizes[i], Time(calls, repeats));
    PrintRow("16-aligned", sizes[i], Time(Aligned(calls, 16), repeats));
    PrintRow("4 mod 8", sizes[i], Time(Apart(calls, 4, 8), repeats));
  }

  std::printf("the titles' mixes (ns a call, the mean of three draws' fastest runs, the largest spread):\n");
  for (uint32_t align : {1u, 8u}) {
    double all[3] = {};
    for (const Title& title : kTitles) {
      double sum[3] = {}, spread[3] = {};
      for (uint32_t draw = 0; draw < 3; ++draw) {
        const std::vector<Call> calls = Aligned(CallsOfMix(title, false, 16384, 100 + draw), align);
        const Three t = Time(calls, repeats);
        const Timed* v[3] = {&t.original, &t.before, &t.now};
        for (int k = 0; k < 3; ++k) sum[k] += v[k]->fastest / 3, spread[k] = std::max(spread[k], v[k]->Spread());
      }
      const bool slower = sum[2] > sum[0];
      g_slower_than_original += slower;
      std::printf("  %-22s %-13s original %8.2f (%.1f%%), before %7.2f (%.1f%%), now %7.2f (%.1f%%): %.2fx the "
                  "original, %.2fx before %s\n",
                  title.name, align == 1 ? "varied" : "rounded to 8", sum[0], spread[0], sum[1], spread[1], sum[2],
                  spread[2], sum[0] / sum[2], sum[1] / sum[2], slower ? "SLOWER THAN THE ORIGINAL" : "");
      for (int k = 0; k < 3; ++k) all[k] += sum[k] / 3;
    }
    std::printf("  %-22s %-13s original %8.2f, before %7.2f, now %7.2f: %.2fx the original, %.2fx before\n",
                "all three", align == 1 ? "varied" : "rounded to 8", all[0], all[1], all[2], all[0] / all[2],
                all[1] / all[2]);
  }

  std::printf("memmove's backward copy (destination 8 and 12 bytes above its source) and XMemCpy (16-byte aligned "
              "alike), ns a call (spread), before -> now:\n");
  for (uint32_t size : {8u, 16u, 64u, 100u, 128u, 256u, 1024u, 1536u, 4096u, 14864u, 65536u}) {
    std::vector<Call> backward = CallsOfSize(size, 50 + size);
    for (Call& c : backward) c.source = c.dest - 8;
    std::vector<Call> backward4 = backward;
    for (Call& c : backward4) c.source = c.dest - 12;
    const auto [b4b, b4n] = TimeTwo(backward4, repeats, BeforeBackward, NowBackward);
    const auto [bb, bn] = TimeTwo(backward, repeats, BeforeBackward, NowBackward);
    const std::vector<Call> apart = Apart(CallsOfSize(size, 80 + size), 0, 16);
    const auto [xb, xn] = TimeTwo(apart, repeats, BeforeXMemCpy, NowXMemCpy);
    std::printf("%9u | memmove %8.2f (%.1f%%) -> %8.2f (%.1f%%) %.2fx | 12 below %8.2f -> %8.2f %.2fx | XMemCpy %8.2f "
                "(%.1f%%) -> %8.2f (%.1f%%) %.2fx\n",
                size, bb.fastest, bb.Spread(), bn.fastest, bn.Spread(), bb.fastest / bn.fastest, b4b.fastest,
                b4n.fastest, b4b.fastest / b4n.fastest, xb.fastest, xb.Spread(), xn.fastest, xn.Spread(),
                xb.fastest / xn.fastest);
  }
  std::printf("memcpy rows and mixes slower than the title's own code: %u\n", g_slower_than_original);
  PrintAllocated("xdk_memcpy_word_order_bench");
  return int(g_sink & 0);
}
