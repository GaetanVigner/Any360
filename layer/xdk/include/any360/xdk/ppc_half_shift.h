#pragma once

#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#else
#include <immintrin.h>
#endif

namespace any360::xdk::half_shift {
// AltiVec Technology Programming Environments Manual, Rev. 3, section 4.2.1.5, tables 4-5 and 4-6.
// Each halfword uses the low log2(16) = 4 bits of its own count. No lanes cross.
#if defined(__aarch64__) || defined(_M_ARM64)
// NEON: cross-compiled for AArch64, never executed.
using Vector = uint16x8_t;
inline int16x8_t Count(Vector b) { return vreinterpretq_s16_u16(vandq_u16(b, vdupq_n_u16(15))); }
inline Vector Vslh(Vector a, Vector b) { return vshlq_u16(a, Count(b)); }
inline Vector Vsrh(Vector a, Vector b) { return vshlq_u16(a, vnegq_s16(Count(b))); }
inline Vector Vsrah(Vector a, Vector b) {
  return vreinterpretq_u16_s16(vshlq_s16(vreinterpretq_s16_u16(a), vnegq_s16(Count(b))));
}
inline Vector Vrlh(Vector a, Vector b) {
  const auto n = Count(b);
  return vorrq_u16(vshlq_u16(a, n), vshlq_u16(a, vsubq_s16(n, vdupq_n_s16(16))));
}
#else
using Vector = __m128i;
#if defined(__AVX512BW__) && defined(__AVX512VL__)
inline Vector Count(Vector b) { return _mm_and_si128(b, _mm_set1_epi16(15)); }
inline Vector Vslh(Vector a, Vector b) { return _mm_sllv_epi16(a, Count(b)); }
inline Vector Vsrh(Vector a, Vector b) { return _mm_srlv_epi16(a, Count(b)); }
inline Vector Vsrah(Vector a, Vector b) { return _mm_srav_epi16(a, Count(b)); }
inline Vector Vrlh(Vector a, Vector b) {
  const auto n = Count(b);
  return _mm_or_si128(_mm_sllv_epi16(a, n), _mm_srlv_epi16(a, _mm_sub_epi16(_mm_set1_epi16(16), n)));
}
#else
// SSE2 barrel shifter. Each stage selects a fixed shift independently in each halfword.
enum class Op { Left, Right, Signed, Rotate };
template <Op op, int bit = 0>
inline Vector Shift(Vector a, Vector b) {
  constexpr int n = 1 << bit;
  const auto mask = _mm_srai_epi16(_mm_slli_epi16(b, 15 - bit), 15);
  Vector shifted;
  if constexpr (op == Op::Left) shifted = _mm_slli_epi16(a, n);
  if constexpr (op == Op::Right) shifted = _mm_srli_epi16(a, n);
  if constexpr (op == Op::Signed) shifted = _mm_srai_epi16(a, n);
  if constexpr (op == Op::Rotate) shifted = _mm_or_si128(_mm_slli_epi16(a, n), _mm_srli_epi16(a, 16 - n));
  const auto result = _mm_or_si128(_mm_and_si128(mask, shifted), _mm_andnot_si128(mask, a));
  if constexpr (bit < 3) return Shift<op, bit + 1>(result, b);
  return result;
}
inline Vector Vslh(Vector a, Vector b) { return Shift<Op::Left>(a, b); }
inline Vector Vsrh(Vector a, Vector b) { return Shift<Op::Right>(a, b); }
inline Vector Vsrah(Vector a, Vector b) { return Shift<Op::Signed>(a, b); }
inline Vector Vrlh(Vector a, Vector b) { return Shift<Op::Rotate>(a, b); }
#endif
#endif
}  // namespace any360::xdk::half_shift
