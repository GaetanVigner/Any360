// The console's scalar floating-point results in integer arithmetic only: no floating-point operation of the host, so
// that neither the translation nor the host's rounding, NaNs or flush modes can agree with themselves. A number is
// sign * significand * 2^exponent with a 128-bit significand and a sticky bit for what is below it.
//
// Sources, by rule (isa_differences.json names the documents):
// - "PEM": PowerPC Microprocessor Family, The Programming Environments Manual, chapter 8 (pem8, 10 June 2003), the copy
//   in the ReXGlue SDK's sources (docs/ppc/core_instructions.pdf);
// - "ISA": Power ISA 2.06 Book I as docs/CPU.md quotes it; that document is not on this machine and was not read again.
#pragma once

#include <cstdint>

namespace any360::cpu::ref {

using u128 = unsigned __int128;

enum class Rounding { kNearest, kZero, kUp, kDown };  // FPSCR RN 0-3

// Why the console's result is not the one ReXGlue's statement gives (isa_differences.json names them).
enum Condition : uint32_t {
  kNanMade = 1,          // an invalid operation makes a NaN: sign 0
  kNanOperand = 2,       // a NaN operand: which one, its sign
  kRoundedOnce = 4,      // rounding to double first changes the single
  kRoundedThenNegated = 8,
  kNotASingle = 16,      // stfs of a double no single holds
  kShiftedOut = 32,      // sraw / srad by the width or more
  kSaturated = 64,       // fctid / fctidz of 2^63
  kNoReservation = 2048, // stwcx. / stdcx. without a reservation
  kVmxNan = 128,         // a vector element that is a NaN: which operand's, its sign, one made by the operation
  kVmxZeros = 256,       // vmaxfp / vminfp of two zeros
  kVmxBounds = 512,      // vcmpbfp of a NaN, and cr6's lt after vcmpbfp.
  kVmxRange = 1024,      // vexptefp of an infinity or far out of range, vlogefp of a negative denormal
};

struct Result {
  uint64_t bits = 0;
  bool settled = true;  // false: no document at hand settles the console's result
  uint32_t conditions = 0;
};

struct Exact {
  enum Kind { kZero, kFinite, kInfinite } kind = kZero;
  bool negative = false;
  u128 significand = 0;
  int exponent = 0;  // of the significand's bit 0
  bool sticky = false;
};

inline constexpr uint64_t kSign = 1ull << 63, kInfinity = 0x7FF0000000000000ull, kQuiet = 0x0008000000000000ull;
inline constexpr uint64_t kMadeNan = 0x7FF8000000000000ull;

inline bool IsNan(uint64_t x) { return (x & ~kSign) > kInfinity; }
inline bool IsInfinite(uint64_t x) { return (x & ~kSign) == kInfinity; }
inline bool IsZero(uint64_t x) { return (x & ~kSign) == 0; }

inline Exact Decode(uint64_t x) {
  Exact e;
  e.negative = (x & kSign) != 0;
  if (IsZero(x)) return e;
  if (IsInfinite(x)) {
    e.kind = Exact::kInfinite;
    return e;
  }
  e.kind = Exact::kFinite;
  const int field = int(x >> 52) & 0x7FF;
  e.significand = (x & 0xFFFFFFFFFFFFFull) | (field ? 1ull << 52 : 0);
  e.exponent = (field ? field : 1) - 1075;
  return e;
}

inline int Width(u128 x) {
  int n = 0;
  for (; x; x >>= 1) ++n;
  return n;
}

// The value rounded to a format of `precision` bits whose smallest normal is 2^lowest and largest exponent `highest`,
// as a double's bits.
inline uint64_t Round(const Exact& e, int precision, int lowest, int highest, Rounding rounding) {
  const uint64_t sign = e.negative ? kSign : 0;
  if (e.kind == Exact::kZero) return sign;
  if (e.kind == Exact::kInfinite) return sign | kInfinity;
  const int top = e.exponent + Width(e.significand) - 1;
  // The unit of the last place kept.
  int unit = (top < lowest ? lowest : top) - (precision - 1);
  const int drop = unit - e.exponent;
  u128 kept = 0;
  bool half = false, below = e.sticky;
  if (drop <= 0) {
    kept = e.significand << -drop;
  } else {
    kept = drop >= 128 ? 0 : e.significand >> drop;
    half = drop <= 128 && ((e.significand >> (drop - 1)) & 1) != 0;
    below |= drop > 128 ? e.significand != 0 : (e.significand & ((u128(1) << (drop - 1)) - 1)) != 0;
  }
  const bool inexact = half || below;
  const bool up = rounding == Rounding::kNearest ? half && (below || (kept & 1))
                  : rounding == Rounding::kUp    ? inexact && !e.negative
                  : rounding == Rounding::kDown  ? inexact && e.negative
                                                 : false;
  kept += up;
  if (!kept) return sign;
  int width = Width(kept);
  const int exponent = unit + width - 1;
  if (exponent > highest) {
    const bool to_infinity = rounding == Rounding::kNearest || (rounding == Rounding::kUp && !e.negative) ||
                             (rounding == Rounding::kDown && e.negative);
    if (to_infinity) return sign | kInfinity;
    return sign | uint64_t(highest + 1023) << 52 | (((1ull << (precision - 1)) - 1) << (53 - precision));
  }
  if (exponent < -1022) return sign | uint64_t(kept) << (unit + 1074);  // a double's denormal
  return sign | uint64_t(exponent + 1023) << 52 | (uint64_t(kept << (53 - width)) & 0xFFFFFFFFFFFFFull);
}
inline uint64_t ToDouble(const Exact& e, Rounding r) { return Round(e, 53, -1022, 1023, r); }
inline uint64_t ToSingle(const Exact& e, Rounding r) { return Round(e, 24, -126, 127, r); }

inline Exact Multiply(const Exact& a, const Exact& b) {
  Exact e;
  e.negative = a.negative != b.negative;
  if (a.kind == Exact::kInfinite || b.kind == Exact::kInfinite) {
    e.kind = Exact::kInfinite;
  } else if (a.kind == Exact::kFinite && b.kind == Exact::kFinite) {
    e.kind = Exact::kFinite;
    e.significand = a.significand * b.significand;
    e.exponent = a.exponent + b.exponent;
  }
  return e;
}

// a + b, both exact and of at most 106 significant bits: the larger one's bits kept above a gap of at least 2, the
// smaller one's bits below bit 0 gathered in the sticky bit (as a bit borrowed when it is subtracted).
inline Exact Add(Exact a, Exact b, Rounding rounding) {
  if (a.kind == Exact::kInfinite) return a;
  if (b.kind == Exact::kInfinite) return b;
  if (a.kind == Exact::kZero && b.kind == Exact::kZero) {
    a.negative = a.negative == b.negative ? a.negative : rounding == Rounding::kDown;
    return a;
  }
  if (a.kind == Exact::kZero) return b;
  if (b.kind == Exact::kZero) return a;
  if (a.exponent + Width(a.significand) < b.exponent + Width(b.significand)) {
    const Exact t = a;
    a = b, b = t;
  }
  const int raise = 126 - Width(a.significand);
  a.significand <<= raise, a.exponent -= raise;
  const int shift = a.exponent - b.exponent;
  bool lost = false;
  if (shift > 0) {
    lost = shift >= 128 || (b.significand & ((u128(1) << shift) - 1)) != 0;
    b.significand = shift >= 128 ? 0 : b.significand >> shift;
  } else {
    b.significand <<= -shift;
  }
  Exact e = a;
  e.sticky = lost;
  if (a.negative == b.negative) {
    e.significand = a.significand + b.significand;
  } else {
    const u128 taken = b.significand + (lost ? 1 : 0);
    if (a.significand >= taken) {
      e.significand = a.significand - taken;
    } else {
      e.significand = taken - a.significand;
      e.negative = b.negative;
    }
    if (!e.significand && !lost) {
      e.kind = Exact::kZero;
      e.negative = rounding == Rounding::kDown;
    }
  }
  return e;
}

inline Exact Divide(const Exact& a, const Exact& b) {
  Exact e;
  e.negative = a.negative != b.negative;
  if (a.kind == Exact::kInfinite || b.kind == Exact::kZero) {
    e.kind = Exact::kInfinite;
  } else if (a.kind == Exact::kFinite && b.kind == Exact::kFinite) {
    e.kind = Exact::kFinite;
    // Long division, one bit at a time, to 120 quotient bits below the operands' alignment.
    u128 remainder = a.significand, quotient = 0;
    int raise = 53 - Width(b.significand) + 1;
    const u128 divisor = b.significand << raise;
    remainder <<= 1;
    int exponent = a.exponent - b.exponent + raise - 1;
    for (int i = 0; i < 120; ++i) {
      quotient <<= 1;
      if (remainder >= divisor) remainder -= divisor, quotient |= 1;
      remainder <<= 1;
    }
    e.significand = quotient;
    e.exponent = exponent - 119;
    e.sticky = remainder != 0;
    if (!quotient) e.significand = 1, e.exponent -= 1;
  }
  return e;
}

inline Exact SquareRoot(const Exact& a) {
  if (a.kind != Exact::kFinite) return a;
  Exact e;
  e.kind = Exact::kFinite;
  u128 x = a.significand;
  int exponent = a.exponent;
  const int raise = 124 - Width(x);
  x <<= raise, exponent -= raise;
  if (exponent & 1) x <<= 1, --exponent;
  u128 root = 0;
  for (int bit = 63; bit >= 0; --bit) {
    const u128 next = root | u128(1) << bit;
    if (next * next <= x) root = next;
  }
  e.significand = root;
  e.exponent = exponent / 2;
  e.sticky = root * root != x;
  return e;
}

// Whether a single holds the value exactly (infinities and zeros do; of a NaN, one whose low 29 bits are 0).
inline bool IsSingle(uint64_t x) {
  if (IsNan(x)) return (x & 0x1FFFFFFFull) == 0;
  const Exact e = Decode(x);
  return e.kind != Exact::kFinite || ToSingle(e, Rounding::kZero) == x;
}

// The NaN of an operation: the first operand that is one, in the order frA, frB, frC, made quiet, sign and payload
// kept (ISA; the sign: PEM fnmadd, fnmsub), a single's payload cut to its 23 bits; false when none is a NaN.
inline bool NanOperand(const uint64_t* operands, int count, bool single, Result& out) {
  for (int i = 0; i < count; ++i) {
    if (!IsNan(operands[i])) continue;
    out.bits = operands[i] | kQuiet;
    if (single) out.bits &= ~0x1FFFFFFFull;
    out.conditions |= kNanOperand;
    return true;
  }
  return false;
}
inline Result Made() { return {kMadeNan, true, kNanMade}; }

// The architecture gives the single-precision operations operands that a single holds; no document at hand says what
// the console does with another (its result is then not settled, the rule's own value given for information).
inline void NeedsSingles(const uint64_t* operands, int count, Result& r) {
  for (int i = 0; i < count; ++i) r.settled &= IsSingle(operands[i]);
}

inline uint64_t RoundTo(const Exact& e, bool single, Rounding rounding, uint32_t& conditions) {
  if (!single) return ToDouble(e, rounding);
  const uint64_t once = ToSingle(e, rounding);
  if (ToSingle(Decode(ToDouble(e, rounding)), rounding) != once) conditions |= kRoundedOnce;
  return once;
}

enum class Op { kAdd, kSubtract, kMultiply, kDivide, kRoot, kMultiplyAdd, kMultiplySubtract };

// frD of an operation on frA, frB, frC (`negated`: the fnm forms).
inline Result Scalar(Op op, bool single, bool negated, uint64_t a, uint64_t b, uint64_t c, Rounding rounding) {
  Result r;
  const uint64_t abc[3] = {a, b, c}, ac[2] = {a, c}, only_b[1] = {b};
  const uint64_t* operands = op == Op::kMultiply ? ac : op == Op::kRoot ? only_b : abc;
  const int count = op == Op::kRoot ? 1 : op >= Op::kMultiplyAdd ? 3 : 2;
  const auto finish = [&](Result x) {
    if (single) NeedsSingles(operands, count, x);
    return x;
  };
  if (NanOperand(operands, count, single, r)) return finish(r);
  const Exact x = Decode(a), z = Decode(c);
  Exact y = Decode(b), exact;
  const auto infinite = [](const Exact& e) { return e.kind == Exact::kInfinite; };
  const auto zero = [](const Exact& e) { return e.kind == Exact::kZero; };
  if (op == Op::kSubtract || op == Op::kMultiplySubtract) y.negative = !y.negative;
  switch (op) {
    case Op::kAdd:
    case Op::kSubtract:
      if (infinite(x) && infinite(y) && x.negative != y.negative) return finish(Made());
      exact = Add(x, y, rounding);
      break;
    case Op::kMultiply:
      if ((infinite(x) && zero(z)) || (zero(x) && infinite(z))) return finish(Made());
      exact = Multiply(x, z);
      break;
    case Op::kDivide:
      if ((infinite(x) && infinite(y)) || (zero(x) && zero(y))) return finish(Made());
      exact = Divide(x, y);
      break;
    case Op::kRoot:
      if (y.negative && !zero(y)) return finish(Made());
      exact = SquareRoot(y);
      break;
    case Op::kMultiplyAdd:
    case Op::kMultiplySubtract: {
      if ((infinite(x) && zero(z)) || (zero(x) && infinite(z))) return finish(Made());
      const Exact product = Multiply(x, z);
      if (infinite(product) && infinite(y) && product.negative != y.negative) return finish(Made());
      exact = Add(product, y, rounding);
      break;
    }
  }
  r.bits = RoundTo(exact, single, rounding, r.conditions);
  if (negated) {
    r.bits ^= kSign;
    Exact opposite = exact;
    opposite.negative = !opposite.negative;
    uint32_t none = 0;
    if (single && RoundTo(opposite, true, rounding, none) != r.bits) r.conditions |= kRoundedThenNegated;
  }
  return finish(r);
}

// The word stfs stores (ISA, Store Floating-Point Single): from 2^-126 up, infinities and NaNs included, the double's
// sign, exponent and high fraction bits; below, down to 2^-149, the significand shifted into a denormal, cut; below
// that the architecture leaves it undefined, but for zero.
inline Result StoreSingle(uint64_t x) {
  Result r;
  if (!IsSingle(x) || IsNan(x)) r.conditions |= kNotASingle;
  const uint32_t sign = uint32_t(x >> 63) << 31;
  const int field = int(x >> 52) & 0x7FF;
  if (IsZero(x)) {
    r.bits = sign;
  } else if (field >= 897) {
    r.bits = uint32_t(x >> 62) << 30 | (uint32_t(x >> 29) & 0x3FFFFFFFu);
  } else if (field >= 874) {
    r.bits = sign | uint32_t(((x & 0xFFFFFFFFFFFFFull) | 1ull << 52) >> (926 - field));
  } else {
    r.settled = false;
  }
  return r;
}

// fctid, fctidz, fctiw, fctiwz (PEM): frB rounded to an integer (`truncate`: toward zero), out of range or infinite the
// nearest end of the range, a NaN the most negative integer. Of a word's result the high half is undefined: `bits`
// has the low one.
inline Result ConvertToInteger(uint64_t x, bool word, bool truncate, Rounding rounding) {
  Result r;
  const int width = word ? 32 : 64;
  const uint64_t least = 1ull << (width - 1), mask = word ? 0xFFFFFFFFull : ~0ull;
  if (IsNan(x)) {
    r.bits = least;
    return r;
  }
  const Exact e = Decode(x);
  if (e.kind == Exact::kZero) return r;
  if (truncate) rounding = Rounding::kZero;
  u128 magnitude = 0;
  bool large = e.kind == Exact::kInfinite || e.exponent > 64;
  if (!large && e.exponent >= 0) {
    magnitude = e.significand << e.exponent;
  } else if (!large) {
    const int drop = -e.exponent;
    const u128 lost = drop >= 127 ? e.significand : e.significand & ((u128(1) << drop) - 1);
    magnitude = drop >= 127 ? 0 : e.significand >> drop;
    const u128 half = drop >= 127 ? ~u128(0) : u128(1) << (drop - 1);
    const bool up = rounding == Rounding::kNearest ? lost > half || (lost == half && (magnitude & 1))
                    : rounding == Rounding::kUp    ? lost && !e.negative
                    : rounding == Rounding::kDown  ? lost && e.negative
                                                   : false;
    magnitude += up;
  }
  if (e.negative) {
    r.bits = large || magnitude >= least ? least : (0 - uint64_t(magnitude)) & mask;
  } else {
    if (large || magnitude >= least) r.conditions |= kSaturated;
    r.bits = large || magnitude >= least ? least - 1 : uint64_t(magnitude);
  }
  return r;
}

// sraw / srad (PEM): rA; CA in `carry`.
inline Result ShiftRightAlgebraic(bool doubleword, uint64_t s, uint64_t amount, bool& carry) {
  Result r;
  const int width = doubleword ? 64 : 32, n = int(amount & (doubleword ? 0x7F : 0x3F));
  const bool negative = (s >> (width - 1)) & 1;
  bool lost = false;
  for (int bit = 0; bit < 64; ++bit) {
    const int from = bit + n;
    const bool set = from < width ? (s >> from) & 1 : negative;
    r.bits |= uint64_t(set) << bit;
  }
  for (int bit = 0; bit < n && bit < width; ++bit) lost |= (s >> bit) & 1;
  carry = negative && lost;
  if (n >= width) r.conditions |= kShiftedOut;
  return r;
}

}  // namespace any360::cpu::ref
