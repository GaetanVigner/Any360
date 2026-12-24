// Unit tests of XAudio's mix of one voice into another (any360/xdk/xaudio_mix.h) against its model
// (xaudio_mix_reference.h): random calls in the three modes, with a matrix, without one and with the same voice twice,
// the lock free or already the thread's, the flush mode on or off at entry and other rounding modes, gains and samples
// with denormals, infinities and NaNs (signalling ones too), ramps whose step is a denormal. Every accepted call must
// leave every byte (but the function's own stack frame), the value returned, the control word and the kernel calls
// as the model does, on the 128-bit and the 256-bit paths; a declined call must leave everything untouched and call
// nothing, and a call is declined only for the reasons the header gives.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include <immintrin.h>

#include "xdk_test.h"
#include "xdk_xaudio_mix_scenario.h"

#include "any360/xdk/xaudio_mix.h"
#include "any360/xdk/xaudio_mix_reference.h"

namespace {

using namespace xaudio_mix_test;

struct Out {
  bool accepted = false;
  uint32_t r3 = 0, csr = 0, mxcsr = 0;
  std::string log;
};

Out Native(Side& s, const Call& c, bool fill_step_16, xdk::HostSimd simd) {
  Out o;
  Kernel k;
  k.m = &s.m;
  xdk::XAudioMixPlan plan;
  const unsigned saved = _mm_getcsr();
  _mm_setcsr(c.csr);
  if (xdk::XAudioMixPlanned(s.m, c.r3, c.r4, c.r5, c.lock, fill_step_16, plan)) {
    o.csr = c.csr;
    o.accepted = xdk::XAudioMix(s.m, plan, kPcr, k, o.csr, o.r3, simd);
  }
  o.mxcsr = _mm_getcsr();
  _mm_setcsr(saved);
  o.log = k.log;
  CHECK(!k.blocked);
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
  o.accepted = true;
  o.mxcsr = _mm_getcsr();
  _mm_setcsr(saved);
  o.log = k.log;
  return o;
}

uint64_t g_paths[4] = {};
constexpr uint32_t kExceptionFlags = 0x3F;  // the control word's sticky flags: no part of the guest's state

void Compare(Side& native, Side& model, const Call& c, xdk::HostSimd simd) {
  const Out n = Native(native, c, true, simd);
  CHECK(n.accepted);
  if (!n.accepted) return;
  const Out m = Model(model, c);
  uint32_t where = 0;
  const bool same = SameMemory(native, model, c.lock, &where);
  CHECK(same);
  CHECK(n.r3 == m.r3);
  CHECK(n.csr == m.csr);
  CHECK((n.mxcsr & ~kExceptionFlags) == n.csr);
  CHECK(n.log == m.log);
  if (!same || n.r3 != m.r3 || n.csr != m.csr || n.log != m.log) {
    static int shown = 0;
    if (shown++ < 5) {
      std::printf("  differs: byte %08X native %02X model %02X; r3 %08X %08X; csr %04X %04X; kernel %s / %s\n", where,
                  *native.m.Host(where), *model.m.Host(where), n.r3, m.r3, n.csr, m.csr, n.log.c_str(), m.log.c_str());
    }
  }
}

void RandomCalls(xdk::HostSimd simd, int calls) {
  Side native, model;
  std::mt19937_64 rng(simd == xdk::HostSimd::kAvx2 ? 71 : 17);
  for (int i = 0; i < calls; ++i) {
    const int kind = i % 7 == 0 ? 2 : i % 3 == 0 ? 1 : 0;
    const uint32_t mode = i % 5 == 0 ? 2 : i % 3 == 0 ? 1 : 0;
    const Call c = NewCall({&native, &model}, rng, i % 2 ? kTitleLock : kOwnLock, kind, mode, i % 2 == 0);
    xdk::XAudioMixPlan plan;
    if (!xdk::XAudioMixPlanned(native.m, c.r3, c.r4, c.r5, c.lock, true, plan)) {
      // Only the format step's divisions by zero are declined on these layouts.
      CHECK(mode == 1);
      continue;
    }
    ++g_paths[plan.error ? 3 : kind];
    Compare(native, model, c, simd);
  }
}

// A declined call: nothing written, nothing called.
void Declined(const char* what, int kind, uint32_t mode, bool fill_step_16, void (*change)(Side&, Call&)) {
  Side native, untouched;
  std::mt19937_64 rng(3);
  int declined = 0;
  for (int i = 0; i < 40; ++i) {
    Call c = NewCall({&native, &untouched}, rng, kOwnLock, kind, mode, false);
    change(native, c);
    change(untouched, c);
    const Out n = Native(native, c, fill_step_16, xdk::HostSimd::kAuto);
    CHECK(!n.accepted);
    CHECK(n.log.empty());
    CHECK(SameMemory(native, untouched, kOwnLock));
    declined += !n.accepted;
  }
  std::printf("  declined (%s): %d of 40\n", what, declined);
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (!xdk::detail::HostHasFma()) {
    std::printf("xdk_xaudio_mix_tests: this host has no FMA3: the native declines every call\n");
    return 0;
  }
  RandomCalls(xdk::HostSimd::kSse, 3000);
  std::printf("  128-bit path: done\n");
  if (xdk::HostHasAvx2()) RandomCalls(xdk::HostSimd::kAvx2, 3000);
  std::printf("  calls compared: %llu with a matrix, %llu without, %llu the same voice twice, %llu format errors\n",
              (unsigned long long)g_paths[0], (unsigned long long)g_paths[1], (unsigned long long)g_paths[2],
              (unsigned long long)g_paths[3]);
  Declined("no source voice", 0, 0, true, [](Side&, Call& c) { c.r4 = 0; });
  Declined("no destination voice", 0, 0, true, [](Side&, Call& c) { c.r5 = 0; });
  Declined("destination over the source", 1, 0, true, [](Side& s, Call&) {
    Put32(s.m, kSourceVoice + 28, kDestinationSamples + 512);
    *s.m.Host(kSourceVoice + 21) = 2;
    *s.m.Host(kDestinationVoice + 21) = 2;
  });
  Declined("matrix over the destination", 0, 0, true, [](Side& s, Call&) {
    Put32(s.m, kMix + 20, kDestinationSamples);
    *s.m.Host(kDestinationVoice + 21) = 4;
  });
  Declined("matrix in the GPU's registers", 0, 0, true, [](Side& s, Call&) { Put32(s.m, kMix + 20, 0x7F000000); });
  Declined("a rate of 0 in the format step", 0, 1, true, [](Side& s, Call&) { Put32(s.m, kDestinationVoice + 24, 0); });
  Declined("a capacity rate of 0", 0, 1, true, [](Side& s, Call&) { Put32(s.m, kDestinationVoice + 16, 0); });
  Declined("a rate over 48 kHz", 0, 1, true, [](Side& s, Call&) {
    Put32(s.m, kDestinationVoice + 24, 96000);
    Put32(s.m, kDestinationVoice + 16, 48000);
  });
  Declined("a clear without XMemSet's step of 16", 0, 2, false, [](Side&, Call&) {});
  Declined("the lock in the GPU's registers", 0, 0, true, [](Side&, Call& c) { c.lock = 0x7F000010; });
  Declined("source samples off 16 bytes", 0, 0, true, [](Side& s, Call&) {
    Put32(s.m, kSourceVoice + 28, Get32(s.m, kSourceVoice + 28) + 8);
  });
  Declined("destination samples off 16 bytes", 0, 2, true, [](Side& s, Call&) {
    Put32(s.m, kDestinationVoice + 28, Get32(s.m, kDestinationVoice + 28) + 4);
  });
  return xdk_test::Finish("xdk_xaudio_mix_tests");
}
