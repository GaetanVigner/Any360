// The console's results where the titles' recompilation gives others (docs/CPU.md, "The console's results"): what
// tools/ppc_translate.py's statements call for the scalar floating-point instructions. any360/xdk/ppc_model.h stays the
// recompiler's semantics, which the reference models run on; nothing here changes it.
//
// The host's operation gives every number; only its NaNs differ from the PowerPC's: an operand's NaN in the order frA,
// frB, frC, made quiet, its sign and payload kept, and 0x7FF8000000000000 (sign 0) for an invalid operation. So each
// result is tested once for a NaN, the operands are looked at again only then, and the answer does not depend on the
// operand order the compiler picks.
//
// The fused operations need the host's FMA unit (x86-64-v3, which translated code is built for: docs/SDK.md).
#pragma once

#include <bit>
#include <cstdint>

#include <emmintrin.h>

namespace any360::xdk::ppc_console {

#define ANY360_PPC_CONSOLE_INLINE __attribute__((always_inline)) inline
#define ANY360_PPC_CONSOLE_COLD __attribute__((cold, noinline)) inline

inline constexpr uint64_t kDefaultNan = 0x7FF8000000000000ull;
inline constexpr uint64_t kQuietBit = 0x0008000000000000ull;

// The NaN of an operation on first, second, third (frA, frB, frC): the first that is one, made quiet; none: the NaN
// an invalid operation makes.
__attribute__((const)) ANY360_PPC_CONSOLE_COLD double NanOf(double first, double second, double third) {
  for (const double x : {first, second, third}) {
    if (x != x) return std::bit_cast<double>(std::bit_cast<uint64_t>(x) | kQuietBit);
  }
  return std::bit_cast<double>(kDefaultNan);
}

ANY360_PPC_CONSOLE_INLINE bool IsNan(double x) { return __builtin_expect(x != x, 0); }

ANY360_PPC_CONSOLE_INLINE double Settled(double r, double a, double b, double c) {
  return IsNan(r) ? NanOf(a, b, c) : r;
}
ANY360_PPC_CONSOLE_INLINE double Single(double r, double a, double b, double c) {
  return IsNan(r) ? double(float(NanOf(a, b, c))) : double(float(r));
}

ANY360_PPC_CONSOLE_INLINE double Fadd(double a, double b) { return Settled(a + b, a, b, b); }
ANY360_PPC_CONSOLE_INLINE double Fsub(double a, double b) { return Settled(a - b, a, b, b); }
ANY360_PPC_CONSOLE_INLINE double Fmul(double a, double c) { return Settled(a * c, a, c, c); }
ANY360_PPC_CONSOLE_INLINE double Fdiv(double a, double b) { return Settled(a / b, a, b, b); }
ANY360_PPC_CONSOLE_INLINE double Fadds(double a, double b) { return Single(a + b, a, b, b); }
ANY360_PPC_CONSOLE_INLINE double Fsubs(double a, double b) { return Single(a - b, a, b, b); }
ANY360_PPC_CONSOLE_INLINE double Fmuls(double a, double c) { return Single(a * c, a, c, c); }
ANY360_PPC_CONSOLE_INLINE double Fdivs(double a, double b) { return Single(a / b, a, b, b); }

ANY360_PPC_CONSOLE_INLINE double Root(double b) {
  const __m128d x = _mm_set_sd(b);
  return _mm_cvtsd_f64(_mm_sqrt_sd(x, x));
}
ANY360_PPC_CONSOLE_INLINE double Fsqrt(double b) { return Settled(Root(b), b, b, b); }
ANY360_PPC_CONSOLE_INLINE double Fsqrts(double b) { return Single(Root(b), b, b, b); }
// frsqrte: 1 / sqrt(frB) rounded to single; the bits of the console's estimate are unknown, its NaNs are not: the
// result is a double, so a NaN operand keeps its whole payload.
ANY360_PPC_CONSOLE_INLINE double Frsqrte(double b) { return Settled(double(float(1.0 / Root(b))), b, b, b); }

// a * c + b rounded once to double.
ANY360_PPC_CONSOLE_INLINE double Fused(double a, double c, double b) {
#ifdef __FMA__
  return __builtin_fma(a, c, b);
#else
  __asm__("vfmadd213sd %2, %1, %0" : "+x"(a) : "x"(c), "x"(b));
  return a;
#endif
}

// a * c + b rounded to odd (toward zero, the last bit set when inexact): to single after that is one rounding, whatever
// the rounding mode. The guest's mode and the host's flags are put back.
ANY360_PPC_CONSOLE_COLD double FusedToOdd(double a, double c, double b) {
  uint32_t saved, csr;
  __asm__ volatile(
      "stmxcsr %[saved]\n\t"
      "movl %[saved], %%eax\n\t"
      "orl $0x6000, %%eax\n\t"
      "andl $-0x40, %%eax\n\t"
      "movl %%eax, %[csr]\n\t"
      "ldmxcsr %[csr]\n\t"
      "vfmadd213sd %[b], %[c], %[a]\n\t"
      "stmxcsr %[csr]\n\t"
      "ldmxcsr %[saved]"
      : [a] "+x"(a), [saved] "=m"(saved), [csr] "=m"(csr)
      : [b] "x"(b), [c] "x"(c)
      : "eax", "cc");
  constexpr uint32_t kInexact = 0x20;
  return std::bit_cast<double>(std::bit_cast<uint64_t>(a) | uint64_t((csr & kInexact) != 0));
}

// Whether rounding r (a * c + b, already rounded to double) to single may round twice: r half way between two singles,
// or below the smallest normal single, where the half way point is another bit.
ANY360_PPC_CONSOLE_INLINE bool MayRoundTwice(double r) {
  const uint64_t bits = std::bit_cast<uint64_t>(r);
  const bool half = (bits & 0x1FFFFFFFu) == 0x10000000u;
  const bool tiny = (bits << 1) - 1 < (uint64_t(0x381) << 53) - 1;
  return __builtin_expect(half | tiny, 0);
}

// a * c + b, exact enough that rounding it to single is the only rounding of the result.
ANY360_PPC_CONSOLE_INLINE double FusedForSingle(double a, double c, double b) {
  const double r = Fused(a, c, b);
  return MayRoundTwice(r) ? FusedToOdd(a, c, b) : r;
}

ANY360_PPC_CONSOLE_INLINE double Fmadd(double a, double c, double b) { return Settled(Fused(a, c, b), a, b, c); }
ANY360_PPC_CONSOLE_INLINE double Fmsub(double a, double c, double b) { return Settled(Fused(a, c, -b), a, b, c); }
ANY360_PPC_CONSOLE_INLINE double Fmadds(double a, double c, double b) { return Single(FusedForSingle(a, c, b), a, b, c); }
ANY360_PPC_CONSOLE_INLINE double Fmsubs(double a, double c, double b) { return Single(FusedForSingle(a, c, -b), a, b, c); }
// The negated forms: rounded, then negated (the order shows in the modes that round up or down); a NaN is not negated.
ANY360_PPC_CONSOLE_INLINE double Negated(double r, double a, double b, double c) {
  return IsNan(r) ? NanOf(a, b, c) : -r;
}
ANY360_PPC_CONSOLE_INLINE double NegatedSingle(double r, double a, double b, double c) {
  return IsNan(r) ? double(float(NanOf(a, b, c))) : -double(float(r));
}
ANY360_PPC_CONSOLE_INLINE double Fnmadd(double a, double c, double b) { return Negated(Fused(a, c, b), a, b, c); }
ANY360_PPC_CONSOLE_INLINE double Fnmsub(double a, double c, double b) { return Negated(Fused(a, c, -b), a, b, c); }
ANY360_PPC_CONSOLE_INLINE double Fnmadds(double a, double c, double b) {
  return NegatedSingle(FusedForSingle(a, c, b), a, b, c);
}
ANY360_PPC_CONSOLE_INLINE double Fnmsubs(double a, double c, double b) {
  return NegatedSingle(FusedForSingle(a, c, -b), a, b, c);
}

// The word stfs stores: a value that is a single is that single; any other is truncated (its low bits dropped, a NaN's
// too, nothing made quiet), into a denormal below 2^-126.
ANY360_PPC_CONSOLE_COLD uint32_t TruncatedSingle(double value) {
  const uint64_t bits = std::bit_cast<uint64_t>(value);
  const uint32_t exponent = uint32_t(bits >> 52) & 0x7FF;
  const uint32_t sign = uint32_t(bits >> 32) & 0x80000000u;
  if (exponent > 896) return uint32_t(bits >> 32 & 0xC0000000u) | uint32_t(bits >> 29 & 0x3FFFFFFFu);
  if (exponent < 874) return sign;  // undefined by the architecture, but for zero
  const uint64_t significand = (bits & 0x000FFFFFFFFFFFFFull) | 0x0010000000000000ull;
  return sign | uint32_t(significand >> (29 + 897 - exponent));
}
ANY360_PPC_CONSOLE_INLINE uint32_t StoredSingle(double value) {
  const uint64_t bits = std::bit_cast<uint64_t>(value);
  if (__builtin_expect((uint32_t(bits >> 52) & 0x7FF) <= 896, 0)) return TruncatedSingle(value);
  return uint32_t(bits >> 32 & 0xC0000000u) | uint32_t(bits >> 29 & 0x3FFFFFFFu);
}

}  // namespace any360::xdk::ppc_console
