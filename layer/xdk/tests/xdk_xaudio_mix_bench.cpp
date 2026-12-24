// XAudio's mix of one voice into another (any360/xdk/xaudio_mix.h) against the title's own code and against what the
// host cannot go below: nanoseconds a call for
//   - the reference: Crackdown's sub_82A4B7C8 as the recompiler writes it (with its callees, tools/ppc_model.py at
//     build time), called through the PowerPC ABI (r1, r3-r5, r13 set), its kernel imports the kernel of
//     xdk_xaudio_mix_scenario.h;
//   - the native: the plan, the lock through the same kernel, the work;
//   - the model (xaudio_mix_reference.h), printed apart;
//   - the call floor: an empty function taking the same call, plus the lock's own words and its four kernel calls and
//     the control word's two writes a mixing call needs (the vector unit's flush mode on, then back), with the
//     bench's own reset of the word after each call as the other sides have it;
//   - the work floor: the work no version can leave out, the native's own without its plan: the lock with its kernel
//     calls, each entry's gains read and its steps made with the flush mode off, the blocks mixed with it on, the
//     gain wanted stored, the lock given back (the plan made once, outside the timing: no address checked, no
//     overlap looked for);
//   - the samples floor, printed apart: each channel's samples alone through a hand-written AVX2 kernel on host
//     pointers (the byte swaps, the fused multiply-add or the multiply, the stores; the gains in registers; the flush
//     mode on around it).
// Bound = the larger of the call floor and the work floor. Native / bound, and reachable = reference / bound (below 100x, no native can
// reach 100x on that call). Before timing, each shape's first call runs on both sides from the same memory and is
// compared (every byte but the stack frame, r3, the control word); a difference fails the run.
// Shapes: a matrix of N entries (a stereo source into six channels, the entries cycling over the pairs), adding
// (mode 0) and overwriting (mode 2); no matrix, C channels added.
// Run: xdk_xaudio_mix_bench [repeats]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <immintrin.h>

#include "xdk_bench.h"
#include "xdk_xaudio_mix_scenario.h"

#include "any360/xdk/xaudio_mix.h"
#include "any360/xdk/xaudio_mix_reference.h"

namespace xaudio_mix_test {
// The kernel of the scenario without its log (the log's string would allocate).
struct QuietKernel {
  const xdk::Memory* m;
  uint32_t pcr = kPcr;
  uint32_t RaiseIrqlToDpcLevel() {
    const uint32_t old = *m->Host(pcr + kIrql);
    *m->Host(pcr + kIrql) = 2;
    return old;
  }
  void AcquireSpinLockAtRaisedIrql(uint32_t lock) { Put32(*m, lock, pcr); }
  void ReleaseSpinLockFromRaisedIrql(uint32_t lock) { Put32(*m, lock, 0); }
  void LowerIrql(uint32_t irql) { *m->Host(pcr + kIrql) = uint8_t(irql); }
};
QuietKernel* g_quiet = nullptr;
inline void Import(any360::xdk::ppc_model::Ctx& ctx, uint32_t ordinal) {
  switch (ordinal) {
    case 77: g_quiet->AcquireSpinLockAtRaisedIrql(ctx.r3.u32); break;
    case 133: ctx.r3.u64 = g_quiet->RaiseIrqlToDpcLevel(); break;
    case 137: g_quiet->ReleaseSpinLockFromRaisedIrql(ctx.r3.u32); break;
    case 179: g_quiet->LowerIrql(ctx.r3.u32); break;
    default: std::abort();
  }
}
}  // namespace xaudio_mix_test

#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) xaudio_mix_test::Import(ctx, ordinal)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xaudio_mix_original.h"

namespace {

using namespace xaudio_mix_test;

struct Shape {
  const char* name;
  const char* unit;
  uint32_t size;  // entries or channels
  uint32_t mode;
  bool matrix;
};

void Layout(Side& s, const Shape& shape) {
  const xdk::Memory& m = s.m;
  std::memset(m.Host(kWork), 0, kWorkEnd - kWork);
  *m.Host(kMix + 16) = uint8_t(shape.matrix ? shape.size : 0);
  Put32(m, kMix + 20, kMatrix);
  *m.Host(kMix + 25) = 6;
  *m.Host(kMix + 26) = uint8_t(shape.mode);
  for (uint32_t i = 0; shape.matrix && i < shape.size; ++i) {
    const uint32_t e = kMatrix + 12 * i;
    *m.Host(e) = uint8_t(i % 2);
    *m.Host(e + 1) = uint8_t(i % 6);
    Put32(m, e + 4, std::bit_cast<uint32_t>(0.001f));
    Put32(m, e + 8, std::bit_cast<uint32_t>(0.001f + 0.0001f * float(i)));
  }
  const uint32_t source_channels = shape.matrix ? 2 : shape.size, destination_channels = shape.matrix ? 6 : shape.size;
  for (uint32_t voice : {kSourceVoice, kDestinationVoice}) {
    const bool source = voice == kSourceVoice;
    *m.Host(voice + 13) = 8;
    Put32(m, voice + 16, 48000);
    *m.Host(voice + 21) = uint8_t(source ? source_channels : destination_channels);
    Put32(m, voice + 24, 48000);
    Put32(m, voice + 28, source ? kSourceSamples : kDestinationSamples);
  }
  for (uint32_t i = 0; i < 8 * 256; ++i) {
    Put32(m, kSourceSamples + 4 * i, std::bit_cast<uint32_t>(float(int(i % 97) - 48) / 64.0f));
    Put32(m, kDestinationSamples + 4 * i, std::bit_cast<uint32_t>(float(int(i % 89) - 44) / 64.0f));
  }
  Put32(m, kTitleLock, 0), Put32(m, kTitleLock + 4, 0), Put32(m, kTitleLock + 8, 0), Put32(m, kTitleLock + 12, 0);
}

constexpr uint32_t kCsr = 0x1F80;

NOINLINE uint32_t OriginalCall(const xdk::Memory& m) {
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = kStack;
  ctx.r3.u64 = kMix;
  ctx.r4.u64 = kSourceVoice + 8;
  ctx.r5.u64 = kDestinationVoice + 8;
  ctx.r13.u64 = kPcr;
  ctx.fpscr.csr = kCsr;
  any360::xdk::reference::xaudio_mix_original::sub_82A4B7C8(ctx, m);
  _mm_setcsr(kCsr);
  return ctx.r3.u32;
}

NOINLINE uint32_t NativeCall(const xdk::Memory& m) {
  xdk::XAudioMixPlan plan;
  uint32_t csr = kCsr, r3 = 0;
  if (!xdk::XAudioMixPlanned(m, kMix, kSourceVoice + 8, kDestinationVoice + 8, kTitleLock, true, plan)) std::abort();
  if (!xdk::XAudioMix(m, plan, kPcr, *g_quiet, csr, r3)) std::abort();
  _mm_setcsr(kCsr);
  return r3;
}

NOINLINE uint32_t ModelCall(const xdk::Memory& m) {
  uint32_t csr = kCsr;
  const uint32_t r3 = xdk::reference::XAudioMix(m, kMix, kSourceVoice + 8, kDestinationVoice + 8, kTitleLock, kPcr,
                                                *g_quiet, csr);
  _mm_setcsr(kCsr);
  return r3;
}

NOINLINE uint32_t EmptyCall(const xdk::Memory& m) {
  xdk::XAudioMixLock(m, kTitleLock, kPcr, *g_quiet);
  _mm_setcsr(kCsr | 0x8040);
  xdk::XAudioMixUnlock(m, kTitleLock, kPcr, *g_quiet);
  _mm_setcsr(kCsr);
  _mm_setcsr(kCsr);
  return 0;
}

// The work floor: the native's work under the lock, from a plan made beforehand.
NOINLINE uint32_t WorkFloor(const xdk::Memory& m, const xdk::XAudioMixPlan& plan) {
  uint32_t csr = kCsr;
  xdk::XAudioMixLock(m, kTitleLock, kPcr, *g_quiet);
  if (xdk::HostHasAvx2()) {
    xdk::detail::XAudioMixWorkAvx2<false>(m, plan, plan.mode, plan.entries, plan.matrix, csr);
  } else {
    xdk::detail::XAudioMixWorkAvx<false>(m, plan, plan.mode, plan.entries, plan.matrix, csr);
  }
  xdk::XAudioMixUnlock(m, kTitleLock, kPcr, *g_quiet);
  _mm_setcsr(kCsr);
  return csr;
}

// The samples floor: the channels' samples through the least the host must do with them.
__attribute__((target("avx2,fma"))) NOINLINE uint32_t SamplesFloor(const xdk::Memory& m, const Shape& shape) {
  const __m256i swap = _mm256_broadcastsi128_si256(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
  const uint32_t count = shape.size;
  _mm_setcsr(kCsr | 0x8040);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t to = shape.matrix ? i % 6 : i, from = shape.matrix ? i % 2 : i;
    uint8_t* d = m.Host(kDestinationSamples + (to << 10));
    const uint8_t* s = m.Host(kSourceSamples + (from << 10));
    __m256 g01 = _mm256_set1_ps(0.001f), g23 = _mm256_set1_ps(0.0011f);
    const __m256 step = _mm256_set1_ps(1e-7f);
    if (shape.mode == 0) {
      for (uint32_t k = 0; k < xdk::kXAudioMixBlock; k += 64) {
        const __m256 d01 = _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(d + k)), swap));
        const __m256 d23 = _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(d + k + 32)), swap));
        const __m256 s01 = _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(s + k)), swap));
        const __m256 s23 = _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(s + k + 32)), swap));
        _mm256_storeu_si256((__m256i*)(d + k), _mm256_shuffle_epi8(_mm256_castps_si256(_mm256_fmadd_ps(s01, g01, d01)), swap));
        _mm256_storeu_si256((__m256i*)(d + k + 32), _mm256_shuffle_epi8(_mm256_castps_si256(_mm256_fmadd_ps(s23, g23, d23)), swap));
        g01 = _mm256_add_ps(g01, step);
        g23 = _mm256_add_ps(g23, step);
      }
    } else {
      __m128 g = _mm_set1_ps(0.001f);
      const __m128 step4 = _mm_set1_ps(1e-7f);
      const __m128i swap128 = _mm256_castsi256_si128(swap);
      for (uint32_t k = 0; k < xdk::kXAudioMixBlock; k += 16) {
        const __m128 v = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(s + k)), swap128));
        _mm_storeu_si128((__m128i*)(d + k), _mm_shuffle_epi8(_mm_castps_si128(_mm_mul_ps(v, g)), swap128));
        g = _mm_add_ps(g, step4);
      }
    }
  }
  _mm_setcsr(kCsr);
  return 0;
}

template <class F>
double Time(F&& f, int calls) {
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  const auto t0 = std::chrono::steady_clock::now();
  uint32_t sink = 0;
  for (int i = 0; i < calls; ++i) sink += f();
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / calls;
  xdk_bench::g_sink = sink;
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
  xdk_bench::Allocated& a = xdk_bench::g_allocated;
  a.calls += uint64_t(calls), a.bytes += spent.bytes, a.count += spent.count;
  a.max_bytes_a_call = std::max(a.max_bytes_a_call, double(spent.bytes) / calls);
  return ns;
}

// Both sides once from the same memory: the same bytes, r3 and control word.
bool Check(const Shape& shape) {
  Side a, b;
  Layout(a, shape);
  Layout(b, shape);
  QuietKernel ka{&a.m}, kb{&b.m};
  g_quiet = &ka;
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = kStack, ctx.r3.u64 = kMix, ctx.r4.u64 = kSourceVoice + 8, ctx.r5.u64 = kDestinationVoice + 8;
  ctx.r13.u64 = kPcr, ctx.fpscr.csr = kCsr;
  _mm_setcsr(kCsr);
  any360::xdk::reference::xaudio_mix_original::sub_82A4B7C8(ctx, a.m);
  _mm_setcsr(kCsr);
  g_quiet = &kb;
  xdk::XAudioMixPlan plan;
  uint32_t csr = kCsr, r3 = 1;
  const bool taken = xdk::XAudioMixPlanned(b.m, kMix, kSourceVoice + 8, kDestinationVoice + 8, kTitleLock, true, plan) &&
                     xdk::XAudioMix(b.m, plan, kPcr, kb, csr, r3);
  _mm_setcsr(kCsr);
  return taken && SameMemory(a, b, kTitleLock) && r3 == ctx.r3.u32 && csr == ctx.fpscr.csr;
}

}  // namespace

int main(int argc, char** argv) {
  const int repeats = argc > 1 ? std::atoi(argv[1]) : 7;
  if (!xdk::detail::HostHasFma()) {
    std::printf("xdk_xaudio_mix_bench: this host has no FMA3: the native declines every call\n");
    return 0;
  }
  const Shape shapes[] = {
      {"XAudio mix", "entries", 1, 0, true},   {"XAudio mix", "entries", 2, 0, true},
      {"XAudio mix", "entries", 6, 0, true},   {"XAudio mix", "entries", 12, 0, true},
      {"XAudio mix overwrite", "entries", 2, 2, true}, {"XAudio mix overwrite", "entries", 6, 2, true},
      {"XAudio mix without a matrix", "channels", 1, 0, false},
      {"XAudio mix without a matrix", "channels", 2, 0, false},
      {"XAudio mix without a matrix", "channels", 6, 0, false}};
  std::printf("xdk_xaudio_mix_bench: crackdown's recompiled sub_82A4B7C8 against the native, fastest of %d runs\n",
              repeats);
  std::string models;
  const char* last = "";
  bool all_same = true;
  for (const Shape& shape : shapes) {
    const bool same = Check(shape);
    all_same = all_same && same;
    Side side;
    Layout(side, shape);
    QuietKernel quiet{&side.m};
    g_quiet = &quiet;
    _mm_setcsr(kCsr);
    const int calls = std::max(2000, 200000 / int(shape.size * 8));
    double original = 1e30, native = 1e30, model = 1e30, call = 1e30, work = 1e30, samples = 1e30;
    xdk::XAudioMixPlan plan;
    if (!xdk::XAudioMixPlanned(side.m, kMix, kSourceVoice + 8, kDestinationVoice + 8, kTitleLock, true, plan)) {
      std::abort();
    }
    for (int r = 0; r < repeats; ++r) {
      original = std::min(original, Time([&] { return OriginalCall(side.m); }, calls / 4));
      native = std::min(native, Time([&] { return NativeCall(side.m); }, calls));
      model = std::min(model, Time([&] { return ModelCall(side.m); }, calls / 16 + 1));
      call = std::min(call, Time([&] { return EmptyCall(side.m); }, calls));
      work = std::min(work, Time([&] { return WorkFloor(side.m, plan); }, calls));
      samples = std::min(samples, Time([&] { return SamplesFloor(side.m, shape); }, calls));
    }
    if (std::strcmp(last, shape.name) != 0) {
      std::printf("%s (%s), ns a call: reference -> native (speed), call floor, work floor, bound, native / bound, "
                  "reachable\n", shape.name, shape.unit);
      last = shape.name;
    }
    const double bound = std::max(call, work);
    std::printf("%10u | %10.2f -> %9.2f (%7.2fx) | %7.2f | %9.2f | %9.2f | %5.0f%% | %8.2fx%s\n", shape.size, original,
                native, original / native, call, work, bound, 100.0 * native / bound, original / bound,
                same ? "" : "  DIFFERENT");
    char line[256];
    std::snprintf(line, sizeof line, "model: %s, %u %s: %.2f ns (native %.2fx faster); samples floor %.2f ns\n",
                  shape.name, shape.size, shape.unit, model, model / native, samples);
    models += line;
  }
  std::printf("%s", models.c_str());
  xdk_bench::PrintAllocated("xdk_xaudio_mix_bench");
  return all_same ? 0 : 1;
}
