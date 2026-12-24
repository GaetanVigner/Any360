// Lionhead's dither and noise-shaping block through its binding (any360/host/engine_natives.h) on a guest space laid
// out as lionhead_noise_shaping_tests lays it out (lionhead_noise_shaping_harness.h), the title's own code a stand-in
// that runs the function's statements (the native with its fast samples off) and counts its calls. The native path:
// every register (volatile ones included) and every byte against the stand-in on a second space. Left to the title's
// code: a layout the native declines. Verify mode: 0 different for the stand-in, 1 for a stand-in that writes one byte
// wrong and 1 for one that leaves a volatile register different, the stand-in's results kept. The report's counts.
// Run: host_engine_lionhead_noise_tests
#include "any360/host/engine_natives.h"

#include <rex/cvar.h>

#include <cstdio>
#include <string>

#include "lionhead_noise_shaping_harness.h"

REXCVAR_DECLARE(bool, any360_xdk_verify);

namespace {

using namespace lionhead_noise_test;
namespace he = any360::host::rexglue::engines;
namespace ppm = any360::xdk::ppc_model;

lh::NoiseShapingBuild g_build;
Guest* g_space;
int g_original_calls = 0;
int g_spoil = 0;  // 1: a byte of the first output, 2: r7

void Original(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  lh::noise_shaping::g_force_statements = true;
  lh::NoiseShapeBlock(ctx, g_space->M(), g_build);
  lh::noise_shaping::g_force_statements = false;
  if (g_spoil == 1) ++g_space->base[ppm::Load32(g_space->M(), kOutPointers)];
  if (g_spoil == 2) ctx.r7.u64 ^= 1;
}

PPCContext ToPpc(const Ctx& c) {
  PPCContext p{};
  for (int n = 0; n < 32; ++n) {
    ppm::GprOf(p, n).u64 = const_cast<Ctx&>(c).Gpr(n).u64;
    ppm::FprOf(p, n).u64 = const_cast<Ctx&>(c).Fpr(n).u64;
  }
  const ppm::Cr* from[] = {&c.cr0, &c.cr1, &c.cr2, &c.cr3, &c.cr4, &c.cr5, &c.cr6, &c.cr7};
  PPCCRRegister* to[] = {&p.cr0, &p.cr1, &p.cr2, &p.cr3, &p.cr4, &p.cr5, &p.cr6, &p.cr7};
  for (int n = 0; n < 8; ++n) to[n]->lt = from[n]->lt, to[n]->gt = from[n]->gt, to[n]->eq = from[n]->eq, to[n]->so = from[n]->so;
  p.xer.so = c.xer.so, p.xer.ov = c.xer.ov, p.xer.ca = c.xer.ca;
  p.lr = c.lr, p.ctr.u64 = c.ctr.u64;
  p.fpscr.csr = c.fpscr.csr;
  return p;
}

bool SameRegisters(const PPCContext& a, const PPCContext& b) {
  for (int n = 0; n < 32; ++n) {
    if (ppm::GprOf(const_cast<PPCContext&>(a), n).u64 != ppm::GprOf(const_cast<PPCContext&>(b), n).u64) return false;
    if (ppm::FprOf(const_cast<PPCContext&>(a), n).u64 != ppm::FprOf(const_cast<PPCContext&>(b), n).u64) return false;
  }
  const PPCCRRegister* ca[] = {&a.cr0, &a.cr1, &a.cr2, &a.cr3, &a.cr4, &a.cr5, &a.cr6, &a.cr7};
  const PPCCRRegister* cb[] = {&b.cr0, &b.cr1, &b.cr2, &b.cr3, &b.cr4, &b.cr5, &b.cr6, &b.cr7};
  for (int n = 0; n < 8; ++n) {
    if (ca[n]->raw() != cb[n]->raw()) return false;
  }
  return a.xer.so == b.xer.so && a.xer.ov == b.xer.ov && a.xer.ca == b.xer.ca && a.lr == b.lr &&
         a.ctr.u64 == b.ctr.u64 && ((a.fpscr.csr ^ b.fpscr.csr) & ~0x3Fu) == 0;
}

// The call through the binding on `a`, the stand-in on `b`, both from the same layout.
void Compare(Guest& a, Guest& b, const Case& c, uint64_t seed, bool expect_original) {
  a.Clear(), b.Clear();
  Ctx ca, cb;
  LayOut(a, c, seed, ca);
  LayOut(b, c, seed, cb);
  PPCContext pa = ToPpc(ca), pb = ToPpc(cb);
  const uint32_t saved = _mm_getcsr();
  const int before = g_original_calls;
  _mm_setcsr(pa.fpscr.csr);
  g_space = &a;
  he::LionheadNoiseShapeBlock(pa, a.base, Original, g_build);
  CHECK((g_original_calls != before) == expect_original);
  _mm_setcsr(pb.fpscr.csr);
  g_space = &b;
  Original(pb, b.base);
  _mm_setcsr(saved);
  CHECK(SameRegisters(pa, pb));
  CHECK(MemoryDifference(a, b) == 0);
}

void NativePath(Guest& a, Guest& b) {
  he::Resolve(a.base);
  uint64_t seed = 1;
  for (int order : {0, 23, 31, 63}) {
    for (uint32_t count : {1u, 2u, 256u}) {
      Case c;
      c.order = order, c.count = count, c.channels = 2, c.flush = seed & 1;
      Compare(a, b, c, seed++, false);
    }
  }
  Case shaped_off;
  shaped_off.shaping = false;
  Compare(a, b, shaped_off, seed++, false);
  Case nine;  // more channels than the state holds: left to the title's code
  nine.channels = 9;
  Compare(a, b, nine, seed++, true);
  const he::Counts n = he::GetCounts(he::Function::kLionheadNoiseShapeBlock);
  CHECK(n.calls == 14);
  CHECK(n.declined == 1);
}

void VerifyPath(Guest& a, Guest& b) {
  REXCVAR_GET(any360_xdk_verify) = true;
  he::Resolve(a.base);
  Case c;
  for (int spoil : {0, 1, 2}) {
    g_spoil = spoil;
    const he::Counts before = he::GetCounts(he::Function::kLionheadNoiseShapeBlock);
    // Both sides spoiled the same way: the binding keeps the stand-in's results.
    Compare(a, b, c, 100 + spoil, true);
    const he::Counts after = he::GetCounts(he::Function::kLionheadNoiseShapeBlock);
    CHECK(after.verified - before.verified == 1);
    CHECK(after.different - before.different == (spoil ? 1u : 0u));
  }
  g_spoil = 0;
  REXCVAR_GET(any360_xdk_verify) = false;
  he::Resolve(a.base);
  const std::string report = he::TakeReport();
  CHECK(report.find("LionheadNoiseShapeBlock 17 calls") != std::string::npos);
}

}  // namespace

int main() {
  ReportFaults();
  Guest a, b;
  g_build = LayOutConstants(a);
  LayOutConstants(b);
  NativePath(a, b);
  VerifyPath(a, b);
  return Finish("host_engine_lionhead_noise_tests");
}
