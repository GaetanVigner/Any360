// any360::xdk: native replacements of functions of the XDK's audio library (XAudio). The rule they follow:
// docs/NATIVE_FUNCTIONS.md.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

#include "crt.h"
#include "host_simd.h"

#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__clang__) || defined(__GNUC__))
#include <immintrin.h>
#define ANY360_XDK_XAUDIO_X64 1
#endif

namespace any360::xdk {

// The registers a vector kernel reads and leaves: the general ones as the title's registers hold them (64 bits),
// the vector ones in the guest's element order (element 0 first), each element a float's bits.
struct VmxRegisters {
  uint64_t gpr[32] = {};
  uint32_t vr[32][4] = {};
  uint32_t vr61[3][4] = {};  // v61, v62, v63 (VMX128)
};

// How a build's recompiled code does vmaddfp: rounded once (kFused, the console's instruction and Crackdown's
// recompiled code) or a multiply rounded then an add rounded (kSplit, the recompiled code of the other titles).
enum class VectorMultiplyAdd : uint8_t { kFused, kSplit };

// The XDK builds of XAudio's I3DL2 reverb (any360/xdk/xaudio_i3dl2.h lists their titles).
enum class XAudioI3dl2Build : uint8_t { kA, kB, kC, kD, kE };

// XAudio's mix with a volume ramp (named after what it does; its name is not in the titles): r3 the destination,
// r4 the source, r5 and r6 the addresses of the starting gains and of their step per vector of four samples, r7
// the count of samples. For each vector k of four samples, destination[k] = source[k] * gain[k] + destination[k],
// fused (vmaddfp, one rounding, as the console does; a multiply then an add where the build's recompiled code splits
// it, VectorMultiplyAdd::kSplit), gain[k] = gain + k * step kept in four running sums of
// four steps each. Rounded up to sixteen samples: it goes by four vectors at a time, loading all eight before it
// stores the four sums, and the vectors' addresses are rounded down to 16 bytes as lvx128 does. It saves r31 at
// r1 - 8 (std r31,-8(r1)) and leaves r3-r11 and v0-v13, v29-v31 as its steps do; it runs under the vector unit's
// flush mode (denormal inputs read as zero, denormal results become zero), which the caller sets on the host.
//
// Two forms of it, the same loads, arithmetic and stores, other registers left (XAudioMixRampForm):
//   kA (Crackdown, Forza Motorsport 2, Sonic the Hedgehog, Test Drive Unlimited): v0 the step of a group, v13..v10 the
//      gains, and after a group r3-r11, v1-v9, v29-v31 as above;
//   kB (Fable II, SmackDown vs. Raw 2009): v0, v12, v11, v13 the gains, v62, v61, v63 two, three and four steps,
//      and after a group r3 = -32, r4 = -16, r5-r11 its pointers, v1-v10 and v30, v31 its last group's vectors.
//
// Declined (nothing written): a host without FMA3 (the fused multiply-add the title's recompiled code uses), or
// memory that is not plain.
enum class XAudioMixRampForm : uint8_t { kA, kB };
namespace detail {

constexpr uint32_t kMixRampVector = 16, kMixRampGroup = 64;

// The iterations (groups of four vectors) for a count of samples; 0 below four.
inline uint32_t MixRampGroups(uint32_t samples) {
  const uint32_t vectors = samples >> 2;
  return vectors ? ((vectors - 1) >> 2) + 1 : 0;
}

inline uint32_t FloatBits(float f) { return std::bit_cast<uint32_t>(f); }
inline float BitsFloat(uint32_t b) { return std::bit_cast<float>(b); }

#ifdef ANY360_XDK_XAUDIO_X64
inline bool HostHasFma() {
  static const bool has = [] {
    uint32_t a, b, c, d;
    __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u));
    constexpr uint32_t kFmaOsxsaveAvx = (1u << 12) | (1u << 27) | (1u << 28);
    if ((c & kFmaOsxsaveAvx) != kFmaOsxsaveAvx) return false;
    uint32_t lo, hi;
    __asm__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u));
    return (lo & 6u) == 6u;
  }();
  return has;
}

// Guest vectors (16 big-endian bytes) to and from host vectors in the guest's element order.
__attribute__((target("avx,fma"))) inline __m128 LoadGuestVector(const uint8_t* p, __m128i swap) {
  return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), swap));
}
__attribute__((target("avx,fma"))) inline void StoreGuestVector(uint8_t* p, __m128 v, __m128i swap) {
  _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_shuffle_epi8(_mm_castps_si128(v), swap));
}
__attribute__((target("avx,fma"))) inline void ToRegister(uint32_t (&r)[4], __m128 v) {
  _mm_storeu_si128(reinterpret_cast<__m128i*>(r), _mm_castps_si128(v));
}
__attribute__((target("avx,fma"))) inline __m128 FromRegister(const uint32_t (&r)[4]) {
  return _mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(r)));
}
// a * b + c rounded once, the instruction (and so the NaN that wins) of the title's recompiled vmaddfp.
__attribute__((target("avx,fma"))) inline __m128 FusedMultiplyAdd(__m128 a, __m128 b, __m128 c) {
  __asm__("vfmadd213ps %2, %1, %0" : "+x"(a) : "x"(b), "x"(c));
  return a;
}
__attribute__((target("avx,fma"))) inline __m128 Add(__m128 a, __m128 b) {
  __asm__("vaddps %2, %1, %0" : "=x"(a) : "x"(a), "x"(b));
  return a;
}
__attribute__((target("avx,fma"))) inline __m128 Multiply(__m128 a, __m128 b) {
  __asm__("vmulps %2, %1, %0" : "=x"(a) : "x"(a), "x"(b));
  return a;
}
// vmaddfp as the build's recompiled code does it: a * b + c rounded once, or a * b rounded then + c rounded.
template <bool kSplit>
__attribute__((target("avx,fma"))) inline __m128 MultiplyAdd(__m128 a, __m128 b, __m128 c) {
  if constexpr (kSplit) {
    return Add(Multiply(a, b), c);
  } else {
    return FusedMultiplyAdd(a, b, c);
  }
}

// The mix's four running gains (the first four vectors' gains) and their step a group of four vectors (four times the
// step a vector), made from the first gain and the step a vector by the function's own adds in their order.
struct MixRampGains {
  __m128 g[4];
  __m128 step4;
  __m128 two, three;
};
__attribute__((target("avx,fma"))) inline MixRampGains MixRampStart(__m128 g0, __m128 step) {
  const __m128 two = Add(step, step);
  const __m128 g1 = Add(g0, step);
  const __m128 three = Add(two, step);
  const __m128 step4 = Add(two, two);
  return {{g0, g1, Add(g0, two), Add(g0, three)}, step4, two, three};
}
// `groups` groups of four vectors on host pointers: destination = source * gain + destination (fused, or split with
// kSplit), each gain then advanced by the step of a group. The gains come back advanced.
template <bool kSplit = false>
__attribute__((target("avx,fma"))) inline void MixRampLoop(uint8_t* d, const uint8_t* s, uint32_t groups,
                                                           MixRampGains& gains, __m128i swap) {
  __m128 g0 = gains.g[0], g1 = gains.g[1], g2 = gains.g[2], g3 = gains.g[3];
  const __m128 step4 = gains.step4;
  for (uint32_t i = 0; i < groups; ++i, d += kMixRampGroup, s += kMixRampGroup) {
    const __m128 d0 = LoadGuestVector(d, swap), d1 = LoadGuestVector(d + 16, swap);
    const __m128 d2 = LoadGuestVector(d + 32, swap), d3 = LoadGuestVector(d + 48, swap);
    const __m128 s0 = LoadGuestVector(s, swap), s1 = LoadGuestVector(s + 16, swap);
    const __m128 s2 = LoadGuestVector(s + 32, swap), s3 = LoadGuestVector(s + 48, swap);
    const __m128 m3 = MultiplyAdd<kSplit>(s3, g3, d3), m0 = MultiplyAdd<kSplit>(s0, g0, d0);
    const __m128 m2 = MultiplyAdd<kSplit>(s2, g2, d2), m1 = MultiplyAdd<kSplit>(s1, g1, d1);
    g0 = Add(g0, step4);
    g1 = Add(g1, step4);
    g2 = Add(g2, step4);
    g3 = Add(g3, step4);
    StoreGuestVector(d + 48, m3, swap);
    StoreGuestVector(d, m0, swap);
    StoreGuestVector(d + 32, m2, swap);
    StoreGuestVector(d + 16, m1, swap);
  }
  gains.g[0] = g0, gains.g[1] = g1, gains.g[2] = g2, gains.g[3] = g3;
}

// The general registers a ramp of `groups` (at least one) groups leaves.
template <XAudioMixRampForm kForm>
inline void MixRampGroupRegisters(uint64_t* r, uint64_t dest, uint64_t source, uint32_t groups) {
  const uint64_t last = 64ull * (groups - 1);
  if constexpr (kForm == XAudioMixRampForm::kA) {
    r[3] = source + last;
    r[4] = source + last + 48;
    r[5] = dest - source;
    r[6] = (dest - source) + (source + 32 + last);
    r[7] = dest + 48 + last - 32;
    r[8] = dest + 48 + last - 48;
  } else {
    r[3] = ~uint64_t(31);
    r[4] = ~uint64_t(15);
    r[5] = dest - source;
    r[6] = (dest - source) + (source + 32 + last);
    r[7] = dest + 48 + last - 32;
    r[8] = dest + 48 + last - 48;
  }
  r[9] = 0;
  r[10] = dest + 48 + 64ull * groups;
  r[11] = source + 32 + 64ull * groups;
}
// The gain registers every ramp leaves (the gains advanced past its groups).
template <XAudioMixRampForm kForm>
__attribute__((target("avx,fma"))) inline void MixRampGainRegisters(VmxRegisters& x, __m128 g0, __m128 g1, __m128 g2,
                                                                    __m128 g3, const MixRampGains& start) {
  if constexpr (kForm == XAudioMixRampForm::kA) {
    ToRegister(x.vr[0], start.step4);
    ToRegister(x.vr[10], g3);
    ToRegister(x.vr[11], g2);
    ToRegister(x.vr[12], g1);
    ToRegister(x.vr[13], g0);
  } else {
    ToRegister(x.vr[0], g0);
    ToRegister(x.vr[12], g1);
    ToRegister(x.vr[11], g2);
    ToRegister(x.vr[13], g3);
    ToRegister(x.vr61[0], start.three);
    ToRegister(x.vr61[1], start.two);
    ToRegister(x.vr61[2], start.step4);
  }
}

template <bool kSplit = false, XAudioMixRampForm kForm = XAudioMixRampForm::kA>
__attribute__((target("avx,fma"))) inline void MixRampKernel(const Memory& memory, VmxRegisters& x) {
  uint64_t* r = x.gpr;
  const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  const uint32_t samples = uint32_t(r[7]);
  const uint64_t dest = r[3], source = r[4];
  // The cache-touch loop leaves r9, r10, r11.
  const uint32_t lines = samples >> 5;
  if (lines) r[9] = uint64_t(((lines - 1) << 7) & 0xFFFFFF80u);
  r[10] = lines;
  r[11] = lines;
  const __m128 step = LoadGuestVector(memory.Host(uint32_t(r[6]) & ~0xFu), swap);
  MixRampGains gains = MixRampStart(LoadGuestVector(memory.Host(uint32_t(r[5]) & ~0xFu), swap), step);
  __m128 g0 = gains.g[0], g1 = gains.g[1], g2 = gains.g[2], g3 = gains.g[3];
  const __m128 step4 = gains.step4;
  r[11] = samples >> 2;
  const uint32_t groups = MixRampGroups(samples);
  if (groups) {
    uint8_t* d = memory.Host(uint32_t(dest) & ~0xFu);
    const uint8_t* s = memory.Host(uint32_t(source) & ~0xFu);
    MixRampLoop<kSplit>(d, s, groups - 1, gains, swap);
    g0 = gains.g[0], g1 = gains.g[1], g2 = gains.g[2], g3 = gains.g[3];
    d += kMixRampGroup * (groups - 1), s += kMixRampGroup * (groups - 1);
    __m128 last_g0 = g0, last_g1 = g1, last_g2 = g2, last_g3 = g3;
    __m128 d0 = g0, d1 = g0, d2 = g0, d3 = g0, s0 = g0, s1 = g0, s2 = g0, s3 = g0, m0 = g0, m1 = g0, m2 = g0, m3 = g0;
    {
      last_g0 = g0;
      last_g1 = g1;
      last_g2 = g2;
      last_g3 = g3;
      d0 = LoadGuestVector(d, swap);
      d1 = LoadGuestVector(d + 16, swap);
      d2 = LoadGuestVector(d + 32, swap);
      d3 = LoadGuestVector(d + 48, swap);
      s0 = LoadGuestVector(s, swap);
      s1 = LoadGuestVector(s + 16, swap);
      s2 = LoadGuestVector(s + 32, swap), s3 = LoadGuestVector(s + 48, swap);
      m3 = MultiplyAdd<kSplit>(s3, g3, d3);
      m0 = MultiplyAdd<kSplit>(s0, g0, d0);
      m2 = MultiplyAdd<kSplit>(s2, g2, d2);
      m1 = MultiplyAdd<kSplit>(s1, g1, d1);
      g0 = Add(g0, step4);
      g1 = Add(g1, step4);
      g2 = Add(g2, step4);
      g3 = Add(g3, step4);
      StoreGuestVector(d + 48, m3, swap);
      StoreGuestVector(d, m0, swap);
      StoreGuestVector(d + 32, m2, swap);
      StoreGuestVector(d + 16, m1, swap);
    }
    MixRampGroupRegisters<kForm>(r, dest, source, groups);
    if constexpr (kForm == XAudioMixRampForm::kA) {
      ToRegister(x.vr[1], last_g3);
      ToRegister(x.vr[2], d2);
      ToRegister(x.vr[3], d1);
      ToRegister(x.vr[4], d0);
      ToRegister(x.vr[5], s1);
      ToRegister(x.vr[6], m1);
      ToRegister(x.vr[7], m0);
      ToRegister(x.vr[8], m2);
      ToRegister(x.vr[9], m3);
      ToRegister(x.vr[29], last_g2);
      ToRegister(x.vr[30], last_g1);
      ToRegister(x.vr[31], last_g0);
    } else {
      ToRegister(x.vr[1], d2);
      ToRegister(x.vr[2], m0);
      ToRegister(x.vr[3], d1);
      ToRegister(x.vr[4], d0);
      ToRegister(x.vr[5], s1);
      ToRegister(x.vr[6], m3);
      ToRegister(x.vr[7], s0);
      ToRegister(x.vr[8], s2);
      ToRegister(x.vr[9], s3);
      ToRegister(x.vr[10], d3);
      ToRegister(x.vr[30], m2);
      ToRegister(x.vr[31], m1);
    }
  }
  MixRampGainRegisters<kForm>(x, g0, g1, g2, g3, gains);
}
// MixRampKernel with two guest vectors a host vector: the gains [g0 g1] and [g2 g3], the same fused multiply-add and
// adds on each element.
__attribute__((target("avx2,fma"))) inline __m256 FusedMultiplyAdd(__m256 a, __m256 b, __m256 c) {
  __asm__("vfmadd213ps %2, %1, %0" : "+x"(a) : "x"(b), "x"(c));
  return a;
}
__attribute__((target("avx2,fma"))) inline __m256 Add(__m256 a, __m256 b) {
  __asm__("vaddps %2, %1, %0" : "=x"(a) : "x"(a), "x"(b));
  return a;
}
__attribute__((target("avx2,fma"))) inline __m256 Multiply(__m256 a, __m256 b) {
  __asm__("vmulps %2, %1, %0" : "=x"(a) : "x"(a), "x"(b));
  return a;
}
template <bool kSplit>
__attribute__((target("avx2,fma"))) inline __m256 MultiplyAdd(__m256 a, __m256 b, __m256 c) {
  if constexpr (kSplit) {
    return Add(Multiply(a, b), c);
  } else {
    return FusedMultiplyAdd(a, b, c);
  }
}
__attribute__((target("avx2,fma"))) inline __m256 LoadGuestVectors(const uint8_t* p, __m256i swap) {
  return _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)), swap));
}
__attribute__((target("avx2,fma"))) inline void StoreGuestVectors(uint8_t* p, __m256 v, __m256i swap) {
  _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), _mm256_shuffle_epi8(_mm256_castps_si256(v), swap));
}
__attribute__((target("avx2,fma"))) inline __m128 Low(__m256 v) { return _mm256_castps256_ps128(v); }
__attribute__((target("avx2,fma"))) inline __m128 High(__m256 v) { return _mm256_extractf128_ps(v, 1); }
__attribute__((target("avx2,fma"))) inline __m256 Join(__m128 low, __m128 high) {
  return _mm256_insertf128_ps(_mm256_castps128_ps256(low), high, 1);
}
// MixRampLoop with two guest vectors a host vector: the gains [g0 g1] and [g2 g3].
template <bool kSplit = false>
__attribute__((target("avx2,fma"))) inline void MixRampLoopAvx2(uint8_t* d, const uint8_t* s, uint32_t groups,
                                                                __m256& g01, __m256& g23, __m256 step4, __m256i swap) {
  for (uint32_t i = 0; i < groups; ++i, d += kMixRampGroup, s += kMixRampGroup) {
    const __m256 d01 = LoadGuestVectors(d, swap), d23 = LoadGuestVectors(d + 32, swap);
    const __m256 s01 = LoadGuestVectors(s, swap), s23 = LoadGuestVectors(s + 32, swap);
    const __m256 m01 = MultiplyAdd<kSplit>(s01, g01, d01), m23 = MultiplyAdd<kSplit>(s23, g23, d23);
    g01 = Add(g01, step4);
    g23 = Add(g23, step4);
    StoreGuestVectors(d, m01, swap);
    StoreGuestVectors(d + 32, m23, swap);
  }
}

template <bool kSplit = false, XAudioMixRampForm kForm = XAudioMixRampForm::kA>
__attribute__((target("avx2,fma"))) inline void MixRampKernelAvx2(const Memory& memory, VmxRegisters& x) {
  uint64_t* r = x.gpr;
  const __m128i swap128 = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  const __m256i swap = _mm256_broadcastsi128_si256(swap128);
  const uint32_t samples = uint32_t(r[7]);
  const uint64_t dest = r[3], source = r[4];
  const uint32_t lines = samples >> 5;
  if (lines) r[9] = uint64_t(((lines - 1) << 7) & 0xFFFFFF80u);
  r[10] = lines;
  r[11] = lines;
  const __m128 step = LoadGuestVector(memory.Host(uint32_t(r[6]) & ~0xFu), swap128);
  const MixRampGains start = MixRampStart(LoadGuestVector(memory.Host(uint32_t(r[5]) & ~0xFu), swap128), step);
  const __m128 step4_128 = start.step4;
  const __m256 step4 = Join(step4_128, step4_128);
  __m256 g01 = Join(start.g[0], start.g[1]);
  __m256 g23 = Join(start.g[2], start.g[3]);
  r[11] = samples >> 2;
  const uint32_t groups = MixRampGroups(samples);
  if (groups) {
    uint8_t* d = memory.Host(uint32_t(dest) & ~0xFu);
    const uint8_t* s = memory.Host(uint32_t(source) & ~0xFu);
    MixRampLoopAvx2<kSplit>(d, s, groups - 1, g01, g23, step4, swap);
    d += kMixRampGroup * (groups - 1), s += kMixRampGroup * (groups - 1);
    __m256 last01 = g01, last23 = g23, d01 = g01, d23 = g01, s01 = g01, s23 = g01, m01 = g01, m23 = g01;
    {
      last01 = g01;
      last23 = g23;
      d01 = LoadGuestVectors(d, swap);
      d23 = LoadGuestVectors(d + 32, swap);
      s01 = LoadGuestVectors(s, swap);
      s23 = LoadGuestVectors(s + 32, swap);
      m01 = MultiplyAdd<kSplit>(s01, g01, d01);
      m23 = MultiplyAdd<kSplit>(s23, g23, d23);
      g01 = Add(g01, step4);
      g23 = Add(g23, step4);
      StoreGuestVectors(d, m01, swap);
      StoreGuestVectors(d + 32, m23, swap);
    }
    MixRampGroupRegisters<kForm>(r, dest, source, groups);
    if constexpr (kForm == XAudioMixRampForm::kA) {
      ToRegister(x.vr[1], High(last23));
      ToRegister(x.vr[2], Low(d23));
      ToRegister(x.vr[3], High(d01));
      ToRegister(x.vr[4], Low(d01));
      ToRegister(x.vr[5], High(s01));
      ToRegister(x.vr[6], High(m01));
      ToRegister(x.vr[7], Low(m01));
      ToRegister(x.vr[8], Low(m23));
      ToRegister(x.vr[9], High(m23));
      ToRegister(x.vr[29], Low(last23));
      ToRegister(x.vr[30], High(last01));
      ToRegister(x.vr[31], Low(last01));
    } else {
      ToRegister(x.vr[1], Low(d23));
      ToRegister(x.vr[2], Low(m01));
      ToRegister(x.vr[3], High(d01));
      ToRegister(x.vr[4], Low(d01));
      ToRegister(x.vr[5], High(s01));
      ToRegister(x.vr[6], High(m23));
      ToRegister(x.vr[7], Low(s01));
      ToRegister(x.vr[8], Low(s23));
      ToRegister(x.vr[9], High(s23));
      ToRegister(x.vr[10], High(d23));
      ToRegister(x.vr[30], Low(m23));
      ToRegister(x.vr[31], High(m01));
    }
  }
  MixRampGainRegisters<kForm>(x, Low(g01), High(g01), Low(g23), High(g23), start);
}

__attribute__((target("avx"))) inline void FillWords32(uint8_t* to, uint32_t raw, uint32_t count) {
  const __m256i v = _mm256_set1_epi32(int(raw));
  if (count < 8 || (reinterpret_cast<uintptr_t>(to) & 3) != 0) {
    uint32_t i = 0;
    for (; i + 8 <= count; i += 8) _mm256_storeu_si256(reinterpret_cast<__m256i*>(to + 4 * i), v);
    for (; i < count; ++i) std::memcpy(to + 4 * i, &raw, 4);
    return;
  }
  uint8_t* const end = to + 4 * size_t(count);
  _mm256_storeu_si256(reinterpret_cast<__m256i*>(to), v);
  uint8_t* at = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(to) + 32) & ~uintptr_t(31));
  for (; at + 32 <= end; at += 32) _mm256_store_si256(reinterpret_cast<__m256i*>(at), v);
  if (at < end) _mm256_storeu_si256(reinterpret_cast<__m256i*>(end - 32), v);
}
#endif

}  // namespace detail

// What the mix reads and writes: its destination's groups, its source's, the two gain vectors, the stack slot.
inline bool XAudioMixRampAccepts(const VmxRegisters& x) {
#ifdef ANY360_XDK_XAUDIO_X64
  if (!detail::HostHasFma()) return false;
  const uint32_t bytes = detail::MixRampGroups(uint32_t(x.gpr[7])) * detail::kMixRampGroup;
  const uint32_t dest = uint32_t(x.gpr[3]) & ~0xFu, slot = uint32_t(x.gpr[1]) - 8;
  // The slot r31 is saved to and read back from, apart from what the mix writes.
  return IsPlainMemory(dest, bytes) && IsPlainMemory(uint32_t(x.gpr[4]) & ~0xFu, bytes) &&
         IsPlainMemory(uint32_t(x.gpr[5]) & ~0xFu, 16) && IsPlainMemory(uint32_t(x.gpr[6]) & ~0xFu, 16) &&
         IsPlainMemory(slot, 8) && (slot >= dest + bytes || slot + 8 <= dest);
#else
  (void)x;
  return false;
#endif
}
// The bytes it writes in its destination: [at, at + size).
inline Range XAudioMixRampWrite(const VmxRegisters& x) {
  return {uint32_t(x.gpr[3]) & ~0xFu, detail::MixRampGroups(uint32_t(x.gpr[7])) * detail::kMixRampGroup};
}

// On the vector path chosen by the caller: 128-bit (kSse) or 256-bit (kAvx2) host vectors; `madd` the build's vmaddfp.
inline bool XAudioMixRampSimd(const Memory& memory, VmxRegisters& x, HostSimd simd,
                              VectorMultiplyAdd madd = VectorMultiplyAdd::kFused,
                              XAudioMixRampForm form = XAudioMixRampForm::kA) {
#ifdef ANY360_XDK_XAUDIO_X64
  if (!XAudioMixRampAccepts(x)) return false;
  detail::Store64(memory.Host(uint32_t(x.gpr[1]) - 8), detail::ByteSwap64(x.gpr[31]));
  const bool split = madd == VectorMultiplyAdd::kSplit, b = form == XAudioMixRampForm::kB;
  constexpr auto kA = XAudioMixRampForm::kA, kB = XAudioMixRampForm::kB;
  if (UseAvx2(simd) && HostSimdSupport().fma) {
    if (b) {
      split ? detail::MixRampKernelAvx2<true, kB>(memory, x) : detail::MixRampKernelAvx2<false, kB>(memory, x);
    } else {
      split ? detail::MixRampKernelAvx2<true, kA>(memory, x) : detail::MixRampKernelAvx2<false, kA>(memory, x);
    }
  } else {
    if (b) {
      split ? detail::MixRampKernel<true, kB>(memory, x) : detail::MixRampKernel<false, kB>(memory, x);
    } else {
      split ? detail::MixRampKernel<true, kA>(memory, x) : detail::MixRampKernel<false, kA>(memory, x);
    }
  }
  return true;
#else
  (void)memory, (void)x, (void)simd, (void)madd, (void)form;
  return false;
#endif
}
inline bool XAudioMixRamp(const Memory& memory, VmxRegisters& x, VectorMultiplyAdd madd = VectorMultiplyAdd::kFused,
                          XAudioMixRampForm form = XAudioMixRampForm::kA) {
  return XAudioMixRampSimd(memory, x, HostSimd::kAuto, madd, form);
}

// XAudio's fill of a block's buffer with its value (named after what it does; five builds, one a size: 256, 512,
// 1024, 2048 and 4096 floats, the same steps in the three titles at hand): r3 the block, a word, a float at +4, the
// buffer from +8. Eight floats a round, each the block's float read again (lfs) and stored (stfs), then the block's
// first word set to 0. lfs and stfs move a single's bits unchanged on the console (a load converts nothing that
// matters for a single stored back): the replacement copies the bits. Leaves f1-f31 alone and f0 the value as a
// double. Declined: memory that is not plain.
inline bool XAudioFillAccepts(uint32_t block, uint32_t floats) {
  return floats <= (1u << 20) && IsPlainMemory(block, 8 + 4 * floats);
}
inline bool XAudioFill(const Memory& memory, uint32_t block, uint32_t floats, uint32_t& value_bits) {
  if (!XAudioFillAccepts(block, floats)) return false;
  uint32_t raw;  // the value as guest memory holds it (big-endian): stored as it is
  std::memcpy(&raw, memory.Host(block + 4), 4);
  uint8_t* to = memory.Host(block + 8);
#ifdef ANY360_XDK_XAUDIO_X64
  if (detail::HostHasFma()) {
    detail::FillWords32(to, raw, floats);
  } else
#endif
  {
    for (uint32_t i = 0; i < floats; ++i) std::memcpy(to + 4 * i, &raw, 4);
  }
  detail::Store32(memory.Host(block), 0);
  value_bits = std::byteswap(raw);
  return true;
}

}  // namespace any360::xdk
