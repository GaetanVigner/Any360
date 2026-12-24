// XAudio's I3DL2 reverb, one frame (256 samples, two channels in, four out), written as C++: the effect's stages as
// each XDK build compiles them, the same operations in the same order on the same values, so the same bits as the
// title's recompiled code. The builds (XAudioI3dl2Build) differ only in which multiplies and adds their compiler fused
// and in which operand order:
//   kA  Fable II 0x82CD6010, WWE SmackDown vs. Raw 2009 0x8275DD78, Burnout Paradise 0x886A4538 (and 0x825D6298)
//   kB  Crackdown 0x82A4DCF0, Forza Motorsport 2 0x823EFE68
//   kC  The Simpsons Game 0x82C50660
//   kD  Test Drive Unlimited 0x826B2260, Sonic the Hedgehog 0x82562E70
//   kE  Mirror's Edge 0x82826620, GTA IV 0x8216EC60
// and the title's recompiled code does the output's vmaddfp fused (Crackdown) or as a multiply then an add (the
// others): VectorMultiplyAdd.
//
// The frame, per input channel (state offsets from r3):
//   crossfading delay   +0x68 / +0x10088   16384 samples, two taps faded from one to the other (CrossfadeDelay)
//   two one-pole lows   +0x200A8 / +0x200C8                                                   (LowPass2)
//   three-tap delay     +0x200F0 / +0x247B8   512 samples                                      (TapDelay3)
//   all-pass            +0x2091C / +0x24FE4   128 samples, its position back to 0 each frame   (AllPass128)
//   three-tap delay     +0x20B34 / +0x251FC   2048 samples                                     (TapDelay3)
//   all-pass            +0x22B60 / +0x27228   256 samples, in place                            (AllPass)
//   all-pass            +0x22F78 / +0x27640   512 samples, into another buffer                 (AllPass)
//   two-tap delay       +0x23790 / +0x27E58   1024 samples                                     (TapDelay2)
// then the early reflections of each channel mixed with the other's (EarlyMix), the late reverb's network one
// sample at a time (LateReverb: 16 delay lines, 10 two-sample histories, over 100 words of state), four all-passes
// (+0x49130, +0x49948, +0x4A160, +0x4A978) and two crossfading delays (+0x4B190, +0x4B5B0, 256 samples), and the four
// outputs: dry and wet mixed for the first two, the wet side twice for the other two (OutputMix, 4-float vectors).
//
// The arithmetic is the recompiled code's, not the PowerPC's: a single-precision multiply, add or subtract is the
// host's float operation (the recompiled code computes it in double and rounds once to float: the same bits), a
// multiply-add is a double fma rounded to float (two roundings, as the recompiled code does), and every one of them
// keeps the operand order of its instruction. A build's compiler fused its multiplies and adds differently from
// lane to lane of its unrolled loops (CrossfadeDelay's stretches, LowPass2, EarlyMix): each lane keeps its own form
// (i3dl2::Form, one a build).
// Scalar operations run with the host's flush-to-zero off (the recompiled code turns it off before them), the output
// vectors with it on (VMX's mode), and the frame leaves it on.
//
// The state's delay lines are left in guest memory (big-endian) and written where the title's code writes them,
// position unmasked; the stack's work buffers are host arrays (each is written before it is read in the frame). The
// constants the build reads from its image are 10000, 1, 0.0002, 0.0512, 2 and 8 (the same in the builds this
// follows). Allocates nothing.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <immintrin.h>
#include <type_traits>

#include "any360/xdk/crt.h"
#include "any360/xdk/xaudio.h"

namespace any360::xdk {

inline constexpr uint32_t kXAudioI3dl2StateSize = 0x4B9D0;
inline constexpr uint32_t kXAudioI3dl2FrameBytes = 256 * 4;
inline constexpr uint32_t kXAudioI3dl2FlushMask = 0x8040;  // MXCSR flush-to-zero and denormals-are-zero
inline constexpr uint32_t kXAudioI3dl2StackBelow = 0x4800;  // what the title's frame and its stages use below r1

namespace i3dl2 {

// A crossfade sample's form: kB = fma(b, fade, a * w), kA = fma(a, w, b * fade), kSplit = a * w + b * fade.
enum class Fade : uint8_t { kB, kA, kSplit };
// The crossfade's forms: the four lanes of the unrolled stretch before the fade runs out and the samples after it
// (one at a time), the same after the switch, and the loops of a frame where it does not run out (linear: no wrap,
// masked: the indices wrapped).
struct CrossfadeForm {
  Fade seg1[4], rem1, seg2[4], rem2, linear, masked;
};
// A build's forms, stage by stage.
struct Form {
  CrossfadeForm delay, tail;        // the 16384-sample delays, the tail's 256-sample ones
  bool low_pass_by_8;               // LowPass2 unrolled by 8 (its first lane y1 = fma(c, x, a * y1)), else by 4
  bool tap_a_first;                 // TapDelay3: out_a = fma(a, ga, b * gb), else fma(b, gb, a * ga)
  bool late_29ED0_m73;              // LateReverb: +0x29ED0 = fma(picked, c, m73 * c'), else fma(m73, c', c * picked)
  bool late_m34_input_last;         // LateReverb: m34 = (fma(c, r, was49118) + was3E078) + ua
  bool late_2EF8C_m113;             // LateReverb: +0x2EF8C = fma(m113, c, picked * c'), else fma(picked, c', m113 * c)
  bool late_sums_late_first;        // LateReverb: s51 = (e1 + was29F10) + was45108, s59 = (e2 + was2EFCC) + was3A068
};
inline constexpr Fade kB = Fade::kB, kA = Fade::kA, kS = Fade::kSplit;
inline constexpr CrossfadeForm kCrossfadeA{{kB, kA, kA, kA}, kB, {kB, kB, kB, kB}, kB, kB, kB};
inline constexpr CrossfadeForm kCrossfadeB{{kB, kA, kA, kA}, kB, {kB, kB, kB, kB}, kB, kB, kS};
inline constexpr CrossfadeForm kCrossfadeC{{kB, kA, kA, kS}, kS, {kB, kB, kB, kS}, kS, kS, kS};
inline constexpr CrossfadeForm kCrossfadeD{{kB, kB, kB, kB}, kB, {kB, kB, kB, kB}, kB, kB, kS};
inline constexpr CrossfadeForm kCrossfadeDTail{{kB, kB, kB, kB}, kA, {kB, kB, kB, kB}, kB, kB, kS};
inline constexpr Form kFormA{kCrossfadeA, kCrossfadeA, false, false, false, false, false, false};
inline constexpr Form kFormB{kCrossfadeB, kCrossfadeB, false, false, false, false, false, false};
inline constexpr Form kFormC{kCrossfadeC, kCrossfadeC, false, false, true, false, false, false};
inline constexpr Form kFormD{kCrossfadeD, kCrossfadeDTail, false, true, true, true, true, false};
inline constexpr Form kFormE{kCrossfadeA, kCrossfadeA, true, false, false, false, false, true};

// Words of the guest's memory from a host pointer, big-endian.
struct Guest {
  uint8_t* p;
  float F(uint32_t at) const {
    uint32_t v;
    std::memcpy(&v, p + at, 4);
    return std::bit_cast<float>(std::byteswap(v));
  }
  void SetF(uint32_t at, float f) const {
    const uint32_t v = std::byteswap(std::bit_cast<uint32_t>(f));
    std::memcpy(p + at, &v, 4);
  }
  uint32_t W(uint32_t at) const {
    uint32_t v;
    std::memcpy(&v, p + at, 4);
    return std::byteswap(v);
  }
  void SetW(uint32_t at, uint32_t v) const {
    v = std::byteswap(v);
    std::memcpy(p + at, &v, 4);
  }
  Guest operator+(uint32_t offset) const { return {p + offset}; }
};

// The recompiled fmadds: a * b + c in double, rounded once there and once more to float. In a function compiled for
// the host's FMA unit (FrameFma) one instruction, elsewhere the C library's fma: the same bits.
[[gnu::always_inline]] inline float Fma(float a, float b, float c) {
  return float(__builtin_fma(double(a), double(b), double(c)));
}

// A float coefficient held as a double: its products with a float and its multiply-adds give the float operations'
// bits (the product of two floats is exact in double) without converting it at each use.
struct Coef {
  double v;
};
[[gnu::always_inline]] inline float operator*(float a, Coef c) { return float(double(a) * c.v); }
[[gnu::always_inline]] inline float operator*(Coef c, float a) { return float(c.v * double(a)); }
[[gnu::always_inline]] inline float Fma(Coef a, float b, float c) {
  return float(__builtin_fma(a.v, double(b), double(c)));
}
[[gnu::always_inline]] inline float Fma(float a, Coef b, float c) {
  return float(__builtin_fma(double(a), b.v, double(c)));
}

// The recompiled fctidz: toward zero, NaN and out of range as the instruction gives them.
inline int64_t Fctidz(double v) {
  if (std::isnan(v)) return int64_t(0x8000000000000000ull);
  if (v > double(INT64_MAX)) return INT64_MAX;
  return _mm_cvttsd_si64(_mm_set_sd(v));
}

// Whether the host runs FrameFma (AVX2, FMA and MOVBE).
inline bool HostRunsFrameFma() {
  uint32_t r[4], s[4];
  __asm__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(1u), "c"(0u));
  __asm__("cpuid" : "=a"(s[0]), "=b"(s[1]), "=c"(s[2]), "=d"(s[3]) : "a"(7u), "c"(0u));
  constexpr uint32_t kFmaMovbeOsxsaveAvx = (1u << 12) | (1u << 22) | (1u << 27) | (1u << 28), kAvx2 = 1u << 5;
  if ((r[2] & kFmaMovbeOsxsaveAvx) != kFmaMovbeOsxsaveAvx || (s[1] & kAvx2) == 0) return false;
  uint32_t xcr0[2];
  __asm__("xgetbv" : "=a"(xcr0[0]), "=d"(xcr0[1]) : "c"(0u));
  return (xcr0[0] & 6u) == 6u;
}
inline const bool kHostRunsFrameFma = HostRunsFrameFma();

inline constexpr float kFadeStep = 0.0002f;   // the crossfade's change a sample
inline constexpr float kFadeFrame = 0.0512f;  // 256 of them

// The guest's floats from `at` in a line of `mask + 1` entries, wrapping, into the host's `out`.
inline void LoadLine(Guest s, uint32_t line, uint32_t mask, uint32_t from, float* out, uint32_t n) {
  for (uint32_t done = 0; done < n;) {
    const uint32_t at = (from + done) & mask, run = std::min(n - done, mask + 1 - at);
    const uint8_t* src = s.p + line + 4 * at;
    for (uint32_t k = 0; k < run; ++k) {
      uint32_t v;
      std::memcpy(&v, src + 4 * k, 4);
      out[done + k] = std::bit_cast<float>(std::byteswap(v));
    }
    done += run;
  }
}
inline void StoreLine(Guest s, uint32_t line, uint32_t mask, uint32_t from, const float* in, uint32_t n) {
  for (uint32_t done = 0; done < n;) {
    const uint32_t at = (from + done) & mask, run = std::min(n - done, mask + 1 - at);
    uint8_t* dst = s.p + line + 4 * at;
    for (uint32_t k = 0; k < run; ++k) {
      const uint32_t v = std::byteswap(std::bit_cast<uint32_t>(in[done + k]));
      std::memcpy(dst + 4 * k, &v, 4);
    }
    done += run;
  }
}

// A tap `back` samples behind a line the frame writes from `pos` (`in` its 256 samples, written one a sample after
// the tap's read): the line's samples from before the frame, and the frame's own where the tap reaches one it wrote.
inline void TapReads(Guest s, uint32_t line, uint32_t mask, uint32_t pos, uint32_t back, const float* in,
                     float* out) {
  LoadLine(s, line, mask, pos - back, out, 256);
  const uint32_t e = back & mask;
  if (e != 0 && e < 256) std::memcpy(out + e, in, 4 * (256 - e));
}

// A delay line read at two taps (A, B) mixed by a fade: out = B * fade + A * (1 - fade), the fade falling by
// kFadeStep a sample. State: +4 fade, +8 tap A, +12 tap B, +16 the tap A moves to when the fade has run out, +20 the
// last output, +24 the write position, +32 the line (kEntries floats). out[0] is the last frame's last output,
// out[1..256] this frame's; `in` holds 256 samples (260 with kLinearPaths, whose copy path reads 4 more and writes
// them on). Stage 1 of each channel (16384 samples) has the linear paths (no wrap: indices unmasked, and a plain copy
// when both taps are the same); the tail's (256 samples) has not.
[[gnu::always_inline]] inline float Faded(Fade form, float a, float b, float fade, float w) {
#pragma clang fp contract(off)
  switch (form) {
    case Fade::kB: return Fma(b, fade, a * w);
    case Fade::kA: return Fma(a, w, b * fade);
    default: return a * w + b * fade;
  }
}

template <uint32_t kEntries, bool kLinearPaths, CrossfadeForm kForm>
[[gnu::always_inline]] inline void CrossfadeDelay(Guest st, const float* in, float* out) {
#pragma clang fp contract(off)
  constexpr uint32_t kMask = kEntries - 1;
  const auto line = [&](uint32_t index) { return 32 + 4 * index; };
  const auto masked = [&](uint32_t index) { return 32 + 4 * (index & kMask); };
  out[0] = st.F(20);
  const uint32_t tap_a = st.W(8), tap_b = st.W(12);
  const bool taps_differ = tap_a != tap_b;
  float fade = st.F(4);
  const uint32_t pos = st.W(24);
  const uint32_t left = uint32_t(Fctidz(double(fade * 10000.0f))) >> 1;
  if (left < 256) {
    // The fade runs out in this frame: `left` samples between taps B and A, then tap A moves to its target (B to
    // where A was) and the fade starts again from 1 (0 when the target is where A already is).
    float w = 1.0f - fade;
    uint32_t i = 0;
    for (; i + 4 <= left; i += 4) {
      for (uint32_t k = 0; k < 4; ++k) {
        const float a = st.F(masked(pos - tap_a + i + k)), b = st.F(masked(pos - tap_b + i + k));
        st.SetF(line(pos + i + k), in[i + k]);
        out[1 + i + k] = Faded(kForm.seg1[k], a, b, fade, w);
        fade = fade - kFadeStep;
        w = w + kFadeStep;
      }
    }
    st.SetF(4, fade);
    for (; i < left; ++i) {
      const float a = st.F(masked(pos - tap_a + i)), wi = w;
      w = w + kFadeStep;
      const float b = st.F(masked(pos - tap_b + i));
      st.SetF(line(pos + i), in[i]);
      out[1 + i] = Faded(kForm.rem1, a, b, fade, wi);
      fade = fade - kFadeStep;
    }
    st.SetF(4, fade);
    const uint32_t target = st.W(16), old_a = st.W(8);
    fade = target == old_a ? 0.0f : 1.0f;
    st.SetF(4, fade);
    w = 1.0f - fade;
    st.SetW(8, target);
    st.SetW(12, old_a);
    const uint32_t new_a = target, new_b = old_a;
    for (; i + 4 <= 256; i += 4) {
      for (uint32_t k = 0; k < 4; ++k) {
        const float a = st.F(masked(pos - new_a + i + k)), b = st.F(masked(pos - new_b + i + k));
        st.SetF(line(pos + i + k), in[i + k]);
        out[1 + i + k] = Faded(kForm.seg2[k], a, b, fade, w);
        fade = fade - kFadeStep;
        w = w + kFadeStep;
      }
    }
    st.SetF(4, fade);
    for (; i < 256; ++i) {
      const float a = st.F(masked(pos - new_a + i)), wi = w;
      w = w + kFadeStep;
      const float b = st.F(masked(pos - new_b + i));
      st.SetF(line(pos + i), in[i]);
      out[1 + i] = Faded(kForm.rem2, a, b, fade, wi);
      fade = fade - kFadeStep;
    }
    st.SetF(4, fade);
    st.SetW(24, (pos + 256) & kMask);
    st.SetF(20, out[256]);
    return;
  }
  const uint32_t from_a = pos - tap_a, from_b = pos - tap_b;
  const bool linear = kLinearPaths && pos + 256 < kEntries && from_b + 256 < kEntries && from_a + 256 < kEntries &&
                      int32_t(from_b) >= 0 && int32_t(from_a) >= 0;
  if (linear && !taps_differ) {
    // One tap: a copy, 16 bytes at a time (65 of them: the input's 4 floats past the frame go into the line too).
    for (uint32_t c = 0; c < 65; ++c) {
      uint8_t chunk[16], delayed[16];
      std::memcpy(chunk, in + 4 * c, 16);
      std::memcpy(delayed, st.p + line(from_b + 4 * c), 16);
      for (uint32_t k = 0; k < 4; ++k) {  // the input's floats to the guest's order
        uint32_t v;
        std::memcpy(&v, chunk + 4 * k, 4);
        v = std::byteswap(v);
        std::memcpy(chunk + 4 * k, &v, 4);
      }
      std::memcpy(st.p + line(pos + 4 * c), chunk, 16);
      for (uint32_t k = 0; k < 4; ++k) out[1 + 4 * c + k] = Guest{delayed}.F(4 * k);
    }
    st.SetW(24, pos + 256);
    st.SetF(4, fade - kFadeFrame);
    st.SetF(20, out[256]);
    return;
  }
  float w = 1.0f - fade;
  float a[256], b[256], fades[256], ws[256];
  TapReads(st, 32, kMask, pos, tap_a, in, a);
  TapReads(st, 32, kMask, pos, tap_b, in, b);
  StoreLine(st, 32, kMask, pos, in, 256);
  for (uint32_t i = 0; i < 256; ++i) {
    ws[i] = w;
    fades[i] = fade;
    w = w + kFadeStep;
    fade = fade - kFadeStep;
  }
  const auto loop = [&]<Fade kFade>() {
    for (uint32_t i = 0; i < 256; ++i) out[1 + i] = Faded(kFade, a[i], b[i], fades[i], ws[i]);
  };
  switch (linear ? kForm.linear : kForm.masked) {
    case Fade::kB: loop.template operator()<Fade::kB>(); break;
    case Fade::kA: loop.template operator()<Fade::kA>(); break;
    default: loop.template operator()<Fade::kSplit>(); break;
  }
  st.SetF(4, fade);
  st.SetW(24, linear ? pos + 256 : (pos + 256) & kMask);
  st.SetF(20, out[256]);
}

// Two one-pole low-passes in a row: y1 = a * y1 + (1 - a) * g * x, y2 = a * y2 + (1 - a) * g * y1 (the y1 of the
// sample before). State: +16 y1, +20 y2, +24 g, +28 a. out[0] is the last frame's last y2, out[1..256] this frame's.
// Unrolled by 4 (kBy8 false) or 8: the first lane of each group fused another way than the others.
template <bool kBy8>
struct LowPass2Unit {
  Guest st;
  const float* in;
  float* out;
  float y1, y2, a, g, one_minus_a, c;
  LowPass2Unit(Guest state, const float* input, float* output)
      : st(state), in(input), out(output), y1(state.F(16)), y2(state.F(20)), a(state.F(28)), g(state.F(24)) {
#pragma clang fp contract(off)
    out[0] = y2;
    one_minus_a = 1.0f - a;
    c = g * one_minus_a;
  }
  [[gnu::always_inline]] void Group(uint32_t i) {
#pragma clang fp contract(off)
    constexpr uint32_t kLanes = kBy8 ? 8 : 4;
    float xg[kLanes];
    for (uint32_t k = 1; k < kLanes; ++k) xg[k] = in[i + k] * g;
    if constexpr (kBy8) {
      const float ay1 = a * y1;
      y2 = Fma(c, y1, a * y2);
      out[1 + i] = y2;
      y1 = Fma(c, in[i], ay1);
    } else {
      const float x0c = in[i] * c;
      y2 = Fma(c, y1, a * y2);
      out[1 + i] = y2;
      y1 = Fma(a, y1, x0c);
    }
    for (uint32_t k = 1; k < kLanes; ++k) {
      const float ay2 = a * y2, ay1 = a * y1;
      y2 = Fma(c, y1, ay2);
      out[1 + i + k] = y2;
      y1 = Fma(xg[k], one_minus_a, ay1);
    }
  }
  void Finish() const {
    st.SetF(20, y2);
    st.SetF(16, y1);
  }
};

// Two channels' LowPass2 in one pass, their recurrences side by side.
template <bool kBy8>
[[gnu::always_inline]] inline void LowPass2Pair(Guest sa, const float* in_a, float* out_a, Guest sb,
                                                const float* in_b, float* out_b) {
  LowPass2Unit<kBy8> a(sa, in_a, out_a), b(sb, in_b, out_b);
  for (uint32_t i = 0; i < 256; i += kBy8 ? 8 : 4) {
    a.Group(i);
    b.Group(i);
  }
  a.Finish();
  b.Finish();
}

template <bool kBy8>
[[gnu::always_inline]] inline void LowPass2(Guest st, const float* in, float* out) {
  LowPass2Unit<kBy8> u(st, in, out);
  for (uint32_t i = 0; i < 256; i += kBy8 ? 8 : 4) u.Group(i);
  u.Finish();
}

// A delay line read at three taps: out_a = B * gb + A * ga (fused on B's product, or on A's with kAFirst), out_b =
// C * gc. State: +0 tap A, +4 ga, +8 the last out_a, +12 tap B, +16 gb, +24 tap C, +28 gc, +32 the last out_b, +36 the
// write position, +44 the line (kEntries).
template <uint32_t kEntries, bool kAFirst>
[[gnu::always_inline]] inline void TapDelay3(Guest st, const float* in, float* out_a, float* out_b) {
#pragma clang fp contract(off)
  constexpr uint32_t kMask = kEntries - 1;
  const uint32_t pos = st.W(36), tap_a = st.W(0), tap_b = st.W(12), tap_c = st.W(24);
  const float ga = st.F(4), gb = st.F(16), gc = st.F(28);
  out_a[0] = st.F(8);
  out_b[0] = st.F(32);
  float a[256], b[256], c[256];
  TapReads(st, 44, kMask, pos, tap_a, in, a);
  TapReads(st, 44, kMask, pos, tap_b, in, b);
  TapReads(st, 44, kMask, pos, tap_c, in, c);
  StoreLine(st, 44, kMask, pos, in, 256);
  for (uint32_t i = 0; i < 256; ++i) {
    out_b[1 + i] = c[i] * gc;
    out_a[1 + i] = kAFirst ? Fma(a[i], ga, b[i] * gb) : Fma(b[i], gb, a[i] * ga);
  }
  st.SetF(8, out_a[256]);
  st.SetF(32, out_b[256]);
  st.SetW(36, (pos + 256) & kMask);
}

// An all-pass's line values: w = g1 * v + x, `v` holding the line's samples from before the frame; where the line's
// delay `e` is within the frame (1 to 255), sample i >= e reads the w the frame wrote e samples before, computed a
// span of e samples at a time.
[[gnu::always_inline]] inline void AllPassLine(float g1, uint32_t e, const float* x, float* v, float* w) {
#pragma clang fp contract(off)
  if (e == 0 || e >= 256) e = 256;
  for (uint32_t i0 = 0; i0 < 256; i0 += e) {
    const uint32_t n = std::min(e, 256 - i0);
    if (i0 != 0) std::memcpy(v + i0, w + i0 - e, 4 * n);
    for (uint32_t k = 0; k < n; ++k) w[i0 + k] = Fma(g1, v[i0 + k], x[i0 + k]);
  }
}

// An all-pass on a delay line: w = g1 * v + x into the line, y = g2 * w + v, v the line D samples back; its output a
// sample late (x[0] becomes the last frame's last y). State: +0 D, +4 g2, +8 g1, +12 the last y, +16 the write
// position, +24 the line. `out` may be `in`; in[256] gets the last y (out[256] is not written).
template <uint32_t kEntries>
[[gnu::always_inline]] inline void AllPass(Guest st, float* in, float* out) {
#pragma clang fp contract(off)
  constexpr uint32_t kMask = kEntries - 1;
  const uint32_t pos = st.W(16), delay = st.W(0);
  const float g1 = st.F(8), g2 = st.F(4);
  float v[256], w[256], y[256];
  LoadLine(st, 24, kMask, pos - delay, v, 256);
  AllPassLine(g1, delay & kMask, in, v, w);
  StoreLine(st, 24, kMask, pos, w, 256);
  for (uint32_t i = 0; i < 256; ++i) y[i] = Fma(g2, w[i], v[i]);
  out[0] = st.F(12);
  std::memcpy(out + 1, y, 4 * 255);
  st.SetF(12, y[255]);
  in[256] = y[255];
  st.SetW(16, (pos + 256) & kMask);
}

// The same all-pass on a 128-sample line, in place: its first 128 samples written from the position, the next 128
// from the line's start, and the position left at 0.
[[gnu::always_inline]] inline void AllPass128(Guest st, float* x) {
#pragma clang fp contract(off)
  const uint32_t pos = st.W(16), delay = st.W(0);
  const float g1 = st.F(8), g2 = st.F(4);
  if (pos == 0) {
    const uint32_t e = delay & 127;
    float v[256], w[256], y[256];
    LoadLine(st, 24, 127, 0 - e, v, 256);
    AllPassLine(g1, e == 0 ? 128 : e, x, v, w);
    StoreLine(st, 24, 127, 0, w + 128, 128);
    for (uint32_t i = 0; i < 256; ++i) y[i] = Fma(g2, w[i], v[i]);
    x[0] = st.F(12);
    std::memcpy(x + 1, y, 4 * 255);
    st.SetF(12, y[255]);
    x[256] = y[255];
    return;
  }
  float last = st.F(12);
  for (uint32_t i = 0; i < 256; ++i) {
    const uint32_t at = i < 128 ? pos + i : i - 128;
    const float v = st.F(24 + 4 * ((at - delay) & 127));
    const float w = Fma(g1, v, x[i]);
    st.SetF(24 + 4 * at, w);
    x[i] = last;
    last = Fma(g2, w, v);
  }
  st.SetF(12, last);
  x[256] = last;
  st.SetW(16, 0);
}

// A delay line read at two taps: out_a = A * ga, out_b = B * gb. State: +0 tap A, +4 ga, +8 the last out_a, +12 tap
// B, +16 gb, +20 the last out_b, +24 the write position, +32 the line (kEntries).
template <uint32_t kEntries>
[[gnu::always_inline]] inline void TapDelay2(Guest st, const float* in, float* out_a, float* out_b) {
#pragma clang fp contract(off)
  constexpr uint32_t kMask = kEntries - 1;
  const uint32_t pos = st.W(24), tap_a = st.W(0), tap_b = st.W(12);
  const float ga = st.F(4), gb = st.F(16);
  out_a[0] = st.F(8);
  out_b[0] = st.F(20);
  float a[256], b[256];
  TapReads(st, 32, kMask, pos, tap_a, in, a);
  TapReads(st, 32, kMask, pos, tap_b, in, b);
  StoreLine(st, 32, kMask, pos, in, 256);
  for (uint32_t i = 0; i < 256; ++i) {
    out_a[1 + i] = a[i] * ga;
    out_b[1 + i] = b[i] * gb;
  }
  st.SetF(8, out_a[256]);
  st.SetF(20, out_b[256]);
  st.SetW(24, (pos + 256) & kMask);
}

// The work buffers of one frame (the title's stack): 257 samples each (the last frame's last, then this frame's).
struct Channel {
  float delayed[261], low[257], early_a[257], early_b[257], mid_a[257], mid_b[257], diffused[257], late_a[257],
      late_b[257], tail[257];
};

// Each channel's early reflections with the other's: e1 = (b.early_a * c1 + a.mid_a * c2 + a.early_b) * gain,
// e2 = (a.early_a * c4 + b.mid_a * c3 + b.early_b) * gain; lane 1 of every 8 of e1 fused the other way.
[[gnu::always_inline]] inline void EarlyMix(Guest s, const Channel& a, const Channel& b, float* e1, float* e2) {
#pragma clang fp contract(off)
  const float gain = s.F(0x60), c1 = s.F(0x247B0), c2 = s.F(0x200EC), c3 = s.F(0x247B4), c4 = s.F(0x200E8);
  for (uint32_t j = 0; j < 256; ++j) {
    e1[j] = (j & 7) == 1 ? Fma(c2, a.mid_a[j], Fma(b.early_a[j], c1, a.early_b[j])) * gain
                         : (Fma(b.early_a[j], c1, a.mid_a[j] * c2) + a.early_b[j]) * gain;
    e2[j] = (Fma(a.early_a[j], c4, b.mid_a[j] * c3) + b.early_b[j]) * gain;
  }
}

// The late reverb's delay lines: where the line is, its length, where its position is kept, where its taps (how far
// back it is read, one or two) are kept.
struct LateLine {
  uint32_t line, entries, pos_at, taps_at[2];
};
inline constexpr LateLine kLateLines[16] = {
    {0x28E90,  512, 0x28E88, {0x28E78, 0x00000}},
    {0x296A8,  512, 0x296A0, {0x29690, 0x00000}},
    {0x29F1C, 4096, 0x29F14, {0x29EFC, 0x29F08}},
    {0x2DF4C,  512, 0x2DF44, {0x2DF34, 0x00000}},
    {0x2E764,  512, 0x2E75C, {0x2E74C, 0x00000}},
    {0x2EFD8, 4096, 0x2EFD0, {0x2EFC4, 0x2EFB8}},
    {0x33008, 2048, 0x33000, {0x32FF0, 0x00000}},
    {0x35024, 2048, 0x3501C, {0x35008, 0x00000}},
    {0x3703C, 2048, 0x37034, {0x37024, 0x00000}},
    {0x39054, 1024, 0x3904C, {0x3903C, 0x00000}},
    {0x3A074, 4096, 0x3A06C, {0x3A060, 0x3A054}},
    {0x3E0A8, 2048, 0x3E0A0, {0x3E090, 0x00000}},
    {0x400C4, 2048, 0x400BC, {0x400A8, 0x00000}},
    {0x420DC, 2048, 0x420D4, {0x420C4, 0x00000}},
    {0x440F4, 1024, 0x440EC, {0x440DC, 0x00000}},
    {0x45114, 4096, 0x4510C, {0x450F4, 0x45100}},
};

// A late line read and written in the guest's memory, sample by sample: tap k read `tap` samples back, then the
// sample written at the position, which moves on a sample.
template <int kTaps>
struct GuestRing {
  Guest s;
  uint32_t line, mask, pos_at, pos, tap[kTaps];
  GuestRing(Guest state, const LateLine& l)
      : s(state), line(l.line), mask(l.entries - 1), pos_at(l.pos_at), pos(state.W(l.pos_at)) {
    for (int k = 0; k < kTaps; ++k) tap[k] = state.W(l.taps_at[k]);
  }
  template <int k>
  float Read(uint32_t) const {
    return s.F(line + 4 * ((pos - tap[k]) & mask));
  }
  void Write(uint32_t, float v) { s.SetF(line + 4 * pos, v), pos = (pos + 1) & mask; }
  void Finish() const { s.SetW(pos_at, pos); }
};

// A late line whose taps reach no sample the frame writes before reading it (each tap 0 or at least a frame back,
// modulo the line): its taps' 256 samples loaded before the frame, its 256 writes kept and stored after.
template <int kTaps>
struct BlockRing {
  Guest s;
  uint32_t line, mask, pos_at, pos;
  float taps[kTaps][256], out[256];
  BlockRing(Guest state, const LateLine& l)
      : s(state), line(l.line), mask(l.entries - 1), pos_at(l.pos_at), pos(state.W(l.pos_at)) {
    for (int k = 0; k < kTaps; ++k) LoadLine(s, line, mask, pos - state.W(l.taps_at[k]), taps[k], 256);
  }
  template <int k>
  float Read(uint32_t i) const {
    return taps[k][i];
  }
  void Write(uint32_t i, float v) { out[i] = v; }
  void Finish() const {
    StoreLine(s, line, mask, pos, out, 256);
    s.SetW(pos_at, (pos + 256) & mask);
  }
};

// Whether every late line's taps let it be a BlockRing.
inline bool LateLinesInBlocks(Guest s) {
  for (const LateLine& l : kLateLines) {
    for (uint32_t at : l.taps_at) {
      if (at == 0) continue;
      const uint32_t back = s.W(at) & (l.entries - 1);
      if (back != 0 && back < 256) return false;
    }
  }
  return true;
}

// A two-sample history: h[0] the last value pushed, h[1] the one before; `flag` bit 0 picks which one is read.
struct History {
  float h0, h1;
  bool older;
  float Picked() const { return older ? h1 : h0; }
  void Push(float v) {
    h1 = h0;
    h0 = v;
  }
};

// The late reverb, one sample at a time over the frame: 16 delay lines, 10 histories, the 4 wet buffers (ua, ub,
// va, vb: the channels' last two-tap delays) read and replaced, the early mixes and the channels' second taps read.
// Each sample reads the network's outputs of the sample before (the `was` values), then runs its units in order.
template <bool kBlocks, Form kForm>
[[gnu::always_inline]] inline void LateReverb(Guest s, const float* e1, const float* e2, const float* a_mid_b,
                                              const float* b_mid_b, float* ua, float* ub, float* va, float* vb) {
#pragma clang fp contract(off)
  const auto f = [&](uint32_t at) { return s.F(at); };
  const auto hist = [&](uint32_t at, uint32_t flag_at) { return History{f(at), f(at + 4), (s.W(flag_at) & 1) != 0}; };
  constexpr float kTwo = 2.0f, kEight = 8.0f;
  // Coefficients.
  const auto c = [&](uint32_t at) { return Coef{s.F(at)}; };
  const Coef c28E7C = c(0x28E7C), c28E80 = c(0x28E80), c29694 = c(0x29694), c29698 = c(0x29698), c29EAC = c(0x29EAC),
             c29EC4 = c(0x29EC4), c29EC8 = c(0x29EC8), c29ECC = c(0x29ECC), c29EE8 = c(0x29EE8), c29EEC = c(0x29EEC),
             c29F00 = c(0x29F00), c29F0C = c(0x29F0C), c2DF20 = c(0x2DF20), c2DF38 = c(0x2DF38), c2DF3C = c(0x2DF3C),
             c2E750 = c(0x2E750), c2E754 = c(0x2E754), c2EF68 = c(0x2EF68), c2EF80 = c(0x2EF80), c2EF84 = c(0x2EF84),
             c2EF88 = c(0x2EF88), c2EFA4 = c(0x2EFA4), c2EFA8 = c(0x2EFA8), c2EFBC = c(0x2EFBC), c2EFC8 = c(0x2EFC8),
             c32FDC = c(0x32FDC), c32FF4 = c(0x32FF4), c32FF8 = c(0x32FF8), c3500C = c(0x3500C), c35010 = c(0x35010),
             c35014 = c(0x35014), c37028 = c(0x37028), c3702C = c(0x3702C), c39040 = c(0x39040), c39044 = c(0x39044),
             c3A058 = c(0x3A058), c3A064 = c(0x3A064), c3E07C = c(0x3E07C), c3E080 = c(0x3E080), c3E094 = c(0x3E094),
             c3E098 = c(0x3E098), c400AC = c(0x400AC), c400B0 = c(0x400B0), c400B4 = c(0x400B4), c420C8 = c(0x420C8),
             c420CC = c(0x420CC), c440E0 = c(0x440E0), c440E4 = c(0x440E4), c450F8 = c(0x450F8), c45104 = c(0x45104),
             c4911C = c(0x4911C), c49120 = c(0x49120);
  using Ring1 = std::conditional_t<kBlocks, BlockRing<1>, GuestRing<1>>;
  using Ring2 = std::conditional_t<kBlocks, BlockRing<2>, GuestRing<2>>;
  const LateLine* l = kLateLines;
  Ring1 d28E90(s, l[0]); Ring1 d296A8(s, l[1]);
  Ring2 d29F1C(s, l[2]); Ring1 d2DF4C(s, l[3]);
  Ring1 d2E764(s, l[4]); Ring2 d2EFD8(s, l[5]);
  Ring1 d33008(s, l[6]); Ring1 d35024(s, l[7]);
  Ring1 d3703C(s, l[8]); Ring1 d39054(s, l[9]);
  Ring2 d3A074(s, l[10]); Ring1 d3E0A8(s, l[11]);
  Ring1 d400C4(s, l[12]); Ring1 d420DC(s, l[13]);
  Ring1 d440F4(s, l[14]); Ring2 d45114(s, l[15]);
  History h29EB8 = hist(0x29EB8, 0x29EA8), h29ED8 = hist(0x29ED8, 0x29EC0), h29EF4 = hist(0x29EF4, 0x29EE0),
          h2DF2C = hist(0x2DF2C, 0x2DF1C), h2EF74 = hist(0x2EF74, 0x2EF64), h2EF94 = hist(0x2EF94, 0x2EF7C),
          h2EFB0 = hist(0x2EFB0, 0x2EF9C), h32FE8 = hist(0x32FE8, 0x32FD8), h3E088 = hist(0x3E088, 0x3E074),
          h49128 = hist(0x49128, 0x49114);
  // The network's outputs, carried from one sample to the next.
  float o28E84 = f(0x28E84), o2969C = f(0x2969C), o29EB0 = f(0x29EB0), o29ED0 = f(0x29ED0), o29EE4 = f(0x29EE4),
        o29F04 = f(0x29F04), o29F10 = f(0x29F10), o2DF24 = f(0x2DF24), o2DF40 = f(0x2DF40), o2E758 = f(0x2E758),
        o2EF6C = f(0x2EF6C), o2EF8C = f(0x2EF8C), o2EFA0 = f(0x2EFA0), o2EFC0 = f(0x2EFC0), o2EFCC = f(0x2EFCC),
        o32FE0 = f(0x32FE0), o32FFC = f(0x32FFC), o35018 = f(0x35018), o37030 = f(0x37030), o39048 = f(0x39048),
        o3A05C = f(0x3A05C), o3A068 = f(0x3A068), o3E078 = f(0x3E078), o3E09C = f(0x3E09C), o400B8 = f(0x400B8),
        o420D0 = f(0x420D0), o440E8 = f(0x440E8), o450FC = f(0x450FC), o45108 = f(0x45108), o49118 = f(0x49118);
  for (uint32_t i = 0; i < 256; ++i) {
    // What the sample before left.
    const float was28E84 = o28E84, was2969C = o2969C, was29EB0 = o29EB0, was29ED0 = o29ED0, was29EE4 = o29EE4,
                was29F04 = o29F04, was29F10 = o29F10, was2DF24 = o2DF24, was2DF40 = o2DF40, was2E758 = o2E758,
                was2EF6C = o2EF6C, was2EF8C = o2EF8C, was2EFA0 = o2EFA0, was2EFC0 = o2EFC0, was2EFCC = o2EFCC,
                was32FE0 = o32FE0, was32FFC = o32FFC, was35018 = o35018, was37030 = o37030, was39048 = o39048,
                was3A05C = o3A05C, was3A068 = o3A068, was3E078 = o3E078, was3E09C = o3E09C, was400B8 = o400B8,
                was420D0 = o420D0, was440E8 = o440E8, was450FC = o450FC, was45108 = o45108, was49118 = o49118;
    const float r28E90 = d28E90.template Read<0>(i);
    const float in_ua = ua[i];
    const float m34 = kForm.late_m34_input_last ? (Fma(c28E80, r28E90, was49118) + was3E078) + in_ua
                                                : (Fma(c28E80, r28E90, in_ua) + was49118) + was3E078;
    const float diff36 = was49118 - was3E078;
    d28E90.Write(i, m34);
    o28E84 = Fma(c28E7C, m34, r28E90);
    const float a_side = a_mid_b[i], b_side = b_mid_b[i];
    const float s51 = kForm.late_sums_late_first ? (e1[i] + was29F10) + was45108 : (e1[i] + was45108) + was29F10;
    const float s46 = kForm.late_sums_late_first ? e2[i] + was2EFCC : e2[i] + was3A068;
    const float m50 = a_side + was2969C;
    const float in_va = va[i], in_vb = vb[i];
    const float m55 = was29EE4 * kEight;
    const float r296A8 = d296A8.template Read<0>(i);
    const float m57 = Fma(c29698, r296A8, was28E84);
    d296A8.Write(i, m57);
    o2969C = Fma(m57, c29694, r296A8);
    const float s59 = kForm.late_sums_late_first ? s46 + was3A068 : s46 + was2EFCC;
    const float out_ua = s51 * kTwo;
    const float out_ub = s59 * kTwo;
    {
      const float picked = h29EB8.Picked();
      h29EB8.Push(m50);
      o29EB0 = Fma(picked, c29EAC, m50);
    }
    const float in_ub = ub[i];
    const float m71 = b_side + was2E758;
    {
      const float picked = h29ED8.Picked();
      const float m73 = Fma(c29EC8, picked, was29EB0);
      h29ED8.Push(m73);
      o29ED0 = kForm.late_29ED0_m73 ? Fma(picked, c29ECC, m73 * c29EC4) : Fma(m73, c29EC4, c29ECC * picked);
    }
    {
      const float m79 = Fma(h29EF4.Picked(), c29EEC, was29ED0);
      h29EF4.Push(m79);
      o29EE4 = c29EE8 * m79;
    }
    o29F04 = d29F1C.template Read<0>(i) * c29F00;
    o29F10 = d29F1C.template Read<1>(i) * c29F0C;
    d29F1C.Write(i, m55);
    o2DF24 = h2DF2C.Picked() * c2DF20;
    h2DF2C.Push(was29F04);
    {
      const float r = d2DF4C.template Read<0>(i);
      const float m96 = Fma(c2DF3C, r, diff36) + in_ub;
      d2DF4C.Write(i, m96);
      o2DF40 = Fma(m96, c2DF38, r);
    }
    const float m98 = was2EFA0 * kEight;
    {
      const float r = d2E764.template Read<0>(i);
      const float m102 = Fma(c2E754, r, was2DF40);
      d2E764.Write(i, m102);
      o2E758 = Fma(m102, c2E750, r);
    }
    {
      const float picked = h2EF74.Picked();
      h2EF74.Push(m71);
      o2EF6C = Fma(picked, c2EF68, m71);
    }
    {
      const float picked = h2EF94.Picked();
      const float m113 = Fma(c2EF84, picked, was2EF6C);
      h2EF94.Push(m113);
      o2EF8C = kForm.late_2EF8C_m113 ? Fma(m113, c2EF80, picked * c2EF88) : Fma(picked, c2EF88, m113 * c2EF80);
    }
    {
      const float m119 = Fma(h2EFB0.Picked(), c2EFA8, was2EF8C);
      h2EFB0.Push(m119);
      o2EFA0 = m119 * c2EFA4;
    }
    const float m124 = in_va + was32FFC;
    const float m125 = a_side + was39048;
    {
      const float r126 = d2EFD8.template Read<0>(i), r127 = d2EFD8.template Read<1>(i);
      o2EFC0 = r127 * c2EFBC;
      o2EFCC = c2EFC8 * r126;
      d2EFD8.Write(i, m98);
    }
    o32FE0 = h32FE8.Picked() * c32FDC;
    h32FE8.Push(was2EFC0);
    {
      const float r = d33008.template Read<0>(i);
      const float m139 = (Fma(r, c32FF8, in_vb) + was32FE0) + was2DF24;
      d33008.Write(i, m139);
      o32FFC = Fma(m139, c32FF4, r);
    }
    {
      const float r = d35024.template Read<0>(i);
      d35024.Write(i, Fma(r, c35010, m124));
      o35018 = Fma(c3500C, m124, r * c35014);
    }
    {
      const float r = d3703C.template Read<0>(i);
      const float m151 = Fma(r, c3702C, was35018);
      d3703C.Write(i, m151);
      o37030 = Fma(m151, c37028, r);
    }
    {
      const float r = d39054.template Read<0>(i);
      const float m157 = Fma(r, c39044, in_va) + was37030;
      d39054.Write(i, m157);
      o39048 = Fma(m157, c39040, r);
    }
    {
      const float r161 = d3A074.template Read<0>(i);
      const float m162 = r161 * c3A064;
      const float r163 = d3A074.template Read<1>(i);
      o3A05C = r163 * c3A058;
      o3A068 = m162;
      d3A074.Write(i, m125);
    }
    {
      const float m166 = c3E07C * was3A05C;
      const float picked = h3E088.Picked();
      h3E088.h1 = h3E088.h0;
      const float m170 = Fma(picked, c3E080, m166);
      h3E088.h0 = was3A05C;
      o3E078 = m170;
    }
    const float diff171 = was32FE0 - was2DF24;
    const float m174 = in_vb + was3E09C;
    {
      const float r = d3E0A8.template Read<0>(i);
      const float m177 = Fma(r, c3E098, diff171) + in_va;
      d3E0A8.Write(i, m177);
      o3E09C = Fma(m177, c3E094, r);
    }
    {
      const float r = d400C4.template Read<0>(i);
      const float m183 = r * c400B4;
      d400C4.Write(i, Fma(r, c400B0, m174));
      o400B8 = Fma(m174, c400AC, m183);
    }
    {
      const float r = d420DC.template Read<0>(i);
      const float m189 = Fma(c420CC, r, was400B8);
      d420DC.Write(i, m189);
      o420D0 = Fma(m189, c420C8, r);
    }
    ub[i] = out_ub;
    const float m191 = b_side + was440E8;
    ua[i] = out_ua;
    va[i] = was29F10;
    vb[i] = was2EFCC;
    {
      const float r = d440F4.template Read<0>(i);
      const float m196 = Fma(r, c440E4, in_vb) + was420D0;
      d440F4.Write(i, m196);
      o440E8 = Fma(m196, c440E0, r);
    }
    {
      const float r200 = d45114.template Read<0>(i), r201 = d45114.template Read<1>(i);
      o45108 = r201 * c45104;
      o450FC = r200 * c450F8;
      d45114.Write(i, m191);
    }
    {
      const float m205 = c4911C * was450FC;
      const float picked = h49128.Picked();
      h49128.Push(was450FC);
      o49118 = Fma(picked, c49120, m205);
    }
  }
  d28E90.Finish(); d296A8.Finish(); d29F1C.Finish(); d2DF4C.Finish();
  d2E764.Finish(); d2EFD8.Finish(); d33008.Finish(); d35024.Finish();
  d3703C.Finish(); d39054.Finish(); d3A074.Finish(); d3E0A8.Finish();
  d400C4.Finish(); d420DC.Finish(); d440F4.Finish(); d45114.Finish();
  const auto put = [&](uint32_t at, float v) { s.SetF(at, v); };
  const auto put_history = [&](uint32_t at, const History& h) { put(at, h.h0), put(at + 4, h.h1); };
  put_history(0x29EB8, h29EB8), put_history(0x29ED8, h29ED8), put_history(0x29EF4, h29EF4);
  put_history(0x2DF2C, h2DF2C), put_history(0x2EF74, h2EF74), put_history(0x2EF94, h2EF94);
  put_history(0x2EFB0, h2EFB0), put_history(0x32FE8, h32FE8), put_history(0x3E088, h3E088);
  put_history(0x49128, h49128);
  put(0x28E84, o28E84), put(0x2969C, o2969C), put(0x29EB0, o29EB0), put(0x29ED0, o29ED0), put(0x29EE4, o29EE4);
  put(0x29F04, o29F04), put(0x29F10, o29F10), put(0x2DF24, o2DF24), put(0x2DF40, o2DF40), put(0x2E758, o2E758);
  put(0x2EF6C, o2EF6C), put(0x2EF8C, o2EF8C), put(0x2EFA0, o2EFA0), put(0x2EFC0, o2EFC0), put(0x2EFCC, o2EFCC);
  put(0x32FE0, o32FE0), put(0x32FFC, o32FFC), put(0x35018, o35018), put(0x37030, o37030), put(0x39048, o39048);
  put(0x3A05C, o3A05C), put(0x3A068, o3A068), put(0x3E078, o3E078), put(0x3E09C, o3E09C), put(0x400B8, o400B8);
  put(0x420D0, o420D0), put(0x440E8, o440E8), put(0x450FC, o450FC), put(0x45108, o45108), put(0x49118, o49118);
}

// A history's values over a frame: p[0] its h1 and p[1] its h0 before the frame, p[2 + i] what sample i pushes; at
// sample i it gives p[i] (the older) or p[i + 1].
struct HistoryRun {
  float p[258];
  uint32_t off;
  HistoryRun(const History& h) : off(h.older ? 0 : 1) { p[0] = h.h1, p[1] = h.h0; }
  float Picked(uint32_t i) const { return p[i + off]; }
  void Store(Guest s, uint32_t at) const { s.SetF(at, p[257]), s.SetF(at + 4, p[256]); }
};

// The late reverb with every line in blocks (LateLinesInBlocks), a unit at a time over the frame: each of the
// network's outputs is an array, x[0] what the frame before left and x[1 + i] sample i's, so that sample i reads
// x[i] where LateReverb reads the `was` value. The four histories that push what they read run side by side in one
// pass; the rest are loops of independent samples.
template <Form kForm>
[[gnu::always_inline]] inline void LateReverbBlocks(Guest s, const float* e1, const float* e2, const float* a_mid_b,
                                                    const float* b_mid_b, float* ua, float* ub, float* va,
                                                    float* vb) {
#pragma clang fp contract(off)
  const auto f = [&](uint32_t at) { return s.F(at); };
  const auto hist = [&](uint32_t at, uint32_t flag_at) {
    return HistoryRun(History{f(at), f(at + 4), (s.W(flag_at) & 1) != 0});
  };
  constexpr float kTwo = 2.0f, kEight = 8.0f;
  const auto c = [&](uint32_t at) { return Coef{s.F(at)}; };
  const Coef c28E7C = c(0x28E7C), c28E80 = c(0x28E80), c29694 = c(0x29694), c29698 = c(0x29698), c29EAC = c(0x29EAC),
             c29EC4 = c(0x29EC4), c29EC8 = c(0x29EC8), c29ECC = c(0x29ECC), c29EE8 = c(0x29EE8), c29EEC = c(0x29EEC),
             c29F00 = c(0x29F00), c29F0C = c(0x29F0C), c2DF20 = c(0x2DF20), c2DF38 = c(0x2DF38), c2DF3C = c(0x2DF3C),
             c2E750 = c(0x2E750), c2E754 = c(0x2E754), c2EF68 = c(0x2EF68), c2EF80 = c(0x2EF80), c2EF84 = c(0x2EF84),
             c2EF88 = c(0x2EF88), c2EFA4 = c(0x2EFA4), c2EFA8 = c(0x2EFA8), c2EFBC = c(0x2EFBC), c2EFC8 = c(0x2EFC8),
             c32FDC = c(0x32FDC), c32FF4 = c(0x32FF4), c32FF8 = c(0x32FF8), c3500C = c(0x3500C), c35010 = c(0x35010),
             c35014 = c(0x35014), c37028 = c(0x37028), c3702C = c(0x3702C), c39040 = c(0x39040), c39044 = c(0x39044),
             c3A058 = c(0x3A058), c3A064 = c(0x3A064), c3E07C = c(0x3E07C), c3E080 = c(0x3E080), c3E094 = c(0x3E094),
             c3E098 = c(0x3E098), c400AC = c(0x400AC), c400B0 = c(0x400B0), c400B4 = c(0x400B4), c420C8 = c(0x420C8),
             c420CC = c(0x420CC), c440E0 = c(0x440E0), c440E4 = c(0x440E4), c450F8 = c(0x450F8), c45104 = c(0x45104),
             c4911C = c(0x4911C), c49120 = c(0x49120);
  const LateLine* l = kLateLines;
  BlockRing<1> d28E90(s, l[0]), d296A8(s, l[1]);
  BlockRing<2> d29F1C(s, l[2]);
  BlockRing<1> d2DF4C(s, l[3]), d2E764(s, l[4]);
  BlockRing<2> d2EFD8(s, l[5]);
  BlockRing<1> d33008(s, l[6]), d35024(s, l[7]), d3703C(s, l[8]), d39054(s, l[9]);
  BlockRing<2> d3A074(s, l[10]);
  BlockRing<1> d3E0A8(s, l[11]), d400C4(s, l[12]), d420DC(s, l[13]), d440F4(s, l[14]);
  BlockRing<2> d45114(s, l[15]);
  HistoryRun h29EB8 = hist(0x29EB8, 0x29EA8), h29ED8 = hist(0x29ED8, 0x29EC0), h29EF4 = hist(0x29EF4, 0x29EE0),
             h2DF2C = hist(0x2DF2C, 0x2DF1C), h2EF74 = hist(0x2EF74, 0x2EF64), h2EF94 = hist(0x2EF94, 0x2EF7C),
             h2EFB0 = hist(0x2EFB0, 0x2EF9C), h32FE8 = hist(0x32FE8, 0x32FD8), h3E088 = hist(0x3E088, 0x3E074),
             h49128 = hist(0x49128, 0x49114);
  float o28E84[257], o2969C[257], o29EB0[257], o29ED0[257], o29EE4[257], o29F04[257], o29F10[257], o2DF24[257],
      o2DF40[257], o2E758[257], o2EF6C[257], o2EF8C[257], o2EFA0[257], o2EFC0[257], o2EFCC[257], o32FE0[257],
      o32FFC[257], o35018[257], o37030[257], o39048[257], o3A05C[257], o3A068[257], o3E078[257], o3E09C[257],
      o400B8[257], o420D0[257], o440E8[257], o450FC[257], o45108[257], o49118[257];
  const struct {
    float* x;
    uint32_t at;
  } outputs[] = {{o28E84, 0x28E84}, {o2969C, 0x2969C}, {o29EB0, 0x29EB0}, {o29ED0, 0x29ED0}, {o29EE4, 0x29EE4},
                 {o29F04, 0x29F04}, {o29F10, 0x29F10}, {o2DF24, 0x2DF24}, {o2DF40, 0x2DF40}, {o2E758, 0x2E758},
                 {o2EF6C, 0x2EF6C}, {o2EF8C, 0x2EF8C}, {o2EFA0, 0x2EFA0}, {o2EFC0, 0x2EFC0}, {o2EFCC, 0x2EFCC},
                 {o32FE0, 0x32FE0}, {o32FFC, 0x32FFC}, {o35018, 0x35018}, {o37030, 0x37030}, {o39048, 0x39048},
                 {o3A05C, 0x3A05C}, {o3A068, 0x3A068}, {o3E078, 0x3E078}, {o3E09C, 0x3E09C}, {o400B8, 0x400B8},
                 {o420D0, 0x420D0}, {o440E8, 0x440E8}, {o450FC, 0x450FC}, {o45108, 0x45108}, {o49118, 0x49118}};
  for (const auto& o : outputs) o.x[0] = f(o.at);
  constexpr uint32_t n = 256;
  // The lines' taps alone.
  for (uint32_t i = 0; i < n; ++i) {
    o450FC[i + 1] = d45114.taps[0][i] * c450F8;
    o45108[i + 1] = d45114.taps[1][i] * c45104;
    o3A05C[i + 1] = d3A074.taps[1][i] * c3A058;
    o3A068[i + 1] = d3A074.taps[0][i] * c3A064;
    o29F04[i + 1] = d29F1C.taps[0][i] * c29F00;
    o29F10[i + 1] = d29F1C.taps[1][i] * c29F0C;
    o2EFC0[i + 1] = d2EFD8.taps[1][i] * c2EFBC;
    o2EFCC[i + 1] = c2EFC8 * d2EFD8.taps[0][i];
  }
  // The histories that push a value of the sample before.
  std::memcpy(h49128.p + 2, o450FC, 4 * n);
  std::memcpy(h3E088.p + 2, o3A05C, 4 * n);
  std::memcpy(h2DF2C.p + 2, o29F04, 4 * n);
  std::memcpy(h32FE8.p + 2, o2EFC0, 4 * n);
  for (uint32_t i = 0; i < n; ++i) {
    o49118[i + 1] = Fma(h49128.Picked(i), c49120, c4911C * o450FC[i]);
    o3E078[i + 1] = Fma(h3E088.Picked(i), c3E080, c3E07C * o3A05C[i]);
    o2DF24[i + 1] = h2DF2C.Picked(i) * c2DF20;
    o32FE0[i + 1] = h32FE8.Picked(i) * c32FDC;
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d28E90.taps[0][i];
    const float m34 = kForm.late_m34_input_last ? (Fma(c28E80, r, o49118[i]) + o3E078[i]) + ua[i]
                                                : (Fma(c28E80, r, ua[i]) + o49118[i]) + o3E078[i];
    d28E90.out[i] = m34;
    o28E84[i + 1] = Fma(c28E7C, m34, r);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d296A8.taps[0][i];
    const float m57 = Fma(c29698, r, o28E84[i]);
    d296A8.out[i] = m57;
    o2969C[i + 1] = Fma(m57, c29694, r);
  }
  for (uint32_t i = 0; i < n; ++i) h29EB8.p[2 + i] = a_mid_b[i] + o2969C[i];
  for (uint32_t i = 0; i < n; ++i) o29EB0[i + 1] = Fma(h29EB8.Picked(i), c29EAC, h29EB8.p[2 + i]);
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d2DF4C.taps[0][i];
    const float m96 = Fma(c2DF3C, r, o49118[i] - o3E078[i]) + ub[i];
    d2DF4C.out[i] = m96;
    o2DF40[i + 1] = Fma(m96, c2DF38, r);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d2E764.taps[0][i];
    const float m102 = Fma(c2E754, r, o2DF40[i]);
    d2E764.out[i] = m102;
    o2E758[i + 1] = Fma(m102, c2E750, r);
  }
  for (uint32_t i = 0; i < n; ++i) h2EF74.p[2 + i] = b_mid_b[i] + o2E758[i];
  for (uint32_t i = 0; i < n; ++i) o2EF6C[i + 1] = Fma(h2EF74.Picked(i), c2EF68, h2EF74.p[2 + i]);
  // The four histories that push what they read, side by side.
  for (uint32_t i = 0; i < n; ++i) {
    {
      const float picked = h29ED8.Picked(i);
      const float m73 = Fma(c29EC8, picked, o29EB0[i]);
      h29ED8.p[2 + i] = m73;
      o29ED0[i + 1] = kForm.late_29ED0_m73 ? Fma(picked, c29ECC, m73 * c29EC4) : Fma(m73, c29EC4, c29ECC * picked);
    }
    {
      const float picked = h2EF94.Picked(i);
      const float m113 = Fma(c2EF84, picked, o2EF6C[i]);
      h2EF94.p[2 + i] = m113;
      o2EF8C[i + 1] = kForm.late_2EF8C_m113 ? Fma(m113, c2EF80, picked * c2EF88) : Fma(picked, c2EF88, m113 * c2EF80);
    }
    {
      const float m79 = Fma(h29EF4.Picked(i), c29EEC, o29ED0[i]);
      h29EF4.p[2 + i] = m79;
      o29EE4[i + 1] = c29EE8 * m79;
    }
    {
      const float m119 = Fma(h2EFB0.Picked(i), c2EFA8, o2EF8C[i]);
      h2EFB0.p[2 + i] = m119;
      o2EFA0[i + 1] = m119 * c2EFA4;
    }
  }
  for (uint32_t i = 0; i < n; ++i) {
    d29F1C.out[i] = o29EE4[i] * kEight;
    d2EFD8.out[i] = o2EFA0[i] * kEight;
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d33008.taps[0][i];
    const float m139 = (Fma(r, c32FF8, vb[i]) + o32FE0[i]) + o2DF24[i];
    d33008.out[i] = m139;
    o32FFC[i + 1] = Fma(m139, c32FF4, r);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d35024.taps[0][i];
    const float m124 = va[i] + o32FFC[i];
    d35024.out[i] = Fma(r, c35010, m124);
    o35018[i + 1] = Fma(c3500C, m124, r * c35014);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d3703C.taps[0][i];
    const float m151 = Fma(r, c3702C, o35018[i]);
    d3703C.out[i] = m151;
    o37030[i + 1] = Fma(m151, c37028, r);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d39054.taps[0][i];
    const float m157 = Fma(r, c39044, va[i]) + o37030[i];
    d39054.out[i] = m157;
    o39048[i + 1] = Fma(m157, c39040, r);
  }
  for (uint32_t i = 0; i < n; ++i) d3A074.out[i] = a_mid_b[i] + o39048[i];
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d3E0A8.taps[0][i];
    const float m177 = Fma(r, c3E098, o32FE0[i] - o2DF24[i]) + va[i];
    d3E0A8.out[i] = m177;
    o3E09C[i + 1] = Fma(m177, c3E094, r);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d400C4.taps[0][i];
    const float m174 = vb[i] + o3E09C[i];
    d400C4.out[i] = Fma(r, c400B0, m174);
    o400B8[i + 1] = Fma(m174, c400AC, r * c400B4);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d420DC.taps[0][i];
    const float m189 = Fma(c420CC, r, o400B8[i]);
    d420DC.out[i] = m189;
    o420D0[i + 1] = Fma(m189, c420C8, r);
  }
  for (uint32_t i = 0; i < n; ++i) {
    const float r = d440F4.taps[0][i];
    const float m196 = Fma(r, c440E4, vb[i]) + o420D0[i];
    d440F4.out[i] = m196;
    o440E8[i + 1] = Fma(m196, c440E0, r);
  }
  for (uint32_t i = 0; i < n; ++i) d45114.out[i] = b_mid_b[i] + o440E8[i];
  for (uint32_t i = 0; i < n; ++i) {
    const float s51 = kForm.late_sums_late_first ? (e1[i] + o29F10[i]) + o45108[i] : (e1[i] + o45108[i]) + o29F10[i];
    const float s46 = kForm.late_sums_late_first ? e2[i] + o2EFCC[i] : e2[i] + o3A068[i];
    const float s59 = kForm.late_sums_late_first ? s46 + o3A068[i] : s46 + o2EFCC[i];
    ua[i] = s51 * kTwo;
    ub[i] = s59 * kTwo;
    va[i] = o29F10[i];
    vb[i] = o2EFCC[i];
  }
  d28E90.Finish(); d296A8.Finish(); d29F1C.Finish(); d2DF4C.Finish();
  d2E764.Finish(); d2EFD8.Finish(); d33008.Finish(); d35024.Finish();
  d3703C.Finish(); d39054.Finish(); d3A074.Finish(); d3E0A8.Finish();
  d400C4.Finish(); d420DC.Finish(); d440F4.Finish(); d45114.Finish();
  h29EB8.Store(s, 0x29EB8), h29ED8.Store(s, 0x29ED8), h29EF4.Store(s, 0x29EF4), h2DF2C.Store(s, 0x2DF2C);
  h2EF74.Store(s, 0x2EF74), h2EF94.Store(s, 0x2EF94), h2EFB0.Store(s, 0x2EFB0), h32FE8.Store(s, 0x32FE8);
  h3E088.Store(s, 0x3E088), h49128.Store(s, 0x49128);
  for (const auto& o : outputs) s.SetF(o.at, o.x[n]);
}

__attribute__((target("ssse3"))) inline __m128 LoadGuestVector(const uint8_t* p) {
  const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), swap));
}
__attribute__((target("ssse3"))) inline void StoreGuestVector(uint8_t* p, __m128 v) {
  const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_shuffle_epi8(_mm_castps_si128(v), swap));
}

// The four outputs, 4 floats at a time with VMX's flush mode on: the first two the dry input and the wet signal
// mixed by the state's wet level (+92) (dry * x + wet * u, the vmaddfp fused with kFused, else a multiply then an
// add), the other two the wet tails at twice that level. Vectors at addresses the title's lvx / stvx mask to 16 bytes
// (the plan declines the others).
template <bool kFused>
__attribute__((target("ssse3"))) inline __m128 DryWet(__m128 dry, __m128 x, __m128 wet_u) {
  if constexpr (kFused) {
    __asm__("vfmadd213ps %2, %1, %0" : "+x"(dry) : "x"(x), "x"(wet_u));
    return dry;
  } else {
    return _mm_add_ps(_mm_mul_ps(dry, x), wet_u);
  }
}
template <bool kFused>
__attribute__((target("ssse3"))) inline void OutputMix(const Memory& m, Guest s, uint32_t in_a, uint32_t in_b,
                                                       const uint32_t (&out)[4], const float* ua, const float* ub,
                                                       const float* va_tail, const float* vb_tail) {
  const __m128 wet = _mm_set1_ps(s.F(92));
  const __m128 dry = _mm_sub_ps(_mm_set1_ps(1.0f), wet);
  const __m128 wet2 = _mm_add_ps(wet, wet);
  for (uint32_t j = 0; j < 256; j += 8) {  // 8 samples a step: all its loads, then its stores
    __m128 xa[2], xb[2], ya[2], yb[2], ta[2], tb[2];
    for (uint32_t h = 0; h < 2; ++h) {
      const uint32_t k = j + 4 * h;
      xa[h] = LoadGuestVector(m.Host(in_a + 4 * k)), xb[h] = LoadGuestVector(m.Host(in_b + 4 * k));
      ya[h] = DryWet<kFused>(dry, xa[h], _mm_mul_ps(wet, _mm_loadu_ps(ua + k)));
      yb[h] = DryWet<kFused>(dry, xb[h], _mm_mul_ps(wet, _mm_loadu_ps(ub + k)));
      ta[h] = _mm_mul_ps(wet2, _mm_loadu_ps(va_tail + k)), tb[h] = _mm_mul_ps(wet2, _mm_loadu_ps(vb_tail + k));
    }
    for (uint32_t h = 0; h < 2; ++h) StoreGuestVector(m.Host(out[2] + 4 * (j + 4 * h)), ta[h]);
    for (uint32_t h = 0; h < 2; ++h) StoreGuestVector(m.Host(out[3] + 4 * (j + 4 * h)), tb[h]);
    for (uint32_t h = 0; h < 2; ++h) StoreGuestVector(m.Host(out[0] + 4 * (j + 4 * h)), ya[h]);
    for (uint32_t h = 0; h < 2; ++h) StoreGuestVector(m.Host(out[1] + 4 * (j + 4 * h)), yb[h]);
  }
}

}  // namespace i3dl2

// What one call reads and writes, from its registers and the pointers they lead to.
struct XAudioI3dl2Plan {
  uint32_t inputs[2] = {}, outputs[4] = {};
  XAudioI3dl2Build build = XAudioI3dl2Build::kA;
  VectorMultiplyAdd madd = VectorMultiplyAdd::kSplit;  // the title's recompiled vmaddfp
  // What it leaves that its caller may read: the state, the four outputs, the caller's word at r1 + 20.
  Range writes[6] = {};
};

namespace i3dl2 {
// Where each of the state's delay lines keeps its write position, its length, and how many samples a frame writes
// from the position unmasked (1: the late reverb's lines, written one sample at a time, masked). A position that
// would write past the line's end (into the next fields of the state) makes the plan decline: the title's own
// positions start at 0 and move by whole frames.
struct Position {
  uint32_t at, entries, span;
};
inline constexpr Position kPositions[] = {
    {0x80, 16384, 256},  {0x100A0, 16384, 256}, {0x20114, 512, 256},  {0x247DC, 512, 256},  {0x2092C, 128, 128},
    {0x24FF4, 128, 128}, {0x20B58, 2048, 256},  {0x25220, 2048, 256}, {0x22B70, 256, 256},  {0x27238, 256, 256},
    {0x22F88, 512, 256}, {0x27650, 512, 256},   {0x237A8, 1024, 256}, {0x27E70, 1024, 256}, {0x28E88, 512, 1},
    {0x296A0, 512, 1},   {0x29F14, 4096, 1},    {0x2DF44, 512, 1},    {0x2E75C, 512, 1},    {0x2EFD0, 4096, 1},
    {0x33000, 2048, 1},  {0x3501C, 2048, 1},    {0x37034, 2048, 1},   {0x3904C, 1024, 1},   {0x3A06C, 4096, 1},
    {0x3E0A0, 2048, 1},  {0x400BC, 2048, 1},    {0x420D4, 2048, 1},   {0x440EC, 1024, 1},   {0x4510C, 4096, 1},
    {0x49140, 512, 256}, {0x49958, 512, 256},   {0x4A170, 512, 256},  {0x4A988, 512, 256},  {0x4B1A8, 256, 256},
    {0x4B5C8, 256, 256}};
}  // namespace i3dl2

// The call's plan from r1, r3 (the state), r4 (the two input pointers) and r5 (the output pointers: the first,
// second, fourth and fifth), for the title's build and its recompiled vmaddfp. Declines (false) memory that is not
// plain, a channel buffer not 16-byte aligned (the title's vector loads and stores would round it down), buffers laid
// over the state or the title's stack frame, a delay line's position from which the frame would write past the line,
// and a fused vmaddfp on a host without AVX2, FMA and MOVBE.
inline bool XAudioI3dl2Planned(const Memory& memory, uint32_t r1, uint32_t r3, uint32_t r4, uint32_t r5,
                               XAudioI3dl2Plan& plan, XAudioI3dl2Build build = XAudioI3dl2Build::kA,
                               VectorMultiplyAdd madd = VectorMultiplyAdd::kSplit) {
  plan.build = build, plan.madd = madd;
  if (madd == VectorMultiplyAdd::kFused && !i3dl2::HostRunsFrameFma()) return false;
  if (!IsPlainMemory(r3, kXAudioI3dl2StateSize) || !IsPlainMemory(r1 + 20, 4) || !IsPlainMemory(r4, 8) ||
      !IsPlainMemory(r5, 20)) {
    return false;
  }
  const auto word = [&](uint32_t at) {
    uint32_t v;
    std::memcpy(&v, memory.Host(at), 4);
    return std::byteswap(v);
  };
  const uint32_t mode = word(r3 + 100);
  plan.inputs[0] = mode == 2 ? word(r4 + 4) : word(r4);
  plan.inputs[1] = mode == 1 ? word(r4) : word(r4 + 4);
  plan.outputs[0] = word(r5), plan.outputs[1] = word(r5 + 4), plan.outputs[2] = word(r5 + 12),
  plan.outputs[3] = word(r5 + 16);
  // Apart from the state, and from the title's frame below r1 (its work buffers) up to the caller's word.
  const auto apart = [&](uint32_t at, uint32_t size) {
    return (at + size <= r3 || at >= r3 + kXAudioI3dl2StateSize) &&
           (at + size <= r1 - kXAudioI3dl2StackBelow || at >= r1 + 24);
  };
  for (uint32_t at : plan.inputs) {
    // The first stage's copy path reads 4 samples past the frame.
    if ((at & 15) != 0 || !IsPlainMemory(at, kXAudioI3dl2FrameBytes + 16) || !apart(at, kXAudioI3dl2FrameBytes + 16)) {
      return false;
    }
  }
  for (uint32_t at : plan.outputs) {
    if ((at & 15) != 0 || !IsPlainMemory(at, kXAudioI3dl2FrameBytes) || !apart(at, kXAudioI3dl2FrameBytes)) {
      return false;
    }
  }
  if (r3 + kXAudioI3dl2StateSize > r1 - kXAudioI3dl2StackBelow && r3 < r1 + 24) return false;
  for (const i3dl2::Position& p : i3dl2::kPositions) {
    if (word(r3 + p.at) > p.entries - p.span) return false;
  }
  plan.writes[0] = {r3, kXAudioI3dl2StateSize};
  for (int i = 0; i < 4; ++i) plan.writes[1 + i] = {plan.outputs[i], kXAudioI3dl2FrameBytes};
  plan.writes[5] = {r1 + 20, 4};
  return true;
}

namespace i3dl2 {
template <Form kForm, bool kFusedVectors>
[[gnu::always_inline]] inline void Frame(const Memory& memory, uint32_t r1, uint32_t r3,
                                         const XAudioI3dl2Plan& plan) {
  const Guest s{memory.Host(r3)};
  Channel a, b;
  float input[260], e1[256], e2[256];
  const auto load_input = [&](uint32_t at) {
    for (uint32_t i = 0; i < 260; ++i) input[i] = Guest{memory.Host(at)}.F(4 * i);
  };
  load_input(plan.inputs[0]);
  CrossfadeDelay<16384, true, kForm.delay>(s + 0x68, input, a.delayed);
  load_input(plan.inputs[1]);
  CrossfadeDelay<16384, true, kForm.delay>(s + 0x10088, input, b.delayed);
  LowPass2Pair<kForm.low_pass_by_8>(s + 0x200A8, a.delayed, a.low, s + 0x200C8, b.delayed, b.low);
  const auto channel = [&](Channel& c, uint32_t early, uint32_t all_pass128, uint32_t mid, uint32_t all_pass256,
                           uint32_t all_pass512, uint32_t late) {
    TapDelay3<512, kForm.tap_a_first>(s + early, c.low, c.early_a, c.early_b);
    AllPass128(s + all_pass128, c.early_a);
    TapDelay3<2048, kForm.tap_a_first>(s + mid, c.early_a, c.mid_a, c.mid_b);
    AllPass<256>(s + all_pass256, c.mid_a, c.mid_a);
    AllPass<512>(s + all_pass512, c.mid_a, c.diffused);
    TapDelay2<1024>(s + late, c.diffused, c.late_a, c.late_b);
  };
  channel(a, 0x200F0, 0x2091C, 0x20B34, 0x22B60, 0x22F78, 0x23790);
  channel(b, 0x247B8, 0x24FE4, 0x251FC, 0x27228, 0x27640, 0x27E58);
  EarlyMix(s, a, b, e1, e2);
  // ua, ub: the channels' first late taps; va, vb: their second.
  if (LateLinesInBlocks(s)) {
    LateReverbBlocks<kForm>(s, e1, e2, a.mid_b, b.mid_b, a.late_a, b.late_a, a.late_b, b.late_b);
  } else {
    LateReverb<false, kForm>(s, e1, e2, a.mid_b, b.mid_b, a.late_a, b.late_a, a.late_b, b.late_b);
  }
  AllPass<512>(s + 0x49130, a.late_a, a.late_a);
  AllPass<512>(s + 0x49948, a.late_a, a.late_a);
  AllPass<512>(s + 0x4A160, b.late_a, b.late_a);
  AllPass<512>(s + 0x4A978, b.late_a, b.late_a);
  CrossfadeDelay<256, false, kForm.tail>(s + 0x4B190, a.late_b, a.tail);
  CrossfadeDelay<256, false, kForm.tail>(s + 0x4B5B0, b.late_b, b.tail);
  _mm_setcsr(_mm_getcsr() | kXAudioI3dl2FlushMask);
  OutputMix<kFusedVectors>(memory, s, plan.inputs[0], plan.inputs[1], plan.outputs, a.late_a, b.late_a, a.tail, b.tail);
  Guest{memory.Host(r1 + 20)}.SetW(0, r3);
}

// The frame compiled for a host with AVX2, FMA and MOVBE (its multiply-adds one instruction each, its guest loads and
// stores byte-swapped in the access), and for any x86-64 host (the vmaddfp split only); each a function of its own,
// with its own stack frame.
template <Form kForm, bool kFusedVectors>
__attribute__((target("avx2,fma,movbe"), noinline)) inline void FrameFma(const Memory& memory, uint32_t r1, uint32_t r3,
                                                              const XAudioI3dl2Plan& plan) {
  Frame<kForm, kFusedVectors>(memory, r1, r3, plan);
}
template <Form kForm>
[[gnu::noinline]] inline void FramePlain(const Memory& memory, uint32_t r1, uint32_t r3, const XAudioI3dl2Plan& plan) {
  Frame<kForm, false>(memory, r1, r3, plan);
}
template <Form kForm>
inline void FrameOf(const Memory& memory, uint32_t r1, uint32_t r3, const XAudioI3dl2Plan& plan, bool use_fma) {
  if (plan.madd == VectorMultiplyAdd::kFused) {
    FrameFma<kForm, true>(memory, r1, r3, plan);
  } else if (use_fma) {
    FrameFma<kForm, false>(memory, r1, r3, plan);
  } else {
    FramePlain<kForm>(memory, r1, r3, plan);
  }
}


}  // namespace i3dl2

// One frame, from a plan XAudioI3dl2Planned made. `csr` the host's floating-point control word as the caller keeps it
// (its flush bits are the guest's mode); it comes back as the title's code leaves it (flush off: its epilogue's
// __restfpr_14 turns it off), and the host's is set to it.
inline void XAudioI3dl2Reverb(const Memory& memory, uint32_t r1, uint32_t r3, const XAudioI3dl2Plan& plan,
                              uint32_t& csr, bool use_fma = i3dl2::kHostRunsFrameFma) {
  _mm_setcsr(csr & ~kXAudioI3dl2FlushMask);
  switch (plan.build) {
    case XAudioI3dl2Build::kA: i3dl2::FrameOf<i3dl2::kFormA>(memory, r1, r3, plan, use_fma); break;
    case XAudioI3dl2Build::kB: i3dl2::FrameOf<i3dl2::kFormB>(memory, r1, r3, plan, use_fma); break;
    case XAudioI3dl2Build::kC: i3dl2::FrameOf<i3dl2::kFormC>(memory, r1, r3, plan, use_fma); break;
    case XAudioI3dl2Build::kD: i3dl2::FrameOf<i3dl2::kFormD>(memory, r1, r3, plan, use_fma); break;
    case XAudioI3dl2Build::kE: i3dl2::FrameOf<i3dl2::kFormE>(memory, r1, r3, plan, use_fma); break;
  }
  csr &= ~kXAudioI3dl2FlushMask;
  _mm_setcsr(csr);
}

}  // namespace any360::xdk
