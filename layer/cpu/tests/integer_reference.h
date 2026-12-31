// The Xenon's integer, compare and condition register instructions, written from the rules of IBM's Programming
// Environments Manual (pem8, 10 June 2003, chapter 8: each instruction's own page), not from any translation: sums and
// products exact in 128 bits, masks and rotations bit by bit, carries and overflows from the exact result. The titles run
// in 32-bit mode (MSR[SF] = 0): CA, OV of the sums and CR0 come from the low word (PEM, "Computation Modes" as each page
// quotes it), the 64-bit result is whole.
//
// What a page leaves undefined is taken from `ours` and the result marked not settled: the high word of divw, divwu,
// mulhw and mulhwu, and the quotient (and CR0's lt, gt, eq) of a division by zero or of the most negative value by -1.
#pragma once

#include <cstdint>

namespace integer_reference {

using Wide = __int128;

struct Result {
  bool found = false, settled = true;
};

inline uint64_t Mask(unsigned mb, unsigned me) {  // bits mb to me, numbered from the most significant, wrapping
  uint64_t m = 0;
  for (unsigned i = mb & 63;; i = (i + 1) & 63) {
    m |= 1ull << (63 - i);
    if (i == (me & 63)) return m;
  }
}
inline uint64_t Rotate(uint64_t x, unsigned n) {
  for (; n; --n) x = x << 1 | x >> 63;
  return x;
}
inline uint64_t Twice(uint64_t x) { return (x & 0xFFFFFFFFu) | x << 32; }
inline int64_t Low(uint64_t x) { return int64_t(int32_t(uint32_t(x))); }

template <typename Cr>
bool Bit(const Cr& f, unsigned i) { return i == 0 ? f.lt : i == 1 ? f.gt : i == 2 ? f.eq : f.so; }
template <typename Cr>
void SetBit(Cr& f, unsigned i, bool v) { (i == 0 ? f.lt : i == 1 ? f.gt : i == 2 ? f.eq : f.so) = v; }

template <typename Context>
struct Machine {
  Context& c;
  const Context& ours;
  uint64_t& (*gpr)(Context&, int);
  uint64_t (*theirs)(const Context&, int);

  auto& Cr(unsigned n) { return (&c.cr0)[n]; }
  void Record(uint64_t value) {
    const int64_t low = Low(value);
    c.cr0.lt = low < 0, c.cr0.gt = low > 0, c.cr0.eq = low == 0, c.cr0.so = c.xer.so;
  }
  template <typename T>
  void Compare(unsigned field, T a, T b) {
    auto& f = Cr(field);
    f.lt = a < b, f.gt = a > b, f.eq = a == b, f.so = c.xer.so;
  }

  Result Run(uint32_t w) {
    Result r{true, true};
    const unsigned op = w >> 26, d = w >> 21 & 31, a = w >> 16 & 31, b = w >> 11 & 31, field = d >> 2;
    const uint64_t rs = gpr(c, d), ra = gpr(c, a), rb = gpr(c, b), base = a ? ra : 0;
    const int64_t simm = int16_t(w);
    const uint64_t uimm = w & 0xFFFF;
    const auto low_carry = [](uint64_t x, uint64_t y, unsigned in) {
      return ((x & 0xFFFFFFFFu) + (y & 0xFFFFFFFFu) + in) >> 32 != 0;
    };
    switch (op) {
      case 7: gpr(c, d) = uint64_t(Wide(int64_t(ra)) * simm); return r;
      case 8: c.xer.ca = low_carry(~ra, uint64_t(simm), 1), gpr(c, d) = ~ra + uint64_t(simm) + 1; return r;
      case 10: (w >> 21 & 1) ? Compare<uint64_t>(field, ra, uimm) : Compare<uint64_t>(field, uint32_t(ra), uimm); return r;
      case 11: (w >> 21 & 1) ? Compare<int64_t>(field, int64_t(ra), simm) : Compare<int64_t>(field, Low(ra), simm); return r;
      case 12:
      case 13:
        c.xer.ca = low_carry(ra, uint64_t(simm), 0), gpr(c, d) = ra + uint64_t(simm);
        if (op == 13) Record(gpr(c, d));
        return r;
      case 14: gpr(c, d) = base + uint64_t(simm); return r;
      case 15: gpr(c, d) = base + uint64_t(simm) * 65536; return r;
      case 20:
      case 21:
      case 23: {
        const unsigned n = op == 23 ? rb & 31 : b, mb = w >> 6 & 31, me = w >> 1 & 31;
        const uint64_t m = Mask(mb + 32, me + 32), x = Rotate(Twice(rs), n);
        gpr(c, a) = op == 20 ? (x & m) | (ra & ~m) : x & m;
        if (w & 1) Record(gpr(c, a));
        return r;
      }
      case 24: gpr(c, a) = rs | uimm; return r;
      case 25: gpr(c, a) = rs | uimm << 16; return r;
      case 26: gpr(c, a) = rs ^ uimm; return r;
      case 27: gpr(c, a) = rs ^ uimm << 16; return r;
      case 28: gpr(c, a) = rs & uimm, Record(gpr(c, a)); return r;
      case 29: gpr(c, a) = rs & uimm << 16, Record(gpr(c, a)); return r;
      case 30: {
        const unsigned kind = w >> 2 & 7, m6 = (w >> 6 & 31) | (w & 0x20), sh = b | (w << 4 & 32);
        const unsigned n = kind == 4 ? rb & 63 : sh;
        const uint64_t m = kind == 0 ? Mask(m6, 63) : kind == 1 ? Mask(0, m6)
                           : kind == 4 ? ((w >> 1 & 1) ? Mask(0, m6) : Mask(m6, 63)) : Mask(m6, 63 - sh);
        if (kind > 4) return {};
        const uint64_t x = Rotate(rs, n);
        gpr(c, a) = kind == 3 ? (x & m) | (ra & ~m) : x & m;
        if (w & 1) Record(gpr(c, a));
        return r;
      }
      case 19: return Condition(w);
      case 31: return Extended(w);
      default: return {};
    }
  }

  Result Condition(uint32_t w) {
    const unsigned xo = w >> 1 & 0x3FF, d = w >> 21 & 31, a = w >> 16 & 31, b = w >> 11 & 31;
    if (xo == 0) {
      const auto from = Cr(a >> 2);
      Cr(d >> 2) = from;
      return {true, true};
    }
    const bool x = Bit(Cr(a >> 2), a & 3), y = Bit(Cr(b >> 2), b & 3);
    bool v;
    switch (xo) {
      case 257: v = x && y; break;
      case 129: v = x && !y; break;
      case 289: v = x == y; break;
      case 225: v = !(x && y); break;
      case 33: v = !(x || y); break;
      case 449: v = x || y; break;
      case 417: v = x || !y; break;
      case 193: v = x != y; break;
      default: return {};
    }
    SetBit(Cr(d >> 2), d & 3, v);
    return {true, true};
  }

  Result Extended(uint32_t w) {
    Result r{true, true};
    const unsigned xo = w >> 1 & 0x3FF, d = w >> 21 & 31, a = w >> 16 & 31, b = w >> 11 & 31;
    const bool rc = w & 1;
    const uint64_t rs = gpr(c, d), ra = gpr(c, a), rb = gpr(c, b);
    const auto logical = [&](uint64_t v) {
      gpr(c, a) = v;
      if (rc) Record(v);
      return r;
    };
    switch (xo) {
      case 0: (w >> 21 & 1) ? Compare<int64_t>(d >> 2, int64_t(ra), int64_t(rb)) : Compare<int64_t>(d >> 2, Low(ra), Low(rb)); return r;
      case 32: (w >> 21 & 1) ? Compare<uint64_t>(d >> 2, ra, rb) : Compare<uint64_t>(d >> 2, uint32_t(ra), uint32_t(rb)); return r;
      case 28: return logical(rs & rb);
      case 60: return logical(rs & ~rb);
      case 124: return logical(~(rs | rb));
      case 284: return logical(~(rs ^ rb));
      case 316: return logical(rs ^ rb);
      case 412: return logical(rs | ~rb);
      case 444: return logical(rs | rb);
      case 476: return logical(~(rs & rb));
      case 922: return logical(uint64_t(int64_t(int16_t(rs))));
      case 954: return logical(uint64_t(int64_t(int8_t(rs))));
      case 986: return logical(uint64_t(Low(rs)));
      case 26:
      case 58: {
        unsigned n = 0;
        const unsigned width = xo == 26 ? 32 : 64;
        while (n < width && !(rs >> (width - 1 - n) & 1)) ++n;
        return logical(n);
      }
      // A shift by the width or more, counted in the amount's low six (seven) bits, leaves nothing.
      case 24: return logical((rb & 63) > 31 ? 0 : uint64_t(uint32_t(uint32_t(rs) << (rb & 31))));
      case 536: return logical((rb & 63) > 31 ? 0 : uint64_t(uint32_t(rs) >> (rb & 31)));
      case 27: return logical((rb & 127) > 63 ? 0 : rs << (rb & 63));
      case 539: return logical((rb & 127) > 63 ? 0 : rs >> (rb & 63));
      case 792:
      case 824:
      case 794:
      case 826:
      case 827: {
        const bool wide = xo != 792 && xo != 824;
        const unsigned amount = xo == 792 ? rb & 63 : xo == 794 ? rb & 127 : xo == 824 ? b : b | (xo & 1) << 5;
        const Wide s = wide ? Wide(int64_t(rs)) : Wide(Low(rs));
        const Wide q = s >> (amount > 100 ? 100 : amount);  // the sign bits shifted in: towards minus infinity
        const bool inexact = q * (Wide(1) << (amount > 100 ? 100 : amount)) != s;
        c.xer.ca = s < 0 && inexact;
        return logical(uint64_t(q));
      }
      case 19:
        if (w >> 20 & 1) {  // mfocrf: no document at hand has it
          r.settled = false;
          gpr(c, d) = theirs(ours, d);
          return r;
        } else {
          uint64_t v = 0;
          for (unsigned i = 0; i < 32; ++i) v = v << 1 | Bit(Cr(i / 4), i % 4);
          gpr(c, d) = v;
          return r;
        }
      case 144:
        if (w >> 20 & 1) return {};
        for (unsigned i = 0; i < 32; ++i)
          if (w >> (19 - i / 4) & 1) SetBit(Cr(i / 4), i % 4, rs >> (31 - i) & 1);
        return r;
      case 512: {
        auto& f = Cr(d >> 2);
        f.lt = c.xer.so, f.gt = c.xer.ov, f.eq = c.xer.ca, f.so = 0;
        c.xer.so = c.xer.ov = c.xer.ca = 0;
        return r;
      }
      case 339:
      case 467: {
        const unsigned spr = a | b << 5;
        if (spr == 1 && xo == 339) gpr(c, d) = uint64_t(c.xer.so) << 31 | uint64_t(c.xer.ov) << 30 | uint64_t(c.xer.ca) << 29;
        else if (spr == 1) c.xer.so = rs >> 31 & 1, c.xer.ov = rs >> 30 & 1, c.xer.ca = rs >> 29 & 1;
        else if (spr == 8) xo == 339 ? void(gpr(c, d) = c.lr) : void(c.lr = rs);
        else if (spr == 9) xo == 339 ? void(gpr(c, d) = c.ctr.u64) : void(c.ctr.u64 = rs);
        else return {};
        return r;
      }
      default: break;
    }
    // The arithmetic forms: OE is bit 21.
    const bool oe = w >> 10 & 1;
    uint64_t v = 0;
    bool overflow = false, undefined = false, high = false;
    const auto sum = [&](uint64_t x, uint64_t y, unsigned in, bool carrying) {
      v = x + y + in;
      const Wide exact = Wide(Low(x)) + Low(y) + in;
      overflow = exact != Low(uint64_t(exact));
      if (carrying) c.xer.ca = (Wide(uint32_t(x)) + uint32_t(y) + in) >> 32 != 0;
    };
    const uint64_t minus = ~0ull;
    const unsigned ca = c.xer.ca;
    switch (xo & 0x1FF) {
      case 266: sum(ra, rb, 0, false); break;
      case 10: sum(ra, rb, 0, true); break;
      case 138: sum(ra, rb, ca, true); break;
      case 234: sum(ra, minus, ca, true); break;
      case 202: sum(ra, 0, ca, true); break;
      case 40: sum(~ra, rb, 1, false); break;
      case 8: sum(~ra, rb, 1, true); break;
      case 136: sum(~ra, rb, ca, true); break;
      case 232: sum(~ra, minus, ca, true); break;
      case 200: sum(~ra, 0, ca, true); break;
      case 104: sum(~ra, 0, 1, false); break;
      case 235: {
        const Wide p = Wide(Low(ra)) * Low(rb);
        v = uint64_t(p), overflow = p != Low(uint64_t(p));
        break;
      }
      case 233: {
        const Wide p = Wide(int64_t(ra)) * int64_t(rb);
        v = uint64_t(p), overflow = p != int64_t(p);
        break;
      }
      case 75: v = uint32_t(uint64_t(Wide(Low(ra)) * Low(rb) >> 32)), high = true; break;
      case 11: v = uint32_t(uint64_t(Wide(uint32_t(ra)) * uint32_t(rb) >> 32)), high = true; break;
      case 73: v = uint64_t(Wide(int64_t(ra)) * int64_t(rb) >> 64); break;
      case 9: v = uint64_t(static_cast<unsigned __int128>(ra) * rb >> 64); break;
      case 491:
      case 459:
      case 489:
      case 457: {
        const unsigned k = xo & 0x1FF;
        const bool narrow = k == 491 || k == 459;
        const Wide x = k == 491 ? Wide(Low(ra)) : k == 459 ? Wide(uint32_t(ra)) : k == 489 ? Wide(int64_t(ra)) : Wide(ra);
        const Wide y = k == 491 ? Wide(Low(rb)) : k == 459 ? Wide(uint32_t(rb)) : k == 489 ? Wide(int64_t(rb)) : Wide(rb);
        high = narrow;
        overflow = undefined = y == 0 || (y == -1 && ((k == 491 && x == -(Wide(1) << 31)) || (k == 489 && x == -(Wide(1) << 63))));
        // Every operand but divdu's fits a signed 64-bit integer.
        if (!undefined) v = k == 457 ? uint64_t(x) / uint64_t(y) : uint64_t(int64_t(x) / int64_t(y));
        if (narrow) v = uint32_t(v);
        break;
      }
      default: return {};
    }
    // mulhw, mulhd and their unsigned forms have no OE: the bit is reserved.
    if (oe && ((xo & 0x1FF) == 75 || (xo & 0x1FF) == 11 || (xo & 0x1FF) == 73 || (xo & 0x1FF) == 9)) return {};
    const uint64_t given = theirs(ours, d);
    if (undefined) v = given;
    else if (high) v = (given & ~0xFFFFFFFFull) | v;
    r.settled = !undefined && !high;
    gpr(c, d) = v;
    if (oe) c.xer.ov = overflow, c.xer.so = c.xer.so || overflow;
    if (rc) Record(v);
    return r;
  }
};

}  // namespace integer_reference
