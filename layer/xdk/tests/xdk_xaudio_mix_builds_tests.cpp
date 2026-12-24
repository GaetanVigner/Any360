// End to end, one build a binary: XAudio's mix as a title's own code does it (its function and every function it
// calls, its recompiled statements made into a model by tools/ppc_model.py at build time, run through the PowerPC ABI
// on the title's image: its constants, its lock and its XMemSet's step global where the title has them) against the
// native (any360/xdk/xaudio_mix.h) with the build's vmaddfp (XDK_MIX_MADD, as tools/xaudio_bindings.py reads it from the
// title's code), on the random calls of xdk_xaudio_mix_tests: every byte but the function's own stack frame, r3, the
// control word and the kernel calls the same. The native with the other vmaddfp is run too, and the calls where it
// differs counted (the build's own must be 0).
//
//   xdk_xaudio_mix_builds_tests_<title> <the title's image.bin> [bench [runs]]
// With `bench`: a call of eight matrix entries mixed in (mode 0) timed on the native and on the title's code
// (xdk_xaudio_builds_bench.h), 16 calls a batch (`bench runs batch` sets it; 1 times each call on its own), at
// most 2000 batches a run and 60 s in all; with `bench-ramp`, where the ramp is bound, a ramp of 256 samples on its
// own, 32 calls a batch.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include <immintrin.h>

#include "xdk_test.h"
#include "xdk_xaudio_builds_bench.h"
#include "xdk_xaudio_mix_scenario.h"

#include "any360/xdk/xaudio_mix.h"

namespace xaudio_mix_test {
Kernel* g_kernel = nullptr;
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
#include XDK_MIX_HEADER
#include "vmaddfp_form.h"  // XDK_MIX_MADD, read from the title's generated code

namespace {

using namespace xaudio_mix_test;

constexpr uint32_t kImageBase = 0x82000000u;
constexpr uint32_t kLock = XDK_MIX_LOCK;
constexpr xdk::VectorMultiplyAdd kMadd = xdk::VectorMultiplyAdd::XDK_MIX_MADD;
constexpr xdk::VectorMultiplyAdd kOther =
    kMadd == xdk::VectorMultiplyAdd::kSplit ? xdk::VectorMultiplyAdd::kFused : xdk::VectorMultiplyAdd::kSplit;

std::vector<uint8_t> g_image;

// A side with the title's image at its base (after the scenario's own constants, which it overwrites).
struct TitleSide : Side {
  TitleSide() {
    guest.Commit(kImageBase, uint32_t(g_image.size()));
    std::memcpy(m.Host(kImageBase), g_image.data(), g_image.size());
    guest.Commit(kLock, 16);
  }
};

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
  XDK_MIX_FUNCTION(ctx, s.m);
  o.r3 = ctx.r3.u32;
  o.csr = ctx.fpscr.csr;
  _mm_setcsr(saved);
  o.accepted = true;
  o.log = k.log;
  return o;
}

Out Native(Side& s, const Call& c, xdk::VectorMultiplyAdd madd) {
  Out o;
  Kernel k;
  k.m = &s.m;
  xdk::XAudioMixPlan plan;
  const unsigned saved = _mm_getcsr();
  _mm_setcsr(c.csr);
  if (xdk::XAudioMixPlanned(s.m, c.r3, c.r4, c.r5, c.lock, true, plan, madd)) {
    o.csr = c.csr;
    o.accepted = xdk::XAudioMix(s.m, plan, kPcr, k, o.csr, o.r3);
  }
  _mm_setcsr(saved);
  o.log = k.log;
  return o;
}

// NaN payloads: where both sides hold a NaN, which NaN an add or a multiply of two NaNs gives depends on the order the
// compiler put its operands in (it commutes them), in the title's recompiled code as in the native, so two NaNs
// count as the same value; such calls and ramps are counted apart. Every other bit must be the same.
bool IsNaN(uint32_t v) { return (v & 0x7F800000u) == 0x7F800000u && (v & 0x007FFFFFu) != 0; }
uint64_t g_nan_payloads = 0;
bool SameUpToNaNs(const uint8_t* a, const uint8_t* b, size_t bytes, bool& nans, uint32_t base, uint32_t* where) {
  for (size_t i = 0; i < bytes; i += 4) {
    uint32_t x, y;
    std::memcpy(&x, a + i, 4);
    std::memcpy(&y, b + i, 4);
    if (x == y) continue;
    if (IsNaN(std::byteswap(x)) && IsNaN(std::byteswap(y))) {
      nans = true;
      continue;
    }
    if (where) *where = base + uint32_t(i);
    return false;
  }
  return true;
}
bool SameWorkUpToNaNs(const Side& a, const Side& b, uint32_t low_end, uint32_t high_begin, bool& nans,
                      uint32_t* where) {
  nans = false;
  return SameUpToNaNs(a.m.Host(kWork), b.m.Host(kWork), low_end - kWork, nans, kWork, where) &&
         SameUpToNaNs(a.m.Host(high_begin), b.m.Host(high_begin), kWorkEnd - high_begin, nans, high_begin, where);
}

#ifdef XDK_MIX_RAMP_BOUND
// The mix ramp (XAudioMixRamp, xaudio.h) on its own, against the title's (the mix's callee), in the build's form
// (XDK_MIX_RAMP_FORM): r3 the destination, r4 the source, r5 and r6 the gains and their step, r7 the samples; the
// work region but the stack (its r31 slot at r1 - 8 compared), r3-r11 and the vector registers the form leaves
// (form A: v0, v10-v13, and v1-v9, v29-v31 when it ran a group; form B: v0, v11-v13, v61-v63, and v1-v10, v30, v31
// when it ran a group) compared. False on a decline.
constexpr xdk::XAudioMixRampForm kRampForm = xdk::XAudioMixRampForm::XDK_MIX_RAMP_FORM;
uint64_t g_ramp_declined = 0;
bool Ramp(Side& original, Side& native, std::mt19937_64& rng, xdk::VectorMultiplyAdd madd, bool show) {
  const uint32_t samples = rng() % 5 == 0 ? uint32_t(rng() % 16) : uint32_t(rng() % 1100);
  const uint32_t dest = kDestinationSamples + 16 * uint32_t(rng() % 64) + (rng() % 4 == 0 ? 4 * uint32_t(rng() % 4) : 0);
  const uint32_t source = kSourceSamples + 16 * uint32_t(rng() % 64) + (rng() % 4 == 0 ? 4 * uint32_t(rng() % 4) : 0);
  const uint32_t gains = kMatrix + 16 * uint32_t(rng() % 8), step = kMatrix + 0x100 + 16 * uint32_t(rng() % 8);
  std::vector<uint8_t> work(kWorkEnd - kWork);
  for (size_t i = 0; i < work.size(); i += 4) {
    const uint32_t v = std::byteswap(SampleBits(rng, rng() % 16 == 0));
    std::memcpy(&work[i], &v, 4);
  }
  for (Side* s : {&original, &native}) std::memcpy(s->m.Host(kWork), work.data(), work.size());
  const uint64_t r31 = rng();
  xdk::VmxRegisters x;
  x.gpr[1] = kStack, x.gpr[3] = dest, x.gpr[4] = source, x.gpr[5] = gains, x.gpr[6] = step, x.gpr[7] = samples;
  x.gpr[31] = r31;
  const unsigned saved = _mm_getcsr();
  _mm_setcsr(saved | 0x8040);
  const bool accepted = xdk::XAudioMixRamp(native.m, x, madd, kRampForm);
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = kStack, ctx.r3.u64 = dest, ctx.r4.u64 = source, ctx.r5.u64 = gains, ctx.r6.u64 = step;
  ctx.r7.u64 = samples, ctx.r31.u64 = r31;
  ctx.fpscr.csr = saved | 0x8040;
  XDK_MIX_RAMP(ctx, original.m);
  _mm_setcsr(saved);
  if (!accepted) {
    ++g_ramp_declined;
    return false;
  }
  const bool groups = xdk::detail::MixRampGroups(samples) != 0;
  bool nans = false;
  const bool memory = SameWorkUpToNaNs(original, native, kStack - 0x1000, kStack - 8, nans, nullptr);
  bool same = memory;
  std::string registers;
  for (int r = 3; r <= 11; ++r) {
    if (ctx.Gpr(r).u64 != x.gpr[r]) registers += " r" + std::to_string(r);
  }
  const bool b = kRampForm == xdk::XAudioMixRampForm::kB;
  for (int v : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 29, 30, 31, 61, 62, 63}) {
    const bool always = b ? v == 0 || (v >= 11 && v <= 13) || v >= 61 : v == 0 || (v >= 10 && v <= 13);
    const bool group = b ? (v >= 1 && v <= 10) || v == 30 || v == 31 : (v >= 1 && v <= 9) || (v >= 29 && v <= 31);
    if (!always && !(groups && group)) continue;
    bool equal = true;
    for (int i = 0; i < 4; ++i) {
      const uint32_t p = ctx.Vr(v).u32[3 - i], q = v >= 61 ? x.vr61[v - 61][i] : x.vr[v][i];
      const bool both_nan = p != q && IsNaN(p) && IsNaN(q);
      nans = nans || both_nan;
      equal = equal && (p == q || both_nan);
    }
    if (!equal) registers += " v" + std::to_string(v);
  }
  same = memory && registers.empty();
  if (same && nans && show) ++g_nan_payloads;
  if (!same && show) {
    static int shown = 0;
    if (shown++ < 4) {
      std::printf("  ramp differs: samples %u, dest %08X, source %08X: memory %s, registers%s\n", samples, dest, source,
                  memory ? "same" : "differs", registers.empty() ? " same" : registers.c_str());
    }
  }
  if (!same && show) CHECK(false);
  return same;
}

#endif

std::vector<uint8_t> g_matrix_before;

bool Same(const Side& a, const Side& b, const Out& x, const Out& y, const char* what, bool show) {
  uint32_t where = 0;
  bool nans = false;
  const bool memory = SameWorkUpToNaNs(a, b, kStack - 0x1000, kStack, nans, &where) &&
                      std::memcmp(a.m.Host(kLock), b.m.Host(kLock), 16) == 0;
  const bool same = memory && x.r3 == y.r3 && x.csr == y.csr && x.log == y.log;
  if (same && nans && show) ++g_nan_payloads;
  if (!same && show) {
    static int shown = 0;
    if (shown++ < 8) {
      std::printf("  %s differs: ", what);
      if (!memory) {
        const uint32_t word = where & ~3u;
        std::printf("word %08X %08X / %08X; ", word, Get32(a.m, word), Get32(b.m, word));
      }
      std::printf("r3 %08X / %08X; csr %04X / %04X; kernel %s / %s\n", x.r3, y.r3, x.csr, y.csr, x.log.c_str(),
                  y.log.c_str());
      if (!memory && where >= kDestinationSamples && !g_matrix_before.empty()) {
        const uint32_t channel = (where - kDestinationSamples) >> 10, at = (where - kDestinationSamples) & 0x3FF;
        std::printf("    mode %u, entries %u; destination channel %u, sample %u, source word %08X\n",
                    *a.m.Host(kMix + 26), *a.m.Host(kMix + 16), channel, at / 4,
                    Get32(a.m, kSourceSamples + (where - kDestinationSamples)));
        for (uint32_t i = 0; i < *a.m.Host(kMix + 16) && 12 * i + 12 <= g_matrix_before.size(); ++i) {
          const uint8_t* e = g_matrix_before.data() + 12 * i;
          const auto be = [](const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; };
          std::printf("    entry %u: %u -> %u, now %08X, wanted %08X\n", i, e[0], e[1], be(e + 4), be(e + 8));
        }
      }
    }
  }
  return same;
}

}  // namespace

int main(int argc, char** argv) {
  if (!xdk::detail::HostHasFma()) {
    std::printf("xdk_xaudio_mix_builds_tests (%s): this host has no FMA3: the native declines every call\n",
                XDK_MIX_TITLE);
    return 0;
  }
  if (argc < 2) {
    std::printf("usage: %s <the title's image.bin>\n", argv[0]);
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  g_image.assign(std::istreambuf_iterator<char>(in), {});
  if (g_image.size() < 0x10000 || g_image.size() > 0x8000000) {
    std::printf("%s: not an image (%zu bytes)\n", argv[1], g_image.size());
    return 2;
  }
  TitleSide original, native, other;
#ifdef XDK_MIX_RAMP_BOUND
  if (argc > 2 && std::string(argv[2]) == "bench-ramp") {
    // A channel's 256 samples ramped in, on the native ramp and on the title's.
    std::mt19937_64 rng(11);
    std::vector<uint8_t> work(kWorkEnd - kWork);
    for (size_t i = 0; i < work.size(); i += 4) {
      const uint32_t v = std::byteswap(SampleBits(rng, false));
      std::memcpy(&work[i], &v, 4);
    }
    for (Side* s : {(Side*)&native, (Side*)&original}) std::memcpy(s->m.Host(kWork), work.data(), work.size());
    const unsigned saved = _mm_getcsr();
    _mm_setcsr(saved | 0x8040);
    const auto reset = [&](int) {};
    const int runs = argc > 3 ? std::atoi(argv[3]) : 5;
    const int result = xaudio_builds_bench::Bench(
        "XAudio mix ramp", XDK_MIX_TITLE, runs, 4000, reset,
        [&](int) {
          xdk::VmxRegisters x;
          x.gpr[1] = kStack, x.gpr[3] = kDestinationSamples, x.gpr[4] = kSourceSamples, x.gpr[5] = kMatrix;
          x.gpr[6] = kMatrix + 0x100, x.gpr[7] = 256;
          xdk::XAudioMixRamp(native.m, x, kMadd, kRampForm);
        },
        [&](int) {
          any360::xdk::ppc_model::Ctx ctx;
          ctx.r1.u64 = kStack, ctx.r3.u64 = kDestinationSamples, ctx.r4.u64 = kSourceSamples, ctx.r5.u64 = kMatrix;
          ctx.r6.u64 = kMatrix + 0x100, ctx.r7.u64 = 256;
          ctx.fpscr.csr = saved | 0x8040;
          XDK_MIX_RAMP(ctx, original.m);
        },
        32);
    _mm_setcsr(saved);
    return result;
  }
#endif
  if (argc > 2 && std::string(argv[2]) == "bench") {
    std::mt19937_64 rng(7);
    Call c;
    for (int tries = 0;; ++tries) {
      c = NewCall({&native}, rng, kLock, 0, 0, false);
      Put32(native.m, kMix + 16, 0x08000000u | (Get32(native.m, kMix + 16) & 0x00FFFFFFu));
      for (uint32_t i = 0; i < 8; ++i) *native.m.Host(kMatrix + 12 * i) = uint8_t(i % 2), *native.m.Host(kMatrix + 12 * i + 1) = uint8_t(i % 4);
      *native.m.Host(kSourceVoice + 21) = 2, *native.m.Host(kDestinationVoice + 21) = 4;
      xdk::XAudioMixPlan plan;
      if (xdk::XAudioMixPlanned(native.m, c.r3, c.r4, c.r5, c.lock, true, plan, kMadd) && !plan.error) break;
      if (tries > 100) return 1;
    }
    std::vector<uint8_t> work(native.m.Host(kWork), native.m.Host(kWorkEnd)), lock(native.m.Host(kLock), native.m.Host(kLock + 16));
    std::memcpy(original.m.Host(kWork), work.data(), work.size());
    const auto reset = [&](int) {
      for (Side* s : {(Side*)&native, (Side*)&original}) {
        std::memcpy(s->m.Host(kWork), work.data(), work.size());
        std::memcpy(s->m.Host(kLock), lock.data(), lock.size());
      }
    };
    const int runs = argc > 3 ? std::atoi(argv[3]) : 5;
    const int batch = std::clamp(argc > 4 ? std::atoi(argv[4]) : 16, 1, 64);
    return xaudio_builds_bench::Bench(
        "XAudio mix", XDK_MIX_TITLE, runs, 2000, reset, [&](int) { Native(native, c, kMadd); },
        [&](int) { Original(original, c); }, batch);
  }
  std::mt19937_64 rng(29);
  uint64_t compared = 0, errors = 0, other_differs = 0;
  for (int i = 0; i < 3000; ++i) {
    const int kind = i % 7 == 0 ? 2 : i % 3 == 0 ? 1 : 0;
    const uint32_t mode = i % 5 == 0 ? 2 : i % 3 == 0 ? 1 : 0;
    const Call c = NewCall({&original, &native, &other}, rng, kLock, kind, mode, i % 2 == 0);
    xdk::XAudioMixPlan plan;
    if (!xdk::XAudioMixPlanned(native.m, c.r3, c.r4, c.r5, c.lock, true, plan, kMadd)) continue;  // a trap
    g_matrix_before.assign(native.m.Host(kMatrix), native.m.Host(kMatrix + 12 * 64));
    const Out o = Original(original, c);
    const Out n = Native(native, c, kMadd);
    const Out x = Native(other, c, kOther);
    CHECK(n.accepted);
    CHECK(Same(original, native, o, n, "native", true));
    other_differs += !Same(original, other, o, x, "other", false);
    ++compared;
    errors += o.r3 != 0;
  }
  std::printf("  %s: calls compared with the title's code: %llu (%llu format errors); the native with the %s vmaddfp "
              "differs in %llu of them\n",
              XDK_MIX_TITLE, (unsigned long long)compared, (unsigned long long)errors,
              kOther == xdk::VectorMultiplyAdd::kSplit ? "split" : "fused", (unsigned long long)other_differs);
  CHECK(compared > 1000);
#ifdef XDK_MIX_RAMP_BOUND
  uint64_t ramps = 0, ramp_declined = 0, ramp_other_differs = 0;
  for (int i = 0; i < 2000; ++i) {
    std::mt19937_64 one(1000 + i), again(1000 + i);
    const uint64_t declined = g_ramp_declined;
    Ramp(original, native, one, kMadd, true);
    if (g_ramp_declined != declined) {
      ++ramp_declined;
      continue;
    }
    ++ramps;
    ramp_other_differs += !Ramp(original, other, again, kOther, false);
  }
  std::printf("  %s: mix ramps compared with the title's code: %llu (%llu declined); with the %s vmaddfp %llu differ\n",
              XDK_MIX_TITLE, (unsigned long long)ramps, (unsigned long long)ramp_declined,
              kOther == xdk::VectorMultiplyAdd::kSplit ? "split" : "fused", (unsigned long long)ramp_other_differs);
  CHECK(ramps > 1500);
#else
  std::printf("  %s: the mix ramp's form is not the native ramp's: it stays the title's own code (the mix native does "
              "its work)\n", XDK_MIX_TITLE);
#endif
  std::printf("  %s: calls and ramps the same but for which NaN a NaN operation gave: %llu\n", XDK_MIX_TITLE,
              (unsigned long long)g_nan_payloads);
  return xdk_test::Finish("xdk_xaudio_mix_builds_tests_" XDK_MIX_TITLE);
}
