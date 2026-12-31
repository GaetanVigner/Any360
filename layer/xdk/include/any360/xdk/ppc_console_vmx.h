// The console's results for the vector unit's floating-point instructions where the titles' recompilation gives others
// (docs/VMX_FLOAT.md has the rules and their sources): what tools/ppc_translate.py's statements call. As in
// any360/xdk/ppc_console.h, the host's operation gives every number and only a NaN, looked for once in the result,
// sends the operands to code out of line: the first NaN in the order given (vA, vB, vC), made quiet, sign and payload
// kept; 0x7FC00000 when the operation makes one. The functions run with the host's flush mode on, as the vector unit's
// non-Java mode; the fused ones need its FMA unit.
//
// Of the VMX128 multiply-adds no document says which of two NaNs is kept: the order here is then the VMX one's.
#pragma once

#include <cmath>
#include <cstdint>
#include <initializer_list>

#include <immintrin.h>

namespace any360::xdk::ppc_console {

#define ANY360_PPC_VMX_INLINE __attribute__((always_inline, target("sse4.1"))) inline
#define ANY360_PPC_VMX_COLD __attribute__((cold, noinline, target("sse4.1"))) inline

ANY360_PPC_VMX_INLINE __m128 VmxSign() { return _mm_castsi128_ps(_mm_set1_epi32(int(0x80000000u))); }
ANY360_PPC_VMX_INLINE bool AnyNan(__m128 x) { return __builtin_expect(_mm_movemask_ps(_mm_cmpunord_ps(x, x)) != 0, 0); }

ANY360_PPC_VMX_COLD __m128 VmxNans(__m128 r, __m128 first, __m128 second, __m128 third) {
  const __m128 quiet = _mm_castsi128_ps(_mm_set1_epi32(0x00400000));
  __m128 nan = _mm_castsi128_ps(_mm_set1_epi32(0x7FC00000));
  for (const __m128 x : {third, second, first}) nan = _mm_blendv_ps(nan, _mm_or_ps(x, quiet), _mm_cmpunord_ps(x, x));
  return _mm_blendv_ps(r, nan, _mm_cmpunord_ps(r, r));
}
ANY360_PPC_VMX_INLINE __m128 VmxSettled(__m128 r, __m128 first, __m128 second, __m128 third) {
  return AnyNan(r) ? VmxNans(r, first, second, third) : r;
}

ANY360_PPC_VMX_INLINE __m128 Vaddfp(__m128 a, __m128 b) { return VmxSettled(_mm_add_ps(a, b), a, b, b); }
ANY360_PPC_VMX_INLINE __m128 Vsubfp(__m128 a, __m128 b) { return VmxSettled(_mm_sub_ps(a, b), a, b, b); }
ANY360_PPC_VMX_INLINE __m128 Vmulfp(__m128 a, __m128 b) { return VmxSettled(_mm_mul_ps(a, b), a, b, b); }

// a * c + b and -(a * c - b), rounded once; the NaN order a, b, c.
ANY360_PPC_VMX_INLINE __m128 Vmaddfp(__m128 a, __m128 c, __m128 b) {
  __m128 r = a;
  __asm__("vfmadd213ps %2, %1, %0" : "+x"(r) : "x"(c), "x"(b));
  return VmxSettled(r, a, b, c);
}
ANY360_PPC_VMX_INLINE __m128 Vnmsubfp(__m128 a, __m128 c, __m128 b) {
  __m128 r = a;
  __asm__("vfmsub213ps %2, %1, %0" : "+x"(r) : "x"(c), "x"(b));
  return VmxSettled(_mm_xor_ps(r, VmxSign()), a, b, c);
}

// The host's maxps / minps give the second operand for two zeros: both orders, and the sign bits joined, give +0 (max)
// and -0 (min) whichever comes first; equal numbers are the same bits.
ANY360_PPC_VMX_COLD __m128 VmxOperandNans(__m128 r, __m128 a, __m128 b) {
  const __m128 nan = _mm_cmpunord_ps(a, b);
  return VmxNans(_mm_or_ps(r, nan), a, b, b);
}
ANY360_PPC_VMX_INLINE bool AnyNan(__m128 a, __m128 b) {
  return __builtin_expect(_mm_movemask_ps(_mm_cmpunord_ps(a, b)) != 0, 0);
}
ANY360_PPC_VMX_INLINE __m128 Vmaxfp(__m128 a, __m128 b) {
  const __m128 r = _mm_and_ps(_mm_max_ps(a, b), _mm_max_ps(b, a));
  return AnyNan(a, b) ? VmxOperandNans(r, a, b) : r;
}
ANY360_PPC_VMX_INLINE __m128 Vminfp(__m128 a, __m128 b) {
  const __m128 r = _mm_or_ps(_mm_min_ps(a, b), _mm_min_ps(b, a));
  return AnyNan(a, b) ? VmxOperandNans(r, a, b) : r;
}

// vcmpbfp: bit 31 where a <= b does not hold, bit 30 where a >= -b does not; neither holds of a NaN.
ANY360_PPC_VMX_INLINE __m128 Vcmpbfp(__m128 a, __m128 b) {
  const __m128 above = _mm_cmpnle_ps(a, b), below = _mm_cmpnge_ps(a, _mm_xor_ps(b, VmxSign()));
  return _mm_or_ps(_mm_and_ps(above, VmxSign()), _mm_and_ps(below, _mm_castsi128_ps(_mm_set1_epi32(0x40000000))));
}

// vexptefp's operand: held to [-127, 128], where any360/xdk/ppc_model.h's estimate gives +0 and +inf; a NaN goes through.
ANY360_PPC_VMX_INLINE __m128 VexptefpOperand(__m128 x) {
  return _mm_min_ps(_mm_set1_ps(128.0f), _mm_max_ps(_mm_set1_ps(-127.0f), x));
}

// vlogefp: -inf for a zero or a denormal of either sign (non-Java mode), 0x7FC00000 for a negative number, a NaN made
// quiet; `r` the estimate of the other elements.
ANY360_PPC_VMX_COLD __m128 VlogefpSpecial(__m128 r, __m128 x) {
  const __m128i exponent = _mm_and_si128(_mm_castps_si128(x), _mm_set1_epi32(0x7F800000));
  const __m128 zero = _mm_castsi128_ps(_mm_cmpeq_epi32(exponent, _mm_setzero_si128()));
  const __m128 nan = _mm_cmpunord_ps(x, x);
  r = _mm_blendv_ps(r, _mm_castsi128_ps(_mm_set1_epi32(0x7FC00000)), x);
  r = _mm_blendv_ps(r, _mm_or_ps(x, _mm_castsi128_ps(_mm_set1_epi32(0x00400000))), nan);
  return _mm_blendv_ps(r, _mm_castsi128_ps(_mm_set1_epi32(int(0xFF800000u))), zero);
}
ANY360_PPC_VMX_INLINE __m128 Vlogefp(__m128 estimate, __m128 x) {
  const __m128i bits = _mm_castps_si128(x);
  // 0x00800000 to 0x7F7FFFFF: the positive normals.
  const __m128i usual = _mm_and_si128(_mm_cmpgt_epi32(bits, _mm_set1_epi32(0x007FFFFF)),
                                      _mm_cmplt_epi32(bits, _mm_set1_epi32(0x7F800000)));
  return __builtin_expect(_mm_movemask_epi8(usual) != 0xFFFF, 0) ? VlogefpSpecial(estimate, x) : estimate;
}

// vrsqrtefp: any360/xdk/ppc_model.h's estimate, bit for bit, on the four elements at once and without its table of
// 32,768 results: the exponent's low bit and the mantissa's top four bits pick one of 32 coefficients, the next ten
// bits interpolate, and the sum (below 2^25 exactly when the exponent is odd) is rounded to nearest, ties to even.
ANY360_PPC_VMX_COLD __m128i VrsqrtefpSpecial(__m128i r, __m128i b) {
  const __m128i infinity = _mm_set1_epi32(0x7F800000), sign = _mm_and_si128(b, _mm_set1_epi32(int(0x80000000u)));
  const __m128i zero = _mm_cmpeq_epi32(_mm_and_si128(b, infinity), _mm_setzero_si128());
  const __m128 nan = _mm_cmpunord_ps(_mm_castsi128_ps(b), _mm_castsi128_ps(b));
  r = _mm_andnot_si128(_mm_cmpeq_epi32(b, infinity), r);
  __m128 x = _mm_blendv_ps(_mm_castsi128_ps(r), _mm_castsi128_ps(_mm_set1_epi32(0x7FC00000)), _mm_castsi128_ps(b));
  x = _mm_blendv_ps(x, _mm_castsi128_ps(_mm_or_si128(b, _mm_set1_epi32(0x00400000))), nan);
  return _mm_castps_si128(_mm_blendv_ps(x, _mm_castsi128_ps(_mm_or_si128(sign, infinity)), _mm_castsi128_ps(zero)));
}
__attribute__((target("avx2"))) inline __m128 Vrsqrtefp(__m128 source) {
  const __m128i b = _mm_castps_si128(source);
  const __m256i index = _mm256_castsi128_si256(_mm_srli_epi32(b, 19));  // vpermd reads its low three bits
  const auto pick = [index](__m256i eight) __attribute__((always_inline, target("avx2"))) {
    return _mm_castsi128_ps(_mm256_castsi256_si128(_mm256_permutevar8x32_epi32(eight, index)));
  };
  const __m128 bit3 = _mm_castsi128_ps(_mm_slli_epi32(b, 9)), bit4 = _mm_castsi128_ps(_mm_slli_epi32(b, 8));
  const __m128 even = _mm_blendv_ps(
      pick(_mm256_setr_epi32(0x568B4FD, 0x4F3AF97, 0x48DAAA5, 0x435A618, 0x3E7A1E4, 0x3A29DFE, 0x3659A5C, 0x32E96F8)),
      pick(_mm256_setr_epi32(0x2FC93CA, 0x2D090CE, 0x2A88DFE, 0x2838B57, 0x26188D4, 0x2438673, 0x2268431, 0x20B820B)), bit3);
  const __m128 odd = _mm_blendv_ps(
      pick(_mm256_setr_epi32(0x3D27FFA, 0x3807C29, 0x33878AA, 0x2F97572, 0x2C27279, 0x2926FB7, 0x2666D26, 0x23F6AC0)),
      pick(_mm256_setr_epi32(0x21D6881, 0x1FD6665, 0x1E16468, 0x1C76287, 0x1AF60C1, 0x1995F12, 0x1855D79, 0x1735BF4)), bit3);
  const __m128i coefficient = _mm_castps_si128(_mm_blendv_ps(even, odd, bit4));
  // The coefficient's high half times the ten bits, both in the high halves; its low half is the value at their zero.
  const __m128i fall = _mm_madd_epi16(coefficient, _mm_and_si128(_mm_slli_epi32(b, 7), _mm_set1_epi32(0x03FF0000)));
  __m128i estimate = _mm_sub_epi32(_mm_srli_epi32(_mm_slli_epi32(coefficient, 16), 6), fall);
  const __m128i one = _mm_set1_epi32(1);
  estimate = _mm_sllv_epi32(estimate, _mm_and_si128(_mm_srli_epi32(b, 23), one));
  const __m128i tie = _mm_and_si128(_mm_srli_epi32(estimate, 2), one);
  const __m128i rounded = _mm_srli_epi32(_mm_add_epi32(_mm_add_epi32(estimate, one), tie), 2);
  // The exponent halved, upwards.
  const __m128i halved =
      _mm_and_si128(_mm_srli_epi32(_mm_add_epi32(b, _mm_set1_epi32(0x00800000)), 1), _mm_set1_epi32(0x7F800000));
  const __m128i r = _mm_sub_epi32(_mm_add_epi32(rounded, _mm_set1_epi32(0x5E800000)), halved);
  const __m128i usual = _mm_and_si128(_mm_cmpgt_epi32(b, _mm_set1_epi32(0x007FFFFF)),
                                      _mm_cmplt_epi32(b, _mm_set1_epi32(0x7F800000)));
  return _mm_castsi128_ps(__builtin_expect(_mm_movemask_epi8(usual) != 0xFFFF, 0) ? VrsqrtefpSpecial(r, b) : r);
}

}  // namespace any360::xdk::ppc_console
