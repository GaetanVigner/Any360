// LzmaDec_DecodeReal through its handler (any360/host/xdk_natives.h, LzmaSdkDecodeReal). The title's own function is a
// stand-in that runs the native model (checked against Far Cry 3's code by xdk_lzma_decode_tests) and saves its
// registers. Native mode: the memory, r3 and r12 are the title's, its code not run; a call declined runs the title's
// code. Verify mode: 0 different when both do the same; 1 when the title's code writes another byte of the dictionary,
// of the structure or of the saved registers; its own result stands.
// Run: host_xdk_lzma_verify_tests
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include <windows.h>

#include "any360/host/xdk_natives.h"
#include "xdk_lzma_streams.h"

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
using any360::host::rexglue::GuestFunction;
namespace ax = any360::xdk;
namespace lz = any360::xdk::lzma;

constexpr uint32_t kDecoder = 0x1000, kStack = 0x8000, kProbs = 0x10000, kDic = 0x40000, kInput = 0x60000,
                   kArena = 0x80000, kSize = 1500;
std::vector<uint8_t> g_arena(kArena);
int g_original_calls = 0;
uint32_t g_wrong_at = 0;

void Put(uint32_t at, uint32_t v) { ax::detail::StoreBig32(g_memory, at, v); }

void Original(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  if (LzmaDecodeRealCall(ctx) && g_wrong_at) ++g_arena[g_wrong_at];
}

PPCContext Entry(uint32_t limit) {
  PPCContext ctx{};
  ctx.r1.u64 = kStack, ctx.r3.u64 = kDecoder, ctx.r4.u64 = limit, ctx.lr = 0x82001234;
  ctx.r14.u64 = 0x1111, ctx.r31.u64 = 0x2222;
  return ctx;
}

}  // namespace

int main() {
  g_memory.base = g_arena.data();
  g_memory.physical_offset = 0;
  xdk_lzma::Encoder encoder(3, 0, 2);
  for (uint32_t i = 0; encoder.data.size() < kSize; ++i) {
    if (i % 7 == 6 && encoder.data.size() + 8 <= kSize)
      encoder.Match(4, 8);
    else
      encoder.Literal(uint8_t('a' + i % 11));
  }
  encoder.Finish();
  const std::vector<uint8_t>& in = encoder.out;
  const uint32_t code = in[1] << 24 | in[2] << 16 | in[3] << 8 | in[4];
  const uint32_t words[][2] = {{lz::kLc, 3}, {lz::kLp, 0}, {lz::kPb, 2}, {lz::kProbs, kProbs}, {lz::kDic, kDic},
                               {lz::kBuf, kInput + 5}, {lz::kRange, 0xFFFFFFFF}, {lz::kCode, code},
                               {lz::kDicSize, kSize}, {lz::kReps, 1}, {lz::kReps + 4, 1}, {lz::kReps + 8, 1},
                               {lz::kReps + 12, 1}, {lz::kBufEnd, kInput + uint32_t(in.size())}};
  for (const auto& w : words) Put(kDecoder + w[0], w[1]);
  for (uint32_t i = 0; i < lz::Probs(3, 0); ++i) g_arena[kProbs + 2 * i] = 4;
  std::memcpy(&g_arena[kInput], in.data(), in.size());
  const std::vector<uint8_t> before = g_arena;

  g_mode = Mode::kNative;
  PPCContext own = Entry(kSize);
  CHECK(LzmaDecodeRealCall(own));
  const std::vector<uint8_t> expected = g_arena;
  CHECK(own.r3.u64 == 0 && !std::memcmp(&g_arena[kDic], encoder.data.data(), kSize));

  g_arena = before;
  PPCContext ctx = Entry(kSize);
  LzmaSdkDecodeReal(ctx, g_arena.data(), &Original);
  CHECK(g_original_calls == 0 && g_arena == expected && ctx.r3.u64 == own.r3.u64 && ctx.r12.u64 == own.r12.u64);

  g_mode = Mode::kVerify;
  for (const uint32_t at : {0u, kDic + 40, kDecoder + lz::kRange + 3, kStack - 9}) {
    g_arena = before;
    g_wrong_at = at, g_original_calls = 0;
    const Counters counted = GetCounters();
    ctx = Entry(kSize);
    LzmaSdkDecodeReal(ctx, g_arena.data(), &Original);
    const Counters now = GetCounters();
    CHECK(g_original_calls > 0 && now.verified == counted.verified + 1);
    CHECK(now.different == counted.different + (at ? 1 : 0));
    std::vector<uint8_t> stands = expected;
    if (at) ++stands[at];
    CHECK(g_arena == stands);
  }
  // A limit past the dictionary: declined, the title's own code.
  g_wrong_at = 0;
  g_mode = Mode::kNative;
  g_arena = before;
  g_original_calls = 0;
  ctx = Entry(kSize + 1);
  LzmaSdkDecodeReal(ctx, g_arena.data(), [](PPCContext&, uint8_t*) { ++g_original_calls; });
  CHECK(g_original_calls == 1 && g_arena == before);
  std::printf("host_xdk_lzma_verify_tests: %ld checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
