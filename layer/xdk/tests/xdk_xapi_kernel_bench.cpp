// XAPI's functions over one kernel or xam call: the title's own code against the native, nanoseconds a call, the fastest
// of the runs, the two alternating. The kernel call is an empty function of its own on both sides; the real one costs
// more, so a gain in a game is smaller. "least": what no version of the function can leave out, the kernel calls it
// makes, the frame's back chain that a call reads (an interval too for the waits and sleeps), or the loads of the two
// functions that call nothing.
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

inline void BackChain(const Ctx& ctx, const Memory& memory, uint32_t size) {
  *reinterpret_cast<volatile uint32_t*>(memory.Host(ctx.r1.u32 - size)) = __builtin_bswap32(ctx.r1.u32);
}
__attribute__((noinline)) void LeastCall(Ctx& ctx, const Memory& memory) {
  BackChain(ctx, memory, 96);
  Import(ctx, memory, Call::kNtClose);
}
__attribute__((noinline)) void LeastWait(Ctx& ctx, const Memory& memory) {
  BackChain(ctx, memory, 128);
  *reinterpret_cast<volatile uint64_t*>(memory.Host(ctx.r1.u32 - 48)) = __builtin_bswap64(uint64_t(ctx.r4.u32) * 10000);
  Import(ctx, memory, Call::kNtWaitForSingleObjectEx);
}
__attribute__((noinline)) void LeastTwoCalls(Ctx& ctx, const Memory& memory) {
  BackChain(ctx, memory, 128);
  Import(ctx, memory, Call::kXamGetSystemVersion);
  Import(ctx, memory, Call::kXamUserCheckPrivilege);
}
__attribute__((noinline)) void LeastBranch(Ctx& ctx, const Memory& memory) { Import(ctx, memory, Call::kDbgBreakPoint); }
__attribute__((noinline)) void LeastThreadId(Ctx& ctx, const Memory& memory) {
  namespace d = any360::xdk::detail;
  ctx.r3.u64 = d::GuestWord(memory, d::GuestWord(memory, ctx.r13.u32 + 256) + any360::xdk::kXapiThreadId);
}
__attribute__((noinline)) void LeastExtendedError(Ctx& ctx, const Memory& memory) {
  namespace d = any360::xdk::detail;
  const uint32_t overlapped = ctx.r3.u32;
  ctx.r3.u64 = d::GuestWord(memory, overlapped) == any360::xdk::kErrorIoPending ? any360::xdk::kErrorIoIncomplete
                                                                              : d::GuestWord(memory, overlapped + 24);
}

Guest Least(std::string_view name) {
  if (name == "GetCurrentThreadId") return LeastThreadId;
  if (name == "XGetOverlappedExtendedError") return LeastExtendedError;
  if (name == "XPhysicalFree" || name == "DebugBreak") return LeastBranch;
  if (name == "XUserCheckPrivilege") return LeastTwoCalls;
  if (name.starts_with("Wait") || name.starts_with("Sleep")) return LeastWait;
  return LeastCall;
}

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
  std::printf("xdk_xapi_kernel_bench: %s, %d runs: function | title ns | native ns, bytes, allocations | speed\n", title,
              runs);
  int found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (std::strcmp(title, m->title)) continue;
    ++found;
    const std::string_view name = kNatives[m->flag].name;
    const Guest least = Least(name);
    double best[3] = {1e30, 1e30, 1e30};
    uint64_t bytes = 0, allocations = 0;
    for (int r = 0; r < runs; ++r) {
      best[0] = std::min(best[0], Time(m->run, ctx, memory));
      const auto before = any360::sys::ThreadAllocations();
      best[1] = std::min(best[1], Time(kNatives[m->flag].run, ctx, memory));
      const auto spent = any360::sys::ThreadAllocations() - before;
      bytes += spent.bytes, allocations += spent.count;
      best[2] = std::min(best[2], Time(least, ctx, memory));
    }
    std::printf("  %s (%s %08X) | %.2f | %.2f %llu %llu | %.2fx\n    least %.2f\n", kNatives[m->flag].name, m->title,
                m->address, best[0], best[1], (unsigned long long)bytes, (unsigned long long)allocations,
                best[0] / best[1], best[2]);
  }
  return found ? 0 : 77;
}
