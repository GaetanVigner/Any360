// End to end: XAudio's mix as a title's own code does it (Crackdown's sub_82A4B7C8 and every function it calls, its
// recompiled statements made into a model by tools/ppc_model.py at build time, run through the PowerPC ABI: r1, r3-r5
// and r13 set, its constants and its lock at the build's addresses, its kernel imports the same kernel as the native's)
// against the native (any360/xdk/xaudio_mix.h) and the hand-written model (xaudio_mix_reference.h), on the same random
// calls as xdk_xaudio_mix_tests: every byte but the function's own stack frame, r3, the control word and the kernel
// calls the same. Built where the title's generated code is at hand.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

#include <immintrin.h>

#include "xdk_test.h"
#include "xdk_xaudio_mix_scenario.h"

#include "any360/xdk/xaudio_mix.h"
#include "any360/xdk/xaudio_mix_reference.h"

namespace xaudio_mix_test {
Kernel* g_kernel = nullptr;
// xboxkrnl's ordinals: KeAcquireSpinLockAtRaisedIrql 77, KeRaiseIrqlToDpcLevel 133, KeReleaseSpinLockFromRaisedIrql
// 137, KfLowerIrql 179.
inline void Import(any360::xdk::ppc_model::Ctx& ctx, uint32_t ordinal) {
  switch (ordinal) {
    case 77: g_kernel->AcquireSpinLockAtRaisedIrql(ctx.r3.u32); break;
    case 133: ctx.r3.u64 = g_kernel->RaiseIrqlToDpcLevel(); break;
    case 137: g_kernel->ReleaseSpinLockFromRaisedIrql(ctx.r3.u32); break;
    case 179: g_kernel->LowerIrql(ctx.r3.u32); break;
    default: std::abort();
  }
}
}  // namespace xaudio_mix_test

#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) xaudio_mix_test::Import(ctx, ordinal)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xaudio_mix_original.h"

namespace {

using namespace xaudio_mix_test;

struct Out {
  bool accepted = false;
  uint32_t r3 = 0, csr = 0;
  std::string log;
};

Out Original(Side& s, const Call& c) {
  Out o;
  Kernel k;
  k.m = &s.m;
  g_kernel = &k;
  const unsigned saved = _mm_getcsr();
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = kStack;
  ctx.r3.u64 = c.r3;
  ctx.r4.u64 = c.r4;
  ctx.r5.u64 = c.r5;
  ctx.r13.u64 = kPcr;
  ctx.fpscr.csr = c.csr;
  _mm_setcsr(c.csr);
  any360::xdk::reference::xaudio_mix_original::sub_82A4B7C8(ctx, s.m);
  o.r3 = ctx.r3.u32;
  o.csr = ctx.fpscr.csr;
  _mm_setcsr(saved);
  o.accepted = true;
  o.log = k.log;
  return o;
}

Out Native(Side& s, const Call& c) {
  Out o;
  Kernel k;
  k.m = &s.m;
  xdk::XAudioMixPlan plan;
  const unsigned saved = _mm_getcsr();
  _mm_setcsr(c.csr);
  if (xdk::XAudioMixPlanned(s.m, c.r3, c.r4, c.r5, c.lock, true, plan)) {
    o.csr = c.csr;
    o.accepted = xdk::XAudioMix(s.m, plan, kPcr, k, o.csr, o.r3);
  }
  _mm_setcsr(saved);
  o.log = k.log;
  return o;
}

Out Model(Side& s, const Call& c) {
  Out o;
  Kernel k;
  k.m = &s.m;
  const unsigned saved = _mm_getcsr();
  _mm_setcsr(c.csr);
  o.csr = c.csr;
  o.r3 = xdk::reference::XAudioMix(s.m, c.r3, c.r4, c.r5, c.lock, kPcr, k, o.csr);
  _mm_setcsr(saved);
  o.accepted = true;
  o.log = k.log;
  return o;
}

bool Same(const Side& a, const Side& b, const Out& x, const Out& y, const char* what) {
  uint32_t where = 0;
  const bool memory = SameMemory(a, b, kTitleLock, &where);
  const bool same = memory && x.r3 == y.r3 && x.csr == y.csr && x.log == y.log;
  if (!same) {
    static int shown = 0;
    if (shown++ < 8) {
      std::printf("  %s differs: ", what);
      if (!memory) std::printf("byte %08X %02X / %02X; ", where, *a.m.Host(where), *b.m.Host(where));
      std::printf("r3 %08X / %08X; csr %04X / %04X; kernel %s / %s\n", x.r3, y.r3, x.csr, y.csr, x.log.c_str(),
                  y.log.c_str());
    }
  }
  return same;
}

}  // namespace

int main() {
  if (!xdk::detail::HostHasFma()) {
    std::printf("xdk_xaudio_mix_original_tests: this host has no FMA3: the native declines every call\n");
    return 0;
  }
  Side original, native, model;
  std::mt19937_64 rng(29);
  uint64_t compared = 0, errors = 0;
  for (int i = 0; i < 3000; ++i) {
    const int kind = i % 7 == 0 ? 2 : i % 3 == 0 ? 1 : 0;
    const uint32_t mode = i % 5 == 0 ? 2 : i % 3 == 0 ? 1 : 0;
    const Call c = NewCall({&original, &native, &model}, rng, kTitleLock, kind, mode, i % 2 == 0);
    xdk::XAudioMixPlan plan;
    if (!xdk::XAudioMixPlanned(native.m, c.r3, c.r4, c.r5, c.lock, true, plan)) continue;  // a trap
    const Out o = Original(original, c);
    const Out n = Native(native, c);
    const Out m = Model(model, c);
    CHECK(n.accepted);
    CHECK(Same(original, native, o, n, "native"));
    CHECK(Same(original, model, o, m, "model"));
    ++compared;
    errors += o.r3 != 0;
  }
  std::printf("  calls compared with the title's code: %llu (%llu format errors)\n", (unsigned long long)compared,
              (unsigned long long)errors);
  // Samples that do not start on 16 bytes: the title's vector loads and stores drop the address's low bits. The
  // native declines every such call (a format error aside, returned before the samples are used); each one it takes
  // gives what the title's code gives.
  uint64_t misaligned = 0, misaligned_declined = 0;
  for (int i = 0; i < 400; ++i) {
    const int kind = i % 3 == 0 ? 1 : 0;
    const uint32_t mode = i % 2 ? 2 : 0;
    const Call c = NewCall({&original, &native}, rng, kTitleLock, kind, mode, false);
    const uint32_t voice = i % 4 < 2 ? kSourceVoice : kDestinationVoice;
    for (Side* s : {&original, &native}) Put32(s->m, voice + 28, Get32(s->m, voice + 28) + 4 * (1 + i % 3));
    xdk::XAudioMixPlan plan;
    if (!xdk::XAudioMixPlanned(native.m, c.r3, c.r4, c.r5, c.lock, true, plan)) {
      ++misaligned_declined;
      continue;
    }
    const Out o = Original(original, c);
    const Out n = Native(native, c);
    CHECK(Same(original, native, o, n, "native, misaligned samples"));
    ++misaligned;
  }
  CHECK(misaligned_declined + misaligned == 400 && misaligned_declined > 300);
  std::printf("  misaligned samples: %llu compared, %llu declined\n", (unsigned long long)misaligned,
              (unsigned long long)misaligned_declined);
  return xdk_test::Finish("xdk_xaudio_mix_original_tests");
}
