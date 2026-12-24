// Lionhead's Huffman image decoders through their binding (any360/host/engine_natives.h) on a guest space laid out as
// lionhead_huffman_image_tests lays it out (lionhead_huffman_harness.h), the title's own code a stand-in that runs the
// reference model and counts its calls. The native path: every byte against the model, the flush mode the alpha
// decoder's level setup leaves. Left to the title's code, memory untouched by the native: a call whose caller reads the
// r5 the decoder leaves, a call from an unknown return address, a layout the native declines. Verify mode: 0 different
// for the model, 1 for a stand-in that writes one byte wrong, the stand-in's bytes kept. The report's counts.
// Run: host_engine_lionhead_tests
#include "any360/host/engine_natives.h"

#include <rex/cvar.h>

#include <cstdio>
#include <memory>
#include <string>

#include "lionhead_huffman_harness.h"

REXCVAR_DECLARE(bool, any360_xdk_verify);

namespace {

using namespace lionhead_test;
namespace he = any360::host::rexglue::engines;

constexpr uint32_t kEntries = kGlobals + 0x3000;
constexpr he::LionheadHuffmanBuild kBuild{kSyntheticBuild, {0x82000100, 0x82000200, 0x82000300, 0x82000400}, 308,
                                          (1u << 3) | (1u << 4) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 9)};

Side* g_side;
Side* g_expected;
int g_original_calls = 0;
bool g_spoil = false;

void OriginalDxt1(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  lh::reference::GuestBits src{&g_side->m, ctx.r3.u32};
  lh::reference::HuffmanDxt1Image(g_side->m, kSyntheticBuild, ctx.r1.u32, src, ctx.r4.u32, ctx.r7.u32, ctx.r8.u32,
                                  ctx.r9.u32, ctx.r10.u32);
  if (g_spoil) ++*g_side->At(ctx.r4.u32 + 3);
  ctx.r5.u64 = 0x1234;
}
void OriginalAlpha(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  lh::reference::GuestBits src{&g_side->m, ctx.r3.u32};
  lh::reference::HuffmanAlphaImage(g_side->m, kSyntheticBuild, ctx.r1.u32, src, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                   ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
  ctx.fpscr.disableFlushMode();
}

PPCContext Registers(const Dxt1Call& c, uint32_t lr) {
  PPCContext ctx{};
  ctx.r1.u64 = c.r1, ctx.r3.u64 = c.r3, ctx.r4.u64 = c.r4, ctx.r7.u64 = c.r7, ctx.r8.u64 = c.r8;
  ctx.r9.u64 = c.r9, ctx.r10.u64 = c.r10, ctx.r19.u64 = kEntries, ctx.r20.u64 = 1, ctx.lr = lr;
  ctx.fpscr.csr = ctx.fpscr.getcsr();
  return ctx;
}
PPCContext Registers(const AlphaCall& c, uint32_t lr) {
  PPCContext ctx{};
  ctx.r1.u64 = c.r1, ctx.r3.u64 = c.r3, ctx.r4.u64 = c.r4, ctx.r5.u64 = c.r5, ctx.r6.u64 = c.r6, ctx.r7.u64 = c.r7;
  ctx.r8.u64 = c.r8, ctx.r9.u64 = c.r9, ctx.r19.u64 = kEntries, ctx.r20.u64 = 1, ctx.lr = lr;
  ctx.fpscr.csr = ctx.fpscr.getcsr();
  return ctx;
}

// A colour call's memory on both sides; the expected side run by the model.
Dxt1Call PrepareDxt1(uint32_t seed) {
  std::mt19937 rng(seed);
  Randomize(*g_side, seed);
  SyntheticGlobals(*g_side, rng);
  Dxt1Call c;
  c.width = 32, c.height = 16, c.r7 = 8, c.r8 = 64;
  PlaceDxt1(*g_side, rng, c);
  Copy(*g_expected, *g_side);
  MakeDxt1(*g_expected, rng, kSyntheticBuild, c, Weights::kTypical).Write(*g_side, c.r3, seed);
  g_side->Put32(c.r1 + 308, 2);
  g_side->Put32(kEntries + 12, 5);
  Copy(*g_expected, *g_side);
  return c;
}
AlphaCall PrepareAlpha(uint32_t seed) {
  std::mt19937 rng(seed);
  Randomize(*g_side, seed);
  SyntheticGlobals(*g_side, rng);
  AlphaCall c;
  c.r6 = 32, c.r7 = 16, c.r5 = 2, c.r8 = 8, c.r9 = 64;
  PlaceAlpha(*g_side, rng, c, kSyntheticBuild);
  Copy(*g_expected, *g_side);
  MakeAlpha(*g_expected, rng, kSyntheticBuild, c, Weights::kTypical).Write(*g_side, c.r3, seed);
  Copy(*g_expected, *g_side);
  return c;
}
void ExpectModel(const Dxt1Call& c) {
  lh::reference::GuestBits src{&g_expected->m, c.r3};
  lh::reference::HuffmanDxt1Image(g_expected->m, kSyntheticBuild, c.r1, src, c.r4, c.r7, c.r8, c.r9, c.r10);
}

void NativeMode() {
  he::Resolve(g_side->guest.base);
  // Colour: native, every byte the model's, the title's code not called.
  {
    const Dxt1Call c = PrepareDxt1(11);
    ExpectModel(c);
    PPCContext ctx = Registers(c, kBuild.returns[0]);
    g_original_calls = 0;
    he::LionheadHuffmanDxt1Image(ctx, g_side->guest.base, OriginalDxt1, kBuild);
    CHECK(g_original_calls == 0);
    CHECK(Same(*g_side, *g_expected, "binding, colour: native / model"));
  }
  // Alpha: native, and the flush mode cleared as the level setup clears it.
  {
    const AlphaCall c = PrepareAlpha(12);
    lh::reference::GuestBits src{&g_expected->m, c.r3};
    lh::reference::HuffmanAlphaImage(g_expected->m, kSyntheticBuild, c.r1, src, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9);
    PPCContext ctx = Registers(c, kBuild.returns[1]);
    const uint32_t host = ctx.fpscr.getcsr();
    ctx.fpscr.enableFlushModeUnconditional();
    g_original_calls = 0;
    he::LionheadHuffmanAlphaImage(ctx, g_side->guest.base, OriginalAlpha, kBuild);
    CHECK(g_original_calls == 0);
    CHECK((ctx.fpscr.csr & PPCFPSCRRegister::FlushMask) == 0);
    CHECK((ctx.fpscr.getcsr() & PPCFPSCRRegister::FlushMask) == 0);
    ctx.fpscr.setcsr(host);
    CHECK(Same(*g_side, *g_expected, "binding, alpha: native / model"));
  }
  // The caller reads r5 (its loop's first pass, format 2, a second entry of type 5): the title's code, which leaves
  // its own r5.
  {
    const Dxt1Call c = PrepareDxt1(13);
    PPCContext ctx = Registers(c, kBuild.returns[2]);
    ctx.r20.u64 = 0;
    CHECK(he::LionheadHuffmanCallerReadsR5(g_side->m, ctx, kBuild));
    g_original_calls = 0;
    he::LionheadHuffmanDxt1Image(ctx, g_side->guest.base, OriginalDxt1, kBuild);
    CHECK(g_original_calls == 1);
    CHECK(ctx.r5.u64 == 0x1234);
    ExpectModel(c);
    CHECK(Same(*g_side, *g_expected, "binding, r5 read: title's code / model"));
    // The same call with an entry type the caller does not switch on r5 for, a format of 0, its second pass: native.
    for (int k = 0; k < 3; ++k) {
      PPCContext other = Registers(c, kBuild.returns[2]);
      other.r20.u64 = k == 2 ? 1 : 0;
      Side probe;
      Copy(probe, *g_side);
      g_side->Put32(kEntries + 12, k == 0 ? 3 : 5);
      g_side->Put32(c.r1 + 308, k == 1 ? 0 : 2);
      CHECK(!he::LionheadHuffmanCallerReadsR5(g_side->m, other, kBuild));
      Copy(*g_side, probe);
    }
  }
  // An unknown return address: the title's code.
  {
    const Dxt1Call c = PrepareDxt1(14);
    PPCContext ctx = Registers(c, 0x82000500);
    g_original_calls = 0;
    he::LionheadHuffmanDxt1Image(ctx, g_side->guest.base, OriginalDxt1, kBuild);
    CHECK(g_original_calls == 1);
  }
  // The image over the stream: the native declines before writing anything, the title's code runs.
  {
    Dxt1Call c = PrepareDxt1(15);
    lh::huffman::Ranges plan;
    CHECK(lh::HuffmanDxt1Image(g_side->m, kSyntheticBuild, c.r1, c.r3, c.r4, c.r7, c.r8, c.r9, c.r10, &plan));
    Move(c, PlanOf(plan, c.r3), Placement::kOverlap);
    Copy(*g_expected, *g_side);
    CHECK(!lh::HuffmanDxt1Image(g_side->m, kSyntheticBuild, c.r1, c.r3, c.r4, c.r7, c.r8, c.r9, c.r10));
    CHECK(Same(*g_side, *g_expected, "binding, overlap: declined, untouched"));
    PPCContext ctx = Registers(c, kBuild.returns[0]);
    g_original_calls = 0;
    he::LionheadHuffmanDxt1Image(ctx, g_side->guest.base, OriginalDxt1, kBuild);
    CHECK(g_original_calls == 1);
  }
  const he::Counts dxt1 = he::GetCounts(he::Function::kLionheadHuffmanDxt1Image);
  CHECK(dxt1.calls == 4 && dxt1.declined == 3 && dxt1.verified == 0);
  const std::string report = he::TakeReport();
  std::printf("  %s\n", report.c_str());
  CHECK(report.find("LionheadHuffmanDxt1Image 4 calls, 3 left to its own code (2 for its caller, 1 declined") !=
        std::string::npos);
  CHECK(report.find("LionheadHuffmanAlphaImage 1 calls, 0 left") != std::string::npos);
  CHECK(he::TakeReport().empty());
}

void VerifyMode() {
  REXCVAR_GET(any360_xdk_verify) = true;
  he::Resolve(g_side->guest.base);
  for (const bool spoil : {false, true}) {
    const Dxt1Call c = PrepareDxt1(21);
    ExpectModel(c);
    if (spoil) ++*g_expected->At(c.r4 + 3);
    PPCContext ctx = Registers(c, kBuild.returns[0]);
    g_spoil = spoil, g_original_calls = 0;
    he::LionheadHuffmanDxt1Image(ctx, g_side->guest.base, OriginalDxt1, kBuild);
    g_spoil = false;
    CHECK(g_original_calls == 1);
    CHECK(ctx.r5.u64 == 0x1234);
    CHECK(Same(*g_side, *g_expected, spoil ? "verify: the title's wrong byte kept" : "verify: the title's bytes"));
    const he::Counts n = he::GetCounts(he::Function::kLionheadHuffmanDxt1Image);
    CHECK(n.verified == (spoil ? 2u : 1u));
    CHECK(n.different == (spoil ? 1u : 0u));
  }
  {
    const AlphaCall c = PrepareAlpha(22);
    PPCContext ctx = Registers(c, kBuild.returns[3]);
    const uint32_t host = ctx.fpscr.getcsr();
    ctx.fpscr.enableFlushModeUnconditional();
    he::LionheadHuffmanAlphaImage(ctx, g_side->guest.base, OriginalAlpha, kBuild);
    ctx.fpscr.setcsr(host);
    const he::Counts n = he::GetCounts(he::Function::kLionheadHuffmanAlphaImage);
    CHECK(n.verified == 1 && n.different == 0);
  }
  std::printf("  %s\n", he::TakeReport().c_str());
  REXCVAR_GET(any360_xdk_verify) = false;
}

}  // namespace

int main() {
  ReportFaults();
  auto side = std::make_unique<Side>(), expected = std::make_unique<Side>();
  g_side = side.get(), g_expected = expected.get();
  NativeMode();
  VerifyMode();
  return Finish("host_engine_lionhead_tests");
}
