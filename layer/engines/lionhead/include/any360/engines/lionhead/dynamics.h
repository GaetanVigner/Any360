// Lionhead engine (2008 build), lhaudio's dynamics processor (82C5F810 in Fable II): its two hottest callees, native.
//
// Envelope (82C613D0): r3 an envelope follower, r4 the channels' sample pointers, r5 the output, r6 the sample count.
// The follower (32 bytes): +0 the channel count, +8 the detector (0 the largest magnitude, 2 the largest value, 1 the
// mean square: the sum of squares times one over the channel count), +16 the attack, +24 the release, +28 the
// envelope. For each sample: the detector over the channels (starting from 0.0f), then the envelope moves toward it,
// env + (d - env) * k with k the attack when d is above it and the release otherwise; under the floor it is 0.0f.
// Each sample's envelope goes to the output.
//
// Clamp (82C5F2D8): f1 the limit, r3 the channels' sample pointers, r4 the channel count, r5 the sample count. Each
// sample under -limit becomes -limit, each over limit becomes limit (a NaN stays).
//
// Both run the function's own statements (made by tools/ppc_model.py from the recompiled code, the constants'
// addresses taken from the build) on the caller's context, so the registers come out as the title's code leaves
// them; the samples of a call but its last go through a fast path first, and the last sample runs through the
// statements, which leave the registers. The arithmetic is the statements': a single's subtraction or product
// computed in double then rounded to single, the multiply-adds computed in double (a product of two singles is exact
// in a double, so the double sum rounded once is the fused result) then rounded to single, the compares on the
// singles' doubles. The envelope's fast path stops before a sample whose detector, step or result is not finite (a NaN
// or an infinity); the statements take it.
#pragma once

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <emmintrin.h>

#include "any360/xdk/crt.h"
#include "any360/xdk/ppc_model.h"

namespace any360::engines::lionhead {

using xdk::Memory;

// Where a build keeps the constants the two functions read.
struct DynamicsBuild {
  uint32_t floor = 0;       // a double: an envelope under it is 0.0f
  uint32_t zero_float = 0;  // 0.0f: where the detector starts, the envelope under the floor
  uint32_t one = 0;         // 1.0 (a double): the mean square's numerator
};

namespace dynamics {

using xdk::ppc_model::Load32;
using xdk::ppc_model::Load64;
using xdk::ppc_model::Reg;
using xdk::ppc_model::Store32;
using xdk::ppc_model::Store64;

inline constexpr int32_t kMaxChannels = 64;
inline constexpr uint32_t kMaxSamples = 0x00100000;
inline constexpr uint32_t kFollowerBytes = 32;
inline constexpr uint32_t kBatch = 64;
// Calls with fewer samples than this (the envelope's count, the clamp's samples a channel) run the function's own
// statements straight away, with no plan check: they read and write memory as the title's code does. Set from the
// bench (the count where the fast path starts to win).
inline constexpr int32_t kEnvelopeStatementsBelow = 4;
inline constexpr int32_t kClampStatementsBelow = 4;

inline std::atomic<uint64_t> g_fast_samples{0};
inline std::atomic<bool> g_force_statements{false};

inline int64_t High(uint32_t address) { return int64_t(int32_t((address + 0x8000u) & 0xFFFF0000u)); }
inline bool Finite(float v) { return (std::bit_cast<uint32_t>(v) & 0x7F800000u) != 0x7F800000u; }
inline float LoadF(const Memory& m, uint32_t at) { return std::bit_cast<float>(Load32(m, at)); }
inline void StoreF(const Memory& m, uint32_t at, float v) { Store32(m, at, std::bit_cast<uint32_t>(v)); }

// Four big-endian words to the host's order and back (the same swap).
inline __m128i Swap(__m128i v) {
  v = _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8));
  return _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, 0xB1), 0xB1);
}
inline __m128 LoadFloats(const Memory& m, uint32_t at) {
  return _mm_castsi128_ps(Swap(_mm_loadu_si128(reinterpret_cast<const __m128i*>(m.Host(at)))));
}

struct Span {
  uint32_t at = 0, size = 0;
};
inline bool Overlap(Span a, Span b) {
  return a.size && b.size && uint64_t(a.at) < uint64_t(b.at) + b.size && uint64_t(b.at) < uint64_t(a.at) + a.size;
}

}  // namespace dynamics

// Whether an Envelope call can run here: the follower, the pointer array, every channel's samples, the output, the
// constants and the 8 bytes the mean square's count goes through (16 under r1) are plain memory, the channel count is 0 to 64 and the sample count under 2^20. `fast` says whether its
// fast path may take samples: the output and the follower overlap no channel's samples, the output does not overlap
// the follower or the pointer array.
inline bool EnvelopePlanned(const Memory& m, const DynamicsBuild& build, uint32_t r1, uint32_t r3, uint32_t r4,
                            uint32_t r5, uint32_t r6, bool* fast = nullptr) {
  using namespace dynamics;
  if (r1 < 16 || !xdk::IsPlainMemory(r1 - 16, 8) || !xdk::IsPlainMemory(r3, kFollowerBytes) || !xdk::IsPlainMemory(build.floor, 8) ||
      !xdk::IsPlainMemory(build.zero_float, 4) || !xdk::IsPlainMemory(build.one, 8)) {
    return false;
  }
  const int32_t samples = int32_t(r6), channels = int32_t(Load32(m, r3));
  if (samples <= 0) return true;
  if (uint32_t(samples) > kMaxSamples || channels > kMaxChannels) return false;
  const Span out{r5, 4 * uint32_t(samples)}, follower{r3, kFollowerBytes};
  if (!xdk::IsPlainMemory(r5, out.size)) return false;
  bool apart = !Overlap(out, follower);
  if (channels > 0) {
    if (!xdk::IsPlainMemory(r4, 4 * uint32_t(channels))) return false;
    apart = apart && !Overlap(out, {r4, 4 * uint32_t(channels)});
    for (int32_t c = 0; c < channels; ++c) {
      const Span in{Load32(m, r4 + 4 * c), out.size};
      if (!xdk::IsPlainMemory(in.at, in.size)) return false;
      apart = apart && !Overlap(in, out) && !Overlap(in, follower);
    }
  }
  if (fast) *fast = apart;
  return true;
}

// Whether a Clamp call can run here: the pointer array and every channel's samples are plain memory, at most 64
// channels, under 2^20 samples.
inline bool ClampPlanned(const Memory& m, uint32_t r3, uint32_t r4, uint32_t r5) {
  using namespace dynamics;
  const int32_t channels = int32_t(r4), samples = int32_t(r5);
  if (channels <= 0) return true;
  if (channels > kMaxChannels || !xdk::IsPlainMemory(r3, 4 * uint32_t(channels))) return false;
  if (samples <= 0) return true;
  if (uint32_t(samples) > kMaxSamples) return false;
  for (int32_t c = 0; c < channels; ++c) {
    if (!xdk::IsPlainMemory(Load32(m, r3 + 4 * c), 4 * uint32_t(samples))) return false;
  }
  return true;
}

namespace dynamics {

// The detector of samples [first, first + count) (byte offsets from each channel's pointer), into d.
inline void Detect(const Memory& m, uint32_t pointers, int32_t channels, int32_t mode, float zero, float scale,
                   uint32_t first, uint32_t count, float* d) {
  uint32_t i = 0;
  if (mode != 1) {
    const __m128 z = _mm_set1_ps(zero), sign = _mm_set1_ps(-0.0f);
    for (; i + 4 <= count; i += 4) {
      __m128 cur = z;
      for (int32_t c = 0; c < channels; ++c) {
        __m128 x = LoadFloats(m, Load32(m, pointers + 4 * c) + first + 4 * i);
        if (mode == 0) x = _mm_or_ps(_mm_andnot_ps(_mm_cmplt_ps(x, z), x), _mm_and_ps(_mm_cmplt_ps(x, z), _mm_xor_ps(x, sign)));
        cur = _mm_max_ps(x, cur);
      }
      _mm_storeu_ps(d + i, cur);
    }
    for (; i < count; ++i) {
      float cur = zero;
      for (int32_t c = 0; c < channels; ++c) {
        float x = LoadF(m, Load32(m, pointers + 4 * c) + first + 4 * i);
        if (mode == 0 && x < zero) x = -x;
        if (x > cur) cur = x;
      }
      d[i] = cur;
    }
    return;
  }
  for (; i + 2 <= count; i += 2) {
    __m128d acc = _mm_set1_pd(double(zero));
    for (int32_t c = 0; c < channels; ++c) {
      const uint32_t at = Load32(m, pointers + 4 * c) + first + 4 * i;
      const __m128d x = _mm_set_pd(double(LoadF(m, at + 4)), double(LoadF(m, at)));
      acc = _mm_cvtps_pd(_mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(x, x), acc)));
    }
    _mm_storel_pi(reinterpret_cast<__m64*>(d + i), _mm_cvtpd_ps(_mm_mul_pd(_mm_set1_pd(double(scale)), acc)));
  }
  for (; i < count; ++i) {
    double acc = double(zero);
    for (int32_t c = 0; c < channels; ++c) {
      const double x = double(LoadF(m, Load32(m, pointers + 4 * c) + first + 4 * i));
      acc = double(float(x * x + acc));
    }
    d[i] = float(double(scale) * acc);
  }
}

// The envelope's fast path at the top of a sample (r9 its byte offset, r6 the samples left, the follower at r3):
// the samples but the last, while each is finite; returns how many it took (memory as the statements leave it).
template <class C>
inline uint32_t EnvelopeSamples(C& ctx, const Memory& m, const DynamicsBuild& build, int32_t mode) {
  if (g_force_statements.load(std::memory_order_relaxed)) return 0;
  const uint32_t r3 = ctx.r3.u32, left = ctx.r6.u32 - 1;
  const int32_t channels = int32_t(Load32(m, r3));
  const float zero = LoadF(m, build.zero_float), attack = LoadF(m, r3 + 16), release = LoadF(m, r3 + 24);
  const double floor = std::bit_cast<double>(Load64(m, build.floor));
  float scale = 0.0f;
  if (mode == 1) scale = float(std::bit_cast<double>(Load64(m, build.one)) / double(int64_t(channels)));
  if (!Finite(attack) || !Finite(release) || !Finite(zero) || (mode == 1 && !Finite(scale))) return 0;
  float env = LoadF(m, r3 + 28);
  if (!Finite(env)) return 0;
  const uint32_t out = ctx.r5.u32;
  uint32_t done = 0;
  float d[kBatch];
  while (done < left) {
    const uint32_t count = left - done < kBatch ? left - done : kBatch;
    const uint32_t first = ctx.r9.u32 + 4 * done;
    Detect(m, ctx.r4.u32, channels > 0 ? channels : 0, mode, zero, scale, first, count, d);
    for (uint32_t i = 0; i < count; ++i) {
      if (!Finite(d[i])) {
        StoreF(m, r3 + 28, env);
        g_fast_samples.fetch_add(done, std::memory_order_relaxed);
        return done;
      }
      const double dv = double(d[i]), ev = double(env);
      const float diff = float(dv - ev);
      const float k = dv > ev ? attack : release;
      float next = float(double(diff) * double(k) + ev);
      if (!Finite(diff) || !Finite(next)) {
        StoreF(m, r3 + 28, env);
        g_fast_samples.fetch_add(done, std::memory_order_relaxed);
        return done;
      }
      if (double(next) < floor) next = zero;
      env = next;
      StoreF(m, out + first + 4 * i, env);
      ++done;
    }
  }
  StoreF(m, r3 + 28, env);
  g_fast_samples.fetch_add(done, std::memory_order_relaxed);
  return done;
}

template <class C>
[[gnu::always_inline]] inline void EnvelopeAdvance(C& ctx, uint32_t taken) {
  ctx.r9.u64 = ctx.r9.u64 + 4ull * taken;
  ctx.r6.u64 = ctx.r6.u64 - taken;
}

// The clamp's fast path for one channel's samples but the last (r11 the first, r10 the count); the limit a single.
inline void ClampSamples(const Memory& m, uint32_t at, uint32_t count, float limit) {
  const float low = -limit;
  const __m128 lo = _mm_set1_ps(low), hi = _mm_set1_ps(limit);
  const __m128i lo_bits = Swap(_mm_set1_epi32(int32_t(std::bit_cast<uint32_t>(low))));
  const __m128i hi_bits = Swap(_mm_set1_epi32(int32_t(std::bit_cast<uint32_t>(limit))));
  uint32_t i = 0;
  for (; i + 4 <= count; i += 4) {
    __m128i* p = reinterpret_cast<__m128i*>(m.Host(at + 4 * i));
    const __m128i raw = _mm_loadu_si128(p);
    const __m128 x = _mm_castsi128_ps(Swap(raw));
    const __m128i under = _mm_castps_si128(_mm_cmplt_ps(x, lo));
    const __m128i over = _mm_andnot_si128(under, _mm_castps_si128(_mm_cmpgt_ps(x, hi)));
    const __m128i keep = _mm_andnot_si128(_mm_or_si128(under, over), raw);
    _mm_storeu_si128(p, _mm_or_si128(keep, _mm_or_si128(_mm_and_si128(under, lo_bits), _mm_and_si128(over, hi_bits))));
  }
  for (; i < count; ++i) {
    const float x = LoadF(m, at + 4 * i);
    if (x < low) StoreF(m, at + 4 * i, low);
    else if (x > limit) StoreF(m, at + 4 * i, limit);
  }
}

}  // namespace dynamics

// One Envelope call on `ctx` (r3 to r6 its arguments), as the title's code leaves the registers and memory. The caller
// first checks EnvelopePlanned; `fast` is what it said.
template <class C>
inline void Envelope(C& ctx, const Memory& base, const DynamicsBuild& build, bool fast) {
  using namespace dynamics;
  Reg temp{.u64 = 0};
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 8);
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  if (!ctx.cr6.eq) goto loc_82C61488;
  ctx.cr6.template compare<int32_t>(ctx.r6.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) return;
  ctx.r11.s64 = High(build.floor);
  ctx.r10.s64 = High(build.zero_float);
  ctx.r9.s64 = 0;
  ctx.fpscr.disableFlushMode();
  ctx.f11.u64 = Load64(base, build.floor);
  temp.u32 = Load32(base, build.zero_float);
  ctx.f12.f64 = double(temp.f32);
loc_82C613F8:
  if (fast && ctx.r6.s32 > 1) EnvelopeAdvance(ctx, EnvelopeSamples(ctx, base, build, 0));
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 0);
  ctx.fpscr.disableFlushMode();
  ctx.f13.f64 = ctx.f12.f64;
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C6143C;
  ctx.r10.u64 = __builtin_rotateleft32(ctx.r11.u32, 0);
  ctx.r11.u64 = ctx.r4.u64;
loc_82C61410:
  ctx.r8.u64 = Load32(base, ctx.r11.u32 + 0);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r9.u32 + ctx.r8.u32);
  ctx.f0.f64 = double(temp.f32);
  ctx.cr6.compare(ctx.f0.f64, ctx.f12.f64);
  if (!ctx.cr6.lt) goto loc_82C61424;
  ctx.f0.u64 = ctx.f0.u64 ^ 0x8000000000000000;
loc_82C61424:
  ctx.fpscr.disableFlushMode();
  ctx.cr6.compare(ctx.f0.f64, ctx.f13.f64);
  if (!ctx.cr6.gt) goto loc_82C61430;
  ctx.f13.f64 = ctx.f0.f64;
loc_82C61430:
  ctx.xer.ca = ctx.r10.u32 > 0;
  ctx.r10.s64 = ctx.r10.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r10.s32, 0, ctx.xer);
  ctx.r11.s64 = ctx.r11.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C61410;
loc_82C6143C:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r3.u32 + 28);
  ctx.f0.f64 = double(temp.f32);
  ctx.cr6.compare(ctx.f13.f64, ctx.f0.f64);
  ctx.f13.f64 = double(float(ctx.f13.f64 - ctx.f0.f64));
  if (!ctx.cr6.gt) goto loc_82C61454;
  temp.u32 = Load32(base, ctx.r3.u32 + 16);
  ctx.f10.f64 = double(temp.f32);
  goto loc_82C61458;
loc_82C61454:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r3.u32 + 24);
  ctx.f10.f64 = double(temp.f32);
loc_82C61458:
  ctx.fpscr.disableFlushMode();
  ctx.f9.f64 = double(float(std::fma(ctx.f13.f64, ctx.f10.f64, ctx.f0.f64)));
  temp.f32 = float(ctx.f9.f64);
  Store32(base, ctx.r3.u32 + 28, temp.u32);
  ctx.f0.f64 = ctx.f9.f64;
  ctx.cr6.compare(ctx.f0.f64, ctx.f11.f64);
  if (!ctx.cr6.lt) goto loc_82C61470;
  temp.f32 = float(ctx.f12.f64);
  Store32(base, ctx.r3.u32 + 28, temp.u32);
loc_82C61470:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r3.u32 + 28);
  ctx.f0.f64 = double(temp.f32);
  ctx.xer.ca = ctx.r6.u32 > 0;
  ctx.r6.s64 = ctx.r6.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r6.s32, 0, ctx.xer);
  temp.f32 = float(ctx.f0.f64);
  Store32(base, ctx.r9.u32 + ctx.r5.u32, temp.u32);
  ctx.r9.s64 = ctx.r9.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C613F8;
  return;
loc_82C61488:
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 2, ctx.xer);
  if (!ctx.cr6.eq) goto loc_82C61530;
  ctx.cr6.template compare<int32_t>(ctx.r6.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) return;
  ctx.r11.s64 = High(build.floor);
  ctx.r10.s64 = High(build.zero_float);
  ctx.r9.s64 = 0;
  ctx.fpscr.disableFlushMode();
  ctx.f11.u64 = Load64(base, build.floor);
  temp.u32 = Load32(base, build.zero_float);
  ctx.f12.f64 = double(temp.f32);
loc_82C614AC:
  if (fast && ctx.r6.s32 > 1) EnvelopeAdvance(ctx, EnvelopeSamples(ctx, base, build, 2));
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 0);
  ctx.fpscr.disableFlushMode();
  ctx.f0.f64 = ctx.f12.f64;
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C614E4;
  ctx.r10.u64 = __builtin_rotateleft32(ctx.r11.u32, 0);
  ctx.r11.u64 = ctx.r4.u64;
loc_82C614C4:
  ctx.r8.u64 = Load32(base, ctx.r11.u32 + 0);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r9.u32 + ctx.r8.u32);
  ctx.f13.f64 = double(temp.f32);
  ctx.cr6.compare(ctx.f13.f64, ctx.f0.f64);
  if (!ctx.cr6.gt) goto loc_82C614D8;
  ctx.f0.f64 = ctx.f13.f64;
loc_82C614D8:
  ctx.xer.ca = ctx.r10.u32 > 0;
  ctx.r10.s64 = ctx.r10.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r10.s32, 0, ctx.xer);
  ctx.r11.s64 = ctx.r11.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C614C4;
loc_82C614E4:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r3.u32 + 28);
  ctx.f13.f64 = double(temp.f32);
  ctx.cr6.compare(ctx.f0.f64, ctx.f13.f64);
  ctx.f0.f64 = double(float(ctx.f0.f64 - ctx.f13.f64));
  if (!ctx.cr6.gt) goto loc_82C614FC;
  temp.u32 = Load32(base, ctx.r3.u32 + 16);
  ctx.f10.f64 = double(temp.f32);
  goto loc_82C61500;
loc_82C614FC:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r3.u32 + 24);
  ctx.f10.f64 = double(temp.f32);
loc_82C61500:
  ctx.fpscr.disableFlushMode();
  ctx.f9.f64 = double(float(std::fma(ctx.f0.f64, ctx.f10.f64, ctx.f13.f64)));
  temp.f32 = float(ctx.f9.f64);
  Store32(base, ctx.r3.u32 + 28, temp.u32);
  ctx.f0.f64 = ctx.f9.f64;
  ctx.cr6.compare(ctx.f0.f64, ctx.f11.f64);
  if (!ctx.cr6.lt) goto loc_82C61518;
  temp.f32 = float(ctx.f12.f64);
  Store32(base, ctx.r3.u32 + 28, temp.u32);
loc_82C61518:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r3.u32 + 28);
  ctx.f0.f64 = double(temp.f32);
  ctx.xer.ca = ctx.r6.u32 > 0;
  ctx.r6.s64 = ctx.r6.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r6.s32, 0, ctx.xer);
  temp.f32 = float(ctx.f0.f64);
  Store32(base, ctx.r9.u32 + ctx.r5.u32, temp.u32);
  ctx.r9.s64 = ctx.r9.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C614AC;
  return;
loc_82C61530:
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 1, ctx.xer);
  if (!ctx.cr6.eq) return;
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 0);
  ctx.r10.s64 = High(build.one);
  ctx.cr6.template compare<int32_t>(ctx.r6.s32, 0, ctx.xer);
  ctx.r9.s64 = ctx.r11.s32;
  Store64(base, ctx.r1.u32 + -16, ctx.r9.u64);
  ctx.fpscr.disableFlushMode();
  ctx.f0.u64 = Load64(base, ctx.r1.u32 + -16);
  ctx.f13.f64 = double(ctx.f0.s64);
  ctx.f0.u64 = Load64(base, build.one);
  ctx.f12.f64 = ctx.f0.f64 / ctx.f13.f64;
  ctx.f12.f64 = double(float(ctx.f12.f64));
  if (!ctx.cr6.gt) return;
  ctx.r11.s64 = High(build.floor);
  ctx.r10.s64 = High(build.zero_float);
  ctx.r9.s64 = 0;
  ctx.f10.u64 = Load64(base, build.floor);
  temp.u32 = Load32(base, build.zero_float);
  ctx.f11.f64 = double(temp.f32);
loc_82C61578:
  if (fast && ctx.r6.s32 > 1) EnvelopeAdvance(ctx, EnvelopeSamples(ctx, base, build, 1));
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 0);
  ctx.fpscr.disableFlushMode();
  ctx.f0.f64 = ctx.f11.f64;
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C615A8;
  ctx.r11.u64 = __builtin_rotateleft32(ctx.r11.u32, 0);
  ctx.r10.u64 = ctx.r4.u64;
loc_82C61590:
  ctx.r8.u64 = Load32(base, ctx.r10.u32 + 0);
  ctx.xer.ca = ctx.r11.u32 > 0;
  ctx.r11.s64 = ctx.r11.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  ctx.r10.s64 = ctx.r10.s64 + 4;
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r8.u32 + ctx.r9.u32);
  ctx.f13.f64 = double(temp.f32);
  ctx.f0.f64 = double(float(std::fma(ctx.f13.f64, ctx.f13.f64, ctx.f0.f64)));
  if (!ctx.cr0.eq) goto loc_82C61590;
loc_82C615A8:
  ctx.fpscr.disableFlushMode();
  ctx.f13.f64 = double(float(ctx.f12.f64 * ctx.f0.f64));
  temp.u32 = Load32(base, ctx.r3.u32 + 28);
  ctx.f0.f64 = double(temp.f32);
  ctx.cr6.compare(ctx.f13.f64, ctx.f0.f64);
  ctx.f13.f64 = double(float(ctx.f13.f64 - ctx.f0.f64));
  if (!ctx.cr6.gt) goto loc_82C615C4;
  temp.u32 = Load32(base, ctx.r3.u32 + 16);
  ctx.f9.f64 = double(temp.f32);
  goto loc_82C615C8;
loc_82C615C4:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r3.u32 + 24);
  ctx.f9.f64 = double(temp.f32);
loc_82C615C8:
  ctx.fpscr.disableFlushMode();
  ctx.f8.f64 = double(float(std::fma(ctx.f13.f64, ctx.f9.f64, ctx.f0.f64)));
  temp.f32 = float(ctx.f8.f64);
  Store32(base, ctx.r3.u32 + 28, temp.u32);
  ctx.f0.f64 = ctx.f8.f64;
  ctx.cr6.compare(ctx.f0.f64, ctx.f10.f64);
  if (!ctx.cr6.lt) goto loc_82C615E0;
  temp.f32 = float(ctx.f11.f64);
  Store32(base, ctx.r3.u32 + 28, temp.u32);
loc_82C615E0:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r3.u32 + 28);
  ctx.f0.f64 = double(temp.f32);
  ctx.xer.ca = ctx.r6.u32 > 0;
  ctx.r6.s64 = ctx.r6.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r6.s32, 0, ctx.xer);
  temp.f32 = float(ctx.f0.f64);
  Store32(base, ctx.r9.u32 + ctx.r5.u32, temp.u32);
  ctx.r9.s64 = ctx.r9.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C61578;
  return;
}

// One Clamp call on `ctx` (f1, r3 to r5 its arguments), as the title's code leaves the registers and memory. The
// caller first checks ClampPlanned.
template <class C>
inline void Clamp(C& ctx, const Memory& base) {
  using namespace dynamics;
  Reg temp{.u64 = 0};
  const bool single = double(float(ctx.f1.f64)) == ctx.f1.f64 && !g_force_statements.load(std::memory_order_relaxed);
  ctx.cr6.template compare<int32_t>(ctx.r4.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) return;
loc_82C5F2E0:
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 0);
  ctx.cr6.template compare<int32_t>(ctx.r5.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C5F320;
  ctx.fpscr.disableFlushMode();
  ctx.f13.u64 = ctx.f1.u64 ^ 0x8000000000000000;
  ctx.r10.u64 = ctx.r5.u64;
  if (single && ctx.r10.s32 > 1) {
    const uint32_t taken = ctx.r10.u32 - 1;
    ClampSamples(base, ctx.r11.u32, taken, float(ctx.f1.f64));
    g_fast_samples.fetch_add(taken, std::memory_order_relaxed);
    ctx.r11.u64 = ctx.r11.u64 + 4ull * taken;
    ctx.r10.u64 = 1;
  }
loc_82C5F2F4:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r11.u32 + 0);
  ctx.f0.f64 = double(temp.f32);
  ctx.cr6.compare(ctx.f0.f64, ctx.f13.f64);
  if (!ctx.cr6.lt) goto loc_82C5F308;
  temp.f32 = float(ctx.f13.f64);
  Store32(base, ctx.r11.u32 + 0, temp.u32);
  goto loc_82C5F314;
loc_82C5F308:
  ctx.fpscr.disableFlushMode();
  ctx.cr6.compare(ctx.f0.f64, ctx.f1.f64);
  if (!ctx.cr6.gt) goto loc_82C5F314;
  temp.f32 = float(ctx.f1.f64);
  Store32(base, ctx.r11.u32 + 0, temp.u32);
loc_82C5F314:
  ctx.xer.ca = ctx.r10.u32 > 0;
  ctx.r10.s64 = ctx.r10.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r10.s32, 0, ctx.xer);
  ctx.r11.s64 = ctx.r11.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C5F2F4;
loc_82C5F320:
  ctx.xer.ca = ctx.r4.u32 > 0;
  ctx.r4.s64 = ctx.r4.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r4.s32, 0, ctx.xer);
  ctx.r3.s64 = ctx.r3.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C5F2E0;
  return;
}

}  // namespace any360::engines::lionhead
