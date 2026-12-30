// XAPI's functions over one kernel or xam call: the title's own code against the native, nanoseconds a call, the fastest
// of the runs, the two alternating. The kernel call is an empty function of its own on both sides ("the call alone",
// what no version of the function can save); the real one costs more, so a gain in a game is smaller.
// Run: xdk_xapi_kernel_bench [title] [runs]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string_view>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "xdk_xapi_kernel_calls.h"

__attribute__((noinline)) void Import(Ctx& ctx, const Memory&, Call call) {
  ctx.r3.u64 = call == Call::kXamGetSystemVersion ? 0xFFFFFFFF : 0;
}

namespace {

constexpr uint32_t kArena = 1u << 20, kPcr = 0x1000, kThread = 0x2000, kTop = kArena - 0x4000;

__attribute__((noinline)) void CallAlone(Ctx& ctx, const Memory& memory) { Import(ctx, memory, Call::kNtClose); }
__attribute__((noinline)) void Nothing(Ctx&, const Memory&) {}

double Time(Guest function, Ctx& ctx, const Memory& memory) {
  constexpr uint32_t kCalls = 200'000;
  Guest volatile hidden = function;
  Guest const run = hidden;
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < kCalls; ++i) {
    ctx.r3.u64 = 0x8000 + (i & 0xFF0), ctx.r4.u64 = 16, ctx.r5.u64 = 0, ctx.r6.u64 = 0;
    run(ctx, memory);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kCalls;
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "crackdown";
  const int runs = argc > 2 ? std::max(1, std::atoi(argv[2])) : 25;
  std::vector<uint8_t> arena(kArena);
  const Memory memory{arena.data(), 0};
  any360::xdk::detail::StoreBig32(memory, kPcr + 256, kThread);
  static Ctx ctx;
  ctx.r1.u64 = kTop, ctx.r13.u64 = kPcr;
  std::printf("xdk_xapi_kernel_bench: %s, %d runs\n  %-28s %8s | %8s %8s %6s | %10s %8s | %s\n", title, runs, "", "", "title ns",
              "native ns", "x", "call alone", "bound x", "allocated");
  int found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (std::strcmp(title, m->title)) continue;
    ++found;
    const std::string_view name = kNatives[m->flag].name;
    const bool calls = name != "GetCurrentThreadId" && name != "XGetOverlappedExtendedError";
    double best[3] = {1e30, 1e30, 1e30};
    uint64_t bytes = 0;
    for (int r = 0; r < runs; ++r) {
      best[0] = std::min(best[0], Time(m->run, ctx, memory));
      const auto before = any360::sys::ThreadAllocations();
      best[1] = std::min(best[1], Time(kNatives[m->flag].run, ctx, memory));
      bytes += (any360::sys::ThreadAllocations() - before).bytes;
      best[2] = std::min(best[2], Time(calls ? CallAlone : Nothing, ctx, memory));
    }
    std::printf("  %-28s %08X | %8.2f %8.2f %6.2f | %10.2f %8.2f | %llu B\n", kNatives[m->flag].name, m->address, best[0],
                best[1], best[0] / best[1], best[2], best[0] / best[2], (unsigned long long)bytes);
  }
  return found ? 0 : 77;
}
