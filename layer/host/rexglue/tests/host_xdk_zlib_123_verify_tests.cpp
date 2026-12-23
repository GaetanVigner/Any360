// zlib 1.2.3's inflate_fast through its binding (any360/host/xdk_natives.h, ZlibInflateFast123). The title's own
// function is a stand-in that runs the model (any360/xdk/zlib_123_reference.h) and saves the registers as
// __savegprlr_N does. Native mode: the memory and r12 are the title's, its code not run; a call the native declines
// runs the title's code. Verify mode: 0 different when the title's code does what the native does; 1 when it writes
// another byte of the output, of the stream, of the state, or below r1; its own result stands.
// Run: host_xdk_zlib_123_verify_tests
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "any360/host/xdk_natives.h"
#include "any360/xdk/zlib_123_reference.h"
#include "xdk_zlib_123_calls.h"

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

using namespace any360::host::rexglue::xdk;
using namespace xdk_zlib123;
namespace ax = any360::xdk;

constexpr ax::InflateFast123Build kBuilds[] = {{0x1000, 0x2000, 0x3000, 16, 27, false, true, false},
                                               {0x1000, 0x2000, 0x3000, 17, 27, false, true, false},
                                               {0x1000, 0x2000, 0x3000, 16, 27, true, true, false},
                                               {0x1000, 0x2000, 0x3000, 16, 27, false, false, false}};
ax::InflateFast123Build g_build;
std::vector<uint8_t> g_arena(kArena);
int g_original_calls = 0;
uint32_t g_wrong_at = 0;  // the byte the title's code writes another way

bool Inside(uint32_t address, uint32_t size) { return address < kArena && kArena - address >= size; }

void Original(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  const uint32_t r1 = ctx.r1.u32;
  CHECK(ax::reference::InflateFast123(g_memory, ctx.r3.u32, ctx.r4.u32, r1, g_build, Inside));
  const uint64_t saved[16] = {ctx.r16.u64, ctx.r17.u64, ctx.r18.u64, ctx.r19.u64, ctx.r20.u64, ctx.r21.u64,
                              ctx.r22.u64, ctx.r23.u64, ctx.r24.u64, ctx.r25.u64, ctx.r26.u64, ctx.r27.u64,
                              ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64};
  for (uint32_t n = g_build.save_first; n < 32; ++n) {
    const uint32_t at = r1 - 16 - 8 * (31 - n);
    Put32(g_memory, at, uint32_t(saved[n - 16] >> 32)), Put32(g_memory, at + 4, uint32_t(saved[n - 16]));
  }
  Put32(g_memory, r1 - 8, uint32_t(ctx.lr));
  ctx.r12.u64 = uint32_t(ctx.lr);
  if (g_wrong_at) ++*g_memory.Host(g_wrong_at);
}

PPCContext Entry(const Call& c) {
  PPCContext ctx{};
  ctx.r1.u64 = kStackPointer, ctx.r3.u64 = kStream, ctx.r4.u64 = Start(c), ctx.lr = 0x82345678;
  uint64_t v = 0x1122334455660000ull;
  for (auto r : {&PPCContext::r16, &PPCContext::r17, &PPCContext::r18, &PPCContext::r19, &PPCContext::r20,
                 &PPCContext::r21, &PPCContext::r22, &PPCContext::r23, &PPCContext::r24, &PPCContext::r25,
                 &PPCContext::r26, &PPCContext::r27, &PPCContext::r28, &PPCContext::r29, &PPCContext::r30,
                 &PPCContext::r31}) {
    (ctx.*r).u64 = ++v;
  }
  return ctx;
}

}  // namespace

// The line a title adds, its own function the stand-in.
extern "C" void __imp__sub_82802458(PPCContext& __restrict ctx, uint8_t* base) { Original(ctx, base); }
ANY360_XDK_BIND_ZLIB_INFLATE_FAST_123(82802458, 0x1000, 0x2000, 0x3000, 17)

int main() {
  g_memory.base = g_arena.data();
  g_memory.physical_offset = 0;
  std::mt19937 rng(0x123);
  for (uint8_t& b : g_arena) b = uint8_t(rng());
  for (const ax::InflateFast123Build& build : kBuilds) {
    g_build = build;
    for (int i = 0; i < 60; ++i) {
      const Call c = MakeCall(rng, RandomShape(rng, false));
      Place(g_memory, c, build.value_first);
      const std::vector<uint8_t> before = g_arena;
      g_wrong_at = 0;
      PPCContext own = Entry(c);
      Original(own, nullptr);
      const std::vector<uint8_t> expected = g_arena;

      g_arena = before;
      g_mode = Mode::kNative;
      g_original_calls = 0;
      PPCContext ctx = Entry(c);
      ZlibInflateFast123(ctx, nullptr, &Original, build);
      CHECK(g_original_calls == 0);
      CHECK(g_arena == expected);
      CHECK(ctx.r12.u64 == own.r12.u64);
      if (&build == &kBuilds[1]) {
        g_arena = before;
        ctx = Entry(c);
        sub_82802458(ctx, nullptr);
        CHECK(g_original_calls == 0);
        CHECK(g_arena == expected);
      }

      g_mode = Mode::kVerify;
      const uint32_t state = Get32(g_memory, kStream + 28), out = Get32(g_memory, kStream + 12);
      const uint32_t wrong[] = {0, out - 1, kStream + 3, kStream + 24, state + 59, kStackPointer - 5, kStackPointer - 100};
      for (uint32_t at : wrong) {
        // The last byte of the output only where the call wrote one.
        if (at == out - 1 && std::memcmp(&before[kStream + 12], &expected[kStream + 12], 4) == 0) continue;
        g_arena = before;
        g_wrong_at = at;
        const Counters counted = GetCounters();
        ctx = Entry(c);
        ZlibInflateFast123(ctx, nullptr, &Original, build);
        const Counters now = GetCounters();
        CHECK(now.verified == counted.verified + 1);
        CHECK(now.different == counted.different + (at ? 1 : 0));
        std::vector<uint8_t> stands = expected;
        if (at) ++stands[at];
        CHECK(g_arena == stands);
      }
    }
  }
  // Under 258 bytes of room: declined, the title's own code.
  g_wrong_at = 0;
  g_mode = Mode::kNative;
  g_build = kBuilds[0];
  Call c = MakeCall(rng, RandomShape(rng, false));
  Place(g_memory, c, false);
  Put32(g_memory, kStream + 16, 257);
  PPCContext ctx = Entry(c);
  ctx.r4.u64 = 257;
  g_original_calls = 0;
  ZlibInflateFast123(ctx, nullptr, [](PPCContext&, uint8_t*) { ++g_original_calls; }, g_build);
  CHECK(g_original_calls == 1);
  std::printf("host_xdk_zlib_123_verify_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
