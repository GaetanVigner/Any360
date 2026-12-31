// The console's VMX floating-point rules as a scalar reference, for Any360's tests only: one element of an
// instruction from its operands' bits, by register field (vA, vB, vC; vD for the VMX128 forms that read it).
// Written from the rules docs/VMX_FLOAT.md cites (IBM's Vector/SIMD Multimedia Extension Technology Programming
// Environments Manual, v2.06, 2005), not from any translated code. A result says whether the documents settle it:
// kSettled (these bits), kEstimate (the documents bound the error, the bits are the implementation's) or kUnknown
// (no document settles it; `unknown` says what). nj is VSCR[NJ] (non-Java mode). Check() classes a result: an unknown
// case is a difference, never expected, until data from a real console settles it.
#pragma once

#include <xmmintrin.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>

#pragma clang fp contract(off)

namespace any360::cpu::vmx_reference {

enum class Kind : uint8_t { kSettled, kEstimate, kUnknown };

struct Result {
  uint32_t bits = 0;
  Kind kind = Kind::kSettled;
  double exact = 0;
  double bound = 0;
  bool absolute = false;
  double relative_bound = 0;
  double relative_unless_near_one = 0;
  const char* unknown = nullptr;
};

struct Cr6 {
  bool lt = false, gt = false, eq = false, so = false;
  bool operator==(const Cr6&) const = default;
};

inline constexpr uint32_t kDefaultNaN = 0x7FC00000u;
inline constexpr uint32_t kQuietBit = 0x00400000u;
inline constexpr uint32_t kSign = 0x80000000u;

inline bool IsNaN(uint32_t x) { return (x & 0x7F800000u) == 0x7F800000u && (x & 0x007FFFFFu); }
inline bool IsInf(uint32_t x) { return (x & 0x7FFFFFFFu) == 0x7F800000u; }
inline bool IsZero(uint32_t x) { return (x & 0x7FFFFFFFu) == 0; }
inline bool IsDenormal(uint32_t x) { return (x & 0x7F800000u) == 0 && (x & 0x007FFFFFu); }
inline bool Negative(uint32_t x) { return (x & kSign) != 0; }
inline float F(uint32_t x) { return std::bit_cast<float>(x); }
inline uint32_t B(float x) { return std::bit_cast<uint32_t>(x); }

namespace detail {

// The host's default floating-point environment (round to nearest, no flush) for the reference's own arithmetic.
class DefaultEnvironment {
 public:
  DefaultEnvironment() : saved_(_mm_getcsr()) { _mm_setcsr(0x1F80u); }
  ~DefaultEnvironment() { _mm_setcsr(saved_); }

 private:
  uint32_t saved_;
};

inline constexpr const char* kTinyRoundsUp =
    "a result tiny before rounding that rounds to 2^-126 in non-Java mode (kept as a normal, or cleared as an underflow)";

// In non-Java mode, a result whose exact magnitude is below 2^-126 but that rounds to +-2^-126.
inline bool RoundsUpToNormal(uint32_t rounded, double magnitude, bool nj) {
  return nj && (rounded & 0x7FFFFFFFu) == 0x00800000u && magnitude < 0x1p-126;
}

inline Result Settled(uint32_t bits) { return Result{bits, Kind::kSettled}; }
inline Result Unknown(const char* what) {
  Result r;
  r.kind = Kind::kUnknown;
  r.unknown = what;
  return r;
}

// Non-Java mode reads a denormal operand as the zero of its sign.
inline uint32_t In(uint32_t x, bool nj) { return nj && IsDenormal(x) ? (x & kSign) : x; }
// ... and gives the zero of its sign for a denormal result.
inline uint32_t Out(uint32_t x, bool nj) { return nj && IsDenormal(x) ? (x & kSign) : x; }

// The NaN operand an instruction returns: the first NaN in field order, made quiet.
inline bool FirstNaN(std::initializer_list<uint32_t> fields, uint32_t& out) {
  for (uint32_t x : fields) {
    if (IsNaN(x)) {
      out = x | kQuietBit;
      return true;
    }
  }
  return false;
}
inline int NaNCount(std::initializer_list<uint32_t> fields) {
  int n = 0;
  for (uint32_t x : fields) n += IsNaN(x);
  return n;
}

// a * c + b rounded once to single (a, b, c finite singles): the double sum rounded to odd, then to single.
inline float Fused(float a, float c, float b) {
  const double p = double(a) * double(c);
  double s = p + double(b);
  const double bp = s - p;
  const double err = (p - (s - bp)) + (double(b) - bp);
  if (err != 0 && (std::bit_cast<uint64_t>(s) & 1) == 0)
    s = std::nextafter(s, err > 0 ? std::numeric_limits<double>::infinity() : -std::numeric_limits<double>::infinity());
  return float(s);
}

// a * c + b for the multiply-adds, with b's sign flipped first when subtract is set: the NaN in `order`, the default
// NaN for 0 * inf and for an infinite product against an infinity of the other sign, else rounded once.
inline Result MultiplyAdd(uint32_t a, uint32_t c, uint32_t b, bool subtract, std::initializer_list<uint32_t> order,
                          bool nj) {
  DefaultEnvironment env;
  a = In(a, nj), b = In(b, nj), c = In(c, nj);
  uint32_t nan;
  if (FirstNaN(order, nan)) return Settled(nan);
  if ((IsInf(a) && IsZero(c)) || (IsZero(a) && IsInf(c))) return Settled(kDefaultNaN);
  const uint32_t addend = subtract ? b ^ kSign : b;
  const bool product_inf = IsInf(a) || IsInf(c);
  const uint32_t product_sign = (a ^ c) & kSign;
  if (product_inf && IsInf(addend) && (addend & kSign) != product_sign) return Settled(kDefaultNaN);
  uint32_t r;
  if (product_inf) r = product_sign | 0x7F800000u;
  else if (IsInf(addend)) r = addend;
  else {
    r = B(Fused(F(a), F(c), F(addend)));
    if (RoundsUpToNormal(r, std::fabs(double(F(a)) * double(F(c)) + double(F(addend))), nj))
      return Unknown(kTinyRoundsUp);
  }
  return Settled(Out(r, nj));
}

inline Result Binary(uint32_t a, uint32_t b, char op, bool nj) {
  DefaultEnvironment env;
  a = In(a, nj), b = In(b, nj);
  uint32_t nan;
  if (FirstNaN({a, b}, nan)) return Settled(nan);
  double r = 0;
  if (op == '+') {
    if (IsInf(a) && IsInf(b) && Negative(a) != Negative(b)) return Settled(kDefaultNaN);
    r = double(F(a)) + double(F(b));
  } else if (op == '-') {
    if (IsInf(a) && IsInf(b) && Negative(a) == Negative(b)) return Settled(kDefaultNaN);
    r = double(F(a)) - double(F(b));
  } else {
    if ((IsInf(a) && IsZero(b)) || (IsZero(a) && IsInf(b))) return Settled(kDefaultNaN);
    r = double(F(a)) * double(F(b));
    if (RoundsUpToNormal(B(float(r)), std::fabs(r), nj)) return Unknown(kTinyRoundsUp);
  }
  return Settled(Out(B(float(r)), nj));
}

inline Result Estimate(double exact, double bound, bool absolute, bool nj) {
  Result r;
  r.kind = Kind::kEstimate;
  r.exact = exact;
  r.bound = bound;
  r.absolute = absolute;
  r.bits = Out(B(float(exact)), nj);
  return r;
}

}  // namespace detail

// vaddfp vD,vA,vB: vA + vB.
inline Result Vaddfp(uint32_t va, uint32_t vb, bool nj) { return detail::Binary(va, vb, '+', nj); }
// vsubfp vD,vA,vB: vA - vB.
inline Result Vsubfp(uint32_t va, uint32_t vb, bool nj) { return detail::Binary(va, vb, '-', nj); }

// vmaddfp vD,vA,vC,vB: vA * vC + vB rounded once; NaN precedence vA, vB, vC.
inline Result Vmaddfp(uint32_t va, uint32_t vb, uint32_t vc, bool nj) {
  return detail::MultiplyAdd(va, vc, vb, false, {va, vb, vc}, nj);
}
// vnmsubfp vD,vA,vC,vB: -(vA * vC - vB) rounded once; a NaN result is not negated.
inline Result Vnmsubfp(uint32_t va, uint32_t vb, uint32_t vc, bool nj) {
  const Result r = detail::MultiplyAdd(va, vc, vb, true, {va, vb, vc}, nj);
  if (r.kind != Kind::kSettled || IsNaN(r.bits)) return r;
  return detail::Settled(r.bits ^ kSign);
}

// The VMX128 forms: their values follow the VMX instruction of the same name; which field the hardware treats as
// vA, vB or vC (and so which NaN wins when two or more operands are NaNs) is in no public document.
inline constexpr const char* kVmx128NaNOrder = "which NaN of two or more (no document gives the VMX128 fields' roles)";

// vmulfp128 vD,vA,vB: vA * vB; no VMX instruction of that name, so two NaNs are unknown.
inline Result Vmulfp128(uint32_t va, uint32_t vb, bool nj) {
  if (detail::NaNCount({va, vb}) >= 2) return detail::Unknown(kVmx128NaNOrder);
  return detail::Binary(va, vb, '*', nj);
}
// vmaddfp128 vD,vA,vB,vD: vA * vB + vD.
inline Result Vmaddfp128(uint32_t va, uint32_t vb, uint32_t vd, bool nj) {
  if (detail::NaNCount({va, vb, vd}) >= 2) return detail::Unknown(kVmx128NaNOrder);
  return detail::MultiplyAdd(va, vb, vd, false, {va, vb, vd}, nj);
}
// vmaddcfp128 vD,vA,vD,vB: vA * vD + vB.
inline Result Vmaddcfp128(uint32_t va, uint32_t vb, uint32_t vd, bool nj) {
  if (detail::NaNCount({va, vb, vd}) >= 2) return detail::Unknown(kVmx128NaNOrder);
  return detail::MultiplyAdd(va, vd, vb, false, {va, vb, vd}, nj);
}
// vnmsubfp128 vD,vA,vB,vD: -(vA * vB - vD).
inline Result Vnmsubfp128(uint32_t va, uint32_t vb, uint32_t vd, bool nj) {
  if (detail::NaNCount({va, vb, vd}) >= 2) return detail::Unknown(kVmx128NaNOrder);
  const Result r = detail::MultiplyAdd(va, vb, vd, true, {va, vb, vd}, nj);
  if (r.kind != Kind::kSettled || IsNaN(r.bits)) return r;
  return detail::Settled(r.bits ^ kSign);
}
// vmsum3fp128 / vmsum4fp128: no public document gives their rounding, their order of sums or their NaNs.
inline Result Vmsumfp128() {
  return detail::Unknown("the dot product's rounding, order of sums and NaNs (no public document)");
}

// vmaxfp / vminfp: a NaN operand gives the first NaN quieted; max(+0, -0) = +0,
// min(+0, -0) = -0 in either order.
inline Result Vmaxfp(uint32_t va, uint32_t vb, bool nj) {
  va = detail::In(va, nj), vb = detail::In(vb, nj);
  uint32_t nan;
  if (detail::FirstNaN({va, vb}, nan)) return detail::Settled(nan);
  if (IsZero(va) && IsZero(vb)) return detail::Settled(va & vb & kSign);
  return detail::Settled(F(va) > F(vb) ? va : vb);
}
inline Result Vminfp(uint32_t va, uint32_t vb, bool nj) {
  va = detail::In(va, nj), vb = detail::In(vb, nj);
  uint32_t nan;
  if (detail::FirstNaN({va, vb}, nan)) return detail::Settled(nan);
  if (IsZero(va) && IsZero(vb)) return detail::Settled((va | vb) & kSign);
  return detail::Settled(F(va) < F(vb) ? va : vb);
}

// The compares: all ones when the relation holds, 0 otherwise; a NaN compares false.
inline Result Vcmpeqfp(uint32_t va, uint32_t vb, bool nj) {
  va = detail::In(va, nj), vb = detail::In(vb, nj);
  return detail::Settled(!IsNaN(va) && !IsNaN(vb) && F(va) == F(vb) ? 0xFFFFFFFFu : 0u);
}
inline Result Vcmpgefp(uint32_t va, uint32_t vb, bool nj) {
  va = detail::In(va, nj), vb = detail::In(vb, nj);
  return detail::Settled(!IsNaN(va) && !IsNaN(vb) && F(va) >= F(vb) ? 0xFFFFFFFFu : 0u);
}
inline Result Vcmpgtfp(uint32_t va, uint32_t vb, bool nj) {
  va = detail::In(va, nj), vb = detail::In(vb, nj);
  return detail::Settled(!IsNaN(va) && !IsNaN(vb) && F(va) > F(vb) ? 0xFFFFFFFFu : 0u);
}
// vcmpbfp: bit 31 when vA <= vB fails, bit 30 when vA >= -vB fails; a NaN in vA or vB sets both.
inline Result Vcmpbfp(uint32_t va, uint32_t vb, bool nj) {
  va = detail::In(va, nj), vb = detail::In(vb, nj);
  if (IsNaN(va) || IsNaN(vb)) return detail::Settled(0xC0000000u);
  const bool le = F(va) <= F(vb);
  const bool ge = F(va) >= -F(vb);
  return detail::Settled((le ? 0u : 0x80000000u) | (ge ? 0u : 0x40000000u));
}
// cr6 of vcmpeqfp. / vcmpgefp. / vcmpgtfp.: lt when every element is all ones, eq when every one is 0.
inline Cr6 Cr6Compare(const uint32_t (&elements)[4]) {
  Cr6 c;
  c.lt = elements[0] == 0xFFFFFFFFu && elements[1] == 0xFFFFFFFFu && elements[2] == 0xFFFFFFFFu &&
         elements[3] == 0xFFFFFFFFu;
  c.eq = !(elements[0] | elements[1] | elements[2] | elements[3]);
  return c;
}
// cr6 of vcmpbfp.: 0b00 || all within bounds || 0.
inline Cr6 Cr6Bounds(const uint32_t (&elements)[4]) {
  Cr6 c;
  c.eq = !(elements[0] | elements[1] | elements[2] | elements[3]);
  return c;
}

// vrefp: within one part in 4096 of 1/x; -inf -> -0, -0 -> -inf, +0 -> +inf, +inf -> +0,
// NaN -> the NaN quieted.
inline Result Vrefp(uint32_t vb, bool nj) {
  detail::DefaultEnvironment env;
  vb = detail::In(vb, nj);
  if (IsNaN(vb)) return detail::Settled(vb | kQuietBit);
  if (IsZero(vb)) return detail::Settled((vb & kSign) | 0x7F800000u);
  if (IsInf(vb)) return detail::Settled(vb & kSign);
  return detail::Estimate(1.0 / double(F(vb)), 1.0 / 4096, false, nj);
}
// vrsqrtefp: within one part in 4096 of 1/sqrt(x); -inf and negative
// numbers -> the default NaN, -0 -> -inf, +0 -> +inf, +inf -> +0, NaN -> the NaN quieted.
inline Result Vrsqrtefp(uint32_t vb, bool nj) {
  detail::DefaultEnvironment env;
  vb = detail::In(vb, nj);
  if (IsNaN(vb)) return detail::Settled(vb | kQuietBit);
  if (IsZero(vb)) return detail::Settled((vb & kSign) | 0x7F800000u);
  if (Negative(vb)) return detail::Settled(kDefaultNaN);
  if (IsInf(vb)) return detail::Settled(0);
  return detail::Estimate(1.0 / std::sqrt(double(F(vb))), 1.0 / 4096, false, nj);
}
// vexptefp: within one part in 16 of 2^x, exact when x is an integer and 2^x is not 0 or
// +inf; -inf -> +0, +-0 -> +1, +inf -> +inf, NaN -> the NaN quieted.
inline Result Vexptefp(uint32_t vb, bool nj) {
  detail::DefaultEnvironment env;
  vb = detail::In(vb, nj);
  if (IsNaN(vb)) return detail::Settled(vb | kQuietBit);
  if (vb == 0xFF800000u) return detail::Settled(0);
  if (IsZero(vb)) return detail::Settled(0x3F800000u);
  if (vb == 0x7F800000u) return detail::Settled(0x7F800000u);
  const double x = F(vb);
  const double exact = std::exp2(x);
  const float rounded = float(exact);
  if (x == std::floor(x) && rounded != 0 && !std::isinf(rounded)) return detail::Settled(detail::Out(B(rounded), nj));
  return detail::Estimate(exact, 1.0 / 16, false, nj);
}
// vlogefp: within 2^-5 of log2(x), and within one part in 8 unless
// |x - 1| <= 1/8; -inf and negative numbers -> the default NaN, +-0 -> -inf, +inf -> +inf, NaN -> the NaN quieted.
inline Result Vlogefp(uint32_t vb, bool nj) {
  detail::DefaultEnvironment env;
  vb = detail::In(vb, nj);
  if (IsNaN(vb)) return detail::Settled(vb | kQuietBit);
  if (IsZero(vb)) return detail::Settled(0xFF800000u);
  if (Negative(vb)) return detail::Settled(kDefaultNaN);
  if (IsInf(vb)) return detail::Settled(0x7F800000u);
  const double x = F(vb);
  Result r = detail::Estimate(std::log2(x), 1.0 / 32, true, nj);
  r.relative_bound = 1.0 / 8;
  r.relative_unless_near_one = std::fabs(x - 1) <= 1.0 / 8 ? 1.0 : 0.0;
  return r;
}

// vctsxs / vctuxs: vB * 2^UIMM truncated, saturated to the
// word's range; a NaN gives 0. The SAT bit is not modelled.
inline Result Vctsxs(uint32_t vb, uint32_t uimm, bool nj) {
  detail::DefaultEnvironment env;
  vb = detail::In(vb, nj);
  if (IsNaN(vb)) return detail::Settled(0);
  const double v = std::trunc(double(F(vb)) * std::ldexp(1.0, int(uimm)));
  if (v >= 2147483647.0) return detail::Settled(0x7FFFFFFFu);
  if (v <= -2147483648.0) return detail::Settled(0x80000000u);
  return detail::Settled(uint32_t(int32_t(v)));
}
inline Result Vctuxs(uint32_t vb, uint32_t uimm, bool nj) {
  detail::DefaultEnvironment env;
  vb = detail::In(vb, nj);
  if (IsNaN(vb)) return detail::Settled(0);
  const double v = std::trunc(double(F(vb)) * std::ldexp(1.0, int(uimm)));
  if (v <= 0) return detail::Settled(0);
  if (v >= 4294967295.0) return detail::Settled(0xFFFFFFFFu);
  return detail::Settled(uint32_t(v));
}
// vcfsx / vcfux: the word converted to the nearest single, divided by 2^UIMM.
inline Result Vcfsx(uint32_t vb, uint32_t uimm) {
  detail::DefaultEnvironment env;
  return detail::Settled(B(float(double(int32_t(vb))) * std::ldexp(1.0f, -int(uimm))));
}
inline Result Vcfux(uint32_t vb, uint32_t uimm) {
  detail::DefaultEnvironment env;
  return detail::Settled(B(float(double(vb)) * std::ldexp(1.0f, -int(uimm))));
}

// vrfin / vrfiz / vrfip / vrfim: to an integer in single, to nearest
// (IEEE's: ties to even), toward zero, toward +inf, toward -inf; the sign of a zero result is the operand's; a NaN
// gives the NaN quieted.
inline Result Vrfi(uint32_t vb, char mode, bool nj) {
  detail::DefaultEnvironment env;
  vb = detail::In(vb, nj);
  if (IsNaN(vb)) return detail::Settled(vb | kQuietBit);
  if (IsInf(vb)) return detail::Settled(vb);
  const double x = F(vb);
  double r = mode == 'n' ? std::nearbyint(x) : mode == 'z' ? std::trunc(x) : mode == 'p' ? std::ceil(x) : std::floor(x);
  r = std::copysign(r, x);
  return detail::Settled(B(float(r)));
}

// Whether the bits a translation gave are admissible: the settled bits, or, for an estimate, a value within the
// bound (an estimate that is not representable as a normal single under nj may be the zero or infinity of its sign).
// One operand set in both modes: the result when both modes give the same, else unknown (the console's NJ state is
// in no public document).
inline Result EitherMode(const Result& non_java, const Result& java) {
  if (non_java.kind == java.kind && non_java.bits == java.bits) return non_java;
  return detail::Unknown("the result depends on VSCR[NJ], whose state on the console no document gives");
}

inline bool Admits(const Result& r, uint32_t got, bool nj) {
  if (r.kind == Kind::kSettled) return got == r.bits;
  if (r.kind == Kind::kUnknown) return false;
  if (IsNaN(got)) return false;
  const double g = F(got);
  const double e = r.exact;
  if (std::signbit(g) != std::signbit(e) && g != 0) return false;
  const double magnitude = std::fabs(e);
  const double max_float = std::numeric_limits<float>::max();
  if (std::isinf(g)) return r.absolute ? false : magnitude * (1 - r.bound) > max_float;
  const double smallest = nj ? 0x1p-126 : 0x1p-149;
  if (g == 0 && !r.absolute) return magnitude * (1 + r.bound) < smallest;
  const double error = std::fabs(g - e);
  if (r.absolute) {
    if (error > r.bound) return false;
    if (r.relative_bound > 0 && r.relative_unless_near_one == 0 && error > r.relative_bound * magnitude) return false;
    return true;
  }
  return error <= r.bound * magnitude;
}

enum class Verdict : uint8_t { kExpected, kWithinBound, kDifferent, kDifferentUnknown };

// A result against the reference: the reference's bits (or within an estimate's bound), different, or different with
// the console's result unknown.
inline Verdict Check(const Result& r, uint32_t got, bool nj) {
  if (r.kind == Kind::kUnknown) return Verdict::kDifferentUnknown;
  if (!Admits(r, got, nj)) return Verdict::kDifferent;
  return r.kind == Kind::kEstimate ? Verdict::kWithinBound : Verdict::kExpected;
}

inline bool Passes(Verdict v) { return v == Verdict::kExpected || v == Verdict::kWithinBound; }

inline const char* VerdictText(Verdict v) {
  switch (v) {
    case Verdict::kExpected: return "expected";
    case Verdict::kWithinBound: return "within bound";
    case Verdict::kDifferent: return "different";
    case Verdict::kDifferentUnknown: return "different, console's result unknown";
  }
  return "";
}

}  // namespace any360::cpu::vmx_reference
