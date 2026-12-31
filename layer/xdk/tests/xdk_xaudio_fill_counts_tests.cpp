// xdk::XAudioFill with 128 and 16384 floats against Need for Speed: Most Wanted's own two fills, modelled by
// tools/ppc_model.py at build time. Compared: every byte and f0. No signalling NaN is drawn: the recompiled lfs and
// stfs quiet it on the host.
// Control: the native given one round less.
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>

#include "any360/xdk/ppc_model.h"
#include "any360/xdk/xapi.h"
#include "any360/xdk/xaudio.h"

#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_xaudio_fill_counts_models.h"
#include "xdk_test.h"

namespace {

using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;
namespace title = any360::xdk::reference::nfsmw_xaudio_fill;

uint32_t Value(std::mt19937& rng, uint32_t i) {
  const uint32_t special[] = {0, 0x80000000, 0x3F800000, 0x7F800000, 0xFF800000, 0x00000001, 0x807FFFFF, 0x7FC00000};
  uint32_t bits = i < 8 ? special[i] : rng();
  if ((bits & 0x7F800000) == 0x7F800000 && (bits & 0x007FFFFF)) bits |= 0x00400000;
  return bits;
}

template <class Original>
void Check(xdk_test::Pair& pair, uint32_t floats, Original original, uint32_t cases) {
  std::mt19937 rng(floats);
  uint32_t different = 0, control = 0;
  for (uint32_t i = 0; i < 2 * cases; ++i) {
    const bool wrong = i >= cases;
    const uint32_t block = 0x1000 + 4 * (rng() % 4096);
    const uint32_t bits = Value(rng, i % cases);
    xdk::detail::StoreBig32(pair.a, block + 4, bits);
    xdk::detail::StoreBig32(pair.b, block + 4, bits);
    Ctx ctx{};
    ctx.r3.u64 = block;
    original(ctx, pair.b);
    uint32_t native = 0;
    CHECK(xdk::XAudioFill(pair.a, block, floats - (wrong ? 8 : 0), native));
    const bool same = pair.SameEverywhere() &&
                      std::bit_cast<uint64_t>(double(std::bit_cast<float>(native))) == ctx.f0.u64;
    (wrong ? control : different) += !same;
    pair.native = pair.model;
  }
  std::printf("%u floats: %u calls, %u different; control %u different\n", floats, cases, different, control);
  CHECK(!different);
  CHECK(control > cases / 2);
}

}  // namespace

int main() {
  xdk_test::Pair pair(0x828613B8);
  Check(pair, 128, [](Ctx& ctx, const xdk::Memory& m) { title::sub_828613B8(ctx, m); }, 200);
  Check(pair, 16384, [](Ctx& ctx, const xdk::Memory& m) { title::sub_828612E8(ctx, m); }, 40);
  return xdk_test::Finish("xdk_xaudio_fill_counts_tests");
}
