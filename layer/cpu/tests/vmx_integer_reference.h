// The vector unit's integer instructions as the manual writes them (Motorola, AltiVec Technology Programming
// Environments Manual, chapter 6, the copy in the ReXGlue SDK's sources: docs/ppc/altivec_instructions.pdf): one
// element after the other on the guest's bytes in the guest's order, in 64-bit integers, no vector operation of the
// host. For Any360's tests only. The VMX128 forms are taken as the instruction of the same name.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace any360::cpu::vmx_integer {

// A register: byte 0 is the guest's first (most significant) byte. Elements by width in bits.
struct Vector {
  std::array<uint8_t, 16> byte{};
  uint64_t Unsigned(int bits, int i) const {
    uint64_t v = 0;
    for (int k = 0; k < bits / 8; ++k) v = v << 8 | byte[size_t(i * bits / 8 + k)];
    return v;
  }
  int64_t Signed(int bits, int i) const { return int64_t(Unsigned(bits, i) << (64 - bits)) >> (64 - bits); }
  void Set(int bits, int i, uint64_t v) {
    for (int k = bits / 8 - 1; k >= 0; --k, v >>= 8) byte[size_t(i * bits / 8 + k)] = uint8_t(v);
  }
  bool operator==(const Vector&) const = default;
};

struct Result {
  Vector d;
  bool settled = true;    // false: the manual calls the result undefined for these operands
  bool compare = false;   // an instruction with a record form
};

using Function = std::function<Result(const Vector& a, const Vector& b, const Vector& c)>;

inline uint64_t Clamp(int64_t v, int64_t low, int64_t high) { return uint64_t(v < low ? low : v > high ? high : v); }
inline uint64_t ToSigned(int64_t v, int bits) { return Clamp(v, -(1ll << (bits - 1)), (1ll << (bits - 1)) - 1); }
inline uint64_t ToUnsigned(int64_t v, int bits) { return Clamp(v, 0, (1ll << bits) - 1); }

template <typename F>
Function Each(int bits, F f) {  // f(a, b) of the elements, unsigned values
  return [=](const Vector& a, const Vector& b, const Vector&) {
    Result r;
    for (int i = 0; i < 128 / bits; ++i) r.d.Set(bits, i, uint64_t(f(int64_t(a.Unsigned(bits, i)), int64_t(b.Unsigned(bits, i)))));
    return r;
  };
}
template <typename F>
Function EachSigned(int bits, F f) {
  return [=](const Vector& a, const Vector& b, const Vector&) {
    Result r;
    for (int i = 0; i < 128 / bits; ++i) r.d.Set(bits, i, uint64_t(f(a.Signed(bits, i), b.Signed(bits, i))));
    return r;
  };
}
template <typename F>
Function Compare(int bits, bool is_signed, F f) {
  return [=](const Vector& a, const Vector& b, const Vector&) {
    Result r;
    r.compare = true;
    for (int i = 0; i < 128 / bits; ++i)
      r.d.Set(bits, i, (is_signed ? f(a.Signed(bits, i), b.Signed(bits, i))
                                  : f(int64_t(a.Unsigned(bits, i)), int64_t(b.Unsigned(bits, i)))) ? ~0ull : 0);
    return r;
  };
}
// The elements of vA then vB, `bits` wide, each made half as wide by f.
template <typename F>
Function Pack(int bits, F f) {
  return [=](const Vector& a, const Vector& b, const Vector&) {
    Result r;
    const int n = 128 / bits;
    for (int i = 0; i < 2 * n; ++i) r.d.Set(bits / 2, i, uint64_t(f(i < n ? a : b, i % n)));
    return r;
  };
}
// Products of the elements 2i + odd.
inline Function Product(int bits, bool is_signed, int odd) {
  return [=](const Vector& a, const Vector& b, const Vector&) {
    Result r;
    for (int i = 0; i < 64 / bits; ++i) {
      const int e = 2 * i + odd;
      r.d.Set(2 * bits, i, is_signed ? uint64_t(a.Signed(bits, e) * b.Signed(bits, e)) : a.Unsigned(bits, e) * b.Unsigned(bits, e));
    }
    return r;
  };
}
template <typename F>
Function EachHalfOfThree(F f) {
  return [=](const Vector& a, const Vector& b, const Vector& c) {
    Result r;
    for (int i = 0; i < 8; ++i) r.d.Set(16, i, uint64_t(f(a.Signed(16, i), b.Signed(16, i), c.Signed(16, i))));
    return r;
  };
}
// The products of each word's elements of vA and vB, summed with vC's word and ended by `last`.
template <typename Last>
Function ProductSum(int bits, bool a_signed, bool b_signed, Last last) {
  return [=](const Vector& a, const Vector& b, const Vector& c) {
    Result r;
    const int n = 32 / bits;
    for (int i = 0; i < 4; ++i) {
      int64_t sum = a_signed ? c.Signed(32, i) : int64_t(c.Unsigned(32, i));
      for (int j = n * i; j < n * i + n; ++j)
        sum += (a_signed ? a.Signed(bits, j) : int64_t(a.Unsigned(bits, j))) *
               (b_signed ? b.Signed(bits, j) : int64_t(b.Unsigned(bits, j)));
      r.d.Set(32, i, uint64_t(last(sum)));
    }
    return r;
  };
}
// vsum*: the elements of vA in each group of `words` words, summed with the group's last word of vB; the result in that
// word, the group's other words 0.
inline Function Sum(int bits, bool is_signed, int words) {
  return [=](const Vector& a, const Vector& b, const Vector&) {
    Result r;
    const int n = words * 32 / bits;
    for (int g = 0; g < 4 / words; ++g) {
      const int last = g * words + words - 1;
      int64_t sum = is_signed ? b.Signed(32, last) : int64_t(b.Unsigned(32, last));
      for (int j = g * n; j < g * n + n; ++j) sum += is_signed ? a.Signed(bits, j) : int64_t(a.Unsigned(bits, j));
      r.d.Set(32, last, is_signed ? ToSigned(sum, 32) : ToUnsigned(sum, 32));
    }
    return r;
  };
}
inline Function UnpackPixels(int from) {
  return [=](const Vector&, const Vector& b, const Vector&) {
    Result r;
    for (int i = 0; i < 4; ++i) {
      const uint64_t h = b.Unsigned(16, from + i);
      r.d.byte[size_t(4 * i)] = h >> 15 ? 0xFF : 0;
      r.d.byte[size_t(4 * i + 1)] = uint8_t((h >> 10) & 31);
      r.d.byte[size_t(4 * i + 2)] = uint8_t((h >> 5) & 31);
      r.d.byte[size_t(4 * i + 3)] = uint8_t(h & 31);
    }
    return r;
  };
}
// The register shifted by whole bytes (positive: left).
inline Vector Octets(const Vector& a, int left) {
  Vector d;
  for (int i = 0; i < 16; ++i)
    if (i + left >= 0 && i + left < 16) d.byte[size_t(i)] = a.byte[size_t(i + left)];
  return d;
}
inline Result ShiftBits(const Vector& a, const Vector& b, bool left) {
  Result r;
  const int n = b.byte[15] & 7;
  for (uint8_t x : b.byte) r.settled &= (x & 7) == n;
  for (int i = 0; i < 128; ++i) {
    const int from = left ? i + n : i - n;
    if (from >= 0 && from < 128 && (a.byte[size_t(from / 8)] >> (7 - from % 8) & 1)) r.d.byte[size_t(i / 8)] |= uint8_t(0x80 >> i % 8);
  }
  return r;
}

// By mnemonic without its record dot and its "128".
inline const std::map<std::string, Function>& Functions() {
  using I = int64_t;
  static const auto rotate = [](int bits) {
    return Each(bits, [bits](I a, I b) {
      const int n = int(b & (bits - 1));
      return n ? uint64_t(a) << n | uint64_t(a) >> (bits - n) : uint64_t(a);
    });
  };
  static const std::map<std::string, Function> functions = {
      {"vaddubm", Each(8, [](I a, I b) { return a + b; })},
      {"vadduhm", Each(16, [](I a, I b) { return a + b; })},
      {"vadduwm", Each(32, [](I a, I b) { return a + b; })},
      {"vsububm", Each(8, [](I a, I b) { return a - b; })},
      {"vsubuhm", Each(16, [](I a, I b) { return a - b; })},
      {"vsubuwm", Each(32, [](I a, I b) { return a - b; })},
      {"vaddubs", Each(8, [](I a, I b) { return ToUnsigned(a + b, 8); })},
      {"vadduhs", Each(16, [](I a, I b) { return ToUnsigned(a + b, 16); })},
      {"vadduws", Each(32, [](I a, I b) { return ToUnsigned(a + b, 32); })},
      {"vsububs", Each(8, [](I a, I b) { return ToUnsigned(a - b, 8); })},
      {"vsubuhs", Each(16, [](I a, I b) { return ToUnsigned(a - b, 16); })},
      {"vsubuws", Each(32, [](I a, I b) { return ToUnsigned(a - b, 32); })},
      {"vaddsbs", EachSigned(8, [](I a, I b) { return ToSigned(a + b, 8); })},
      {"vaddshs", EachSigned(16, [](I a, I b) { return ToSigned(a + b, 16); })},
      {"vaddsws", EachSigned(32, [](I a, I b) { return ToSigned(a + b, 32); })},
      {"vsubsbs", EachSigned(8, [](I a, I b) { return ToSigned(a - b, 8); })},
      {"vsubshs", EachSigned(16, [](I a, I b) { return ToSigned(a - b, 16); })},
      {"vsubsws", EachSigned(32, [](I a, I b) { return ToSigned(a - b, 32); })},
      {"vaddcuw", Each(32, [](I a, I b) { return (a + b) >> 32; })},
      {"vsubcuw", Each(32, [](I a, I b) { return a >= b ? 1 : 0; })},
      {"vavgub", Each(8, [](I a, I b) { return (a + b + 1) >> 1; })},
      {"vavguh", Each(16, [](I a, I b) { return (a + b + 1) >> 1; })},
      {"vavguw", Each(32, [](I a, I b) { return (a + b + 1) >> 1; })},
      {"vavgsb", EachSigned(8, [](I a, I b) { return (a + b + 1) >> 1; })},
      {"vavgsh", EachSigned(16, [](I a, I b) { return (a + b + 1) >> 1; })},
      {"vavgsw", EachSigned(32, [](I a, I b) { return (a + b + 1) >> 1; })},
      {"vmaxub", Each(8, [](I a, I b) { return a > b ? a : b; })},
      {"vmaxuh", Each(16, [](I a, I b) { return a > b ? a : b; })},
      {"vmaxuw", Each(32, [](I a, I b) { return a > b ? a : b; })},
      {"vmaxsb", EachSigned(8, [](I a, I b) { return a > b ? a : b; })},
      {"vmaxsh", EachSigned(16, [](I a, I b) { return a > b ? a : b; })},
      {"vmaxsw", EachSigned(32, [](I a, I b) { return a > b ? a : b; })},
      {"vminub", Each(8, [](I a, I b) { return a < b ? a : b; })},
      {"vminuh", Each(16, [](I a, I b) { return a < b ? a : b; })},
      {"vminuw", Each(32, [](I a, I b) { return a < b ? a : b; })},
      {"vminsb", EachSigned(8, [](I a, I b) { return a < b ? a : b; })},
      {"vminsh", EachSigned(16, [](I a, I b) { return a < b ? a : b; })},
      {"vminsw", EachSigned(32, [](I a, I b) { return a < b ? a : b; })},
      {"vcmpequb", Compare(8, false, [](I a, I b) { return a == b; })},
      {"vcmpequh", Compare(16, false, [](I a, I b) { return a == b; })},
      {"vcmpequw", Compare(32, false, [](I a, I b) { return a == b; })},
      {"vcmpgtub", Compare(8, false, [](I a, I b) { return a > b; })},
      {"vcmpgtuh", Compare(16, false, [](I a, I b) { return a > b; })},
      {"vcmpgtuw", Compare(32, false, [](I a, I b) { return a > b; })},
      {"vcmpgtsb", Compare(8, true, [](I a, I b) { return a > b; })},
      {"vcmpgtsh", Compare(16, true, [](I a, I b) { return a > b; })},
      {"vcmpgtsw", Compare(32, true, [](I a, I b) { return a > b; })},
      {"vand", Each(32, [](I a, I b) { return a & b; })},
      {"vandc", Each(32, [](I a, I b) { return a & ~b; })},
      {"vor", Each(32, [](I a, I b) { return a | b; })},
      {"vxor", Each(32, [](I a, I b) { return a ^ b; })},
      {"vnor", Each(32, [](I a, I b) { return ~(a | b); })},
      {"vrlb", rotate(8)},
      {"vrlh", rotate(16)},
      {"vrlw", rotate(32)},
      {"vslb", Each(8, [](I a, I b) { return a << (b & 7); })},
      {"vslh", Each(16, [](I a, I b) { return a << (b & 15); })},
      {"vslw", Each(32, [](I a, I b) { return a << (b & 31); })},
      {"vsrb", Each(8, [](I a, I b) { return a >> (b & 7); })},
      {"vsrh", Each(16, [](I a, I b) { return a >> (b & 15); })},
      {"vsrw", Each(32, [](I a, I b) { return a >> (b & 31); })},
      {"vsrab", EachSigned(8, [](I a, I b) { return a >> (b & 7); })},
      {"vsrah", EachSigned(16, [](I a, I b) { return a >> (b & 15); })},
      {"vsraw", EachSigned(32, [](I a, I b) { return a >> (b & 31); })},
      {"vsl", [](const Vector& a, const Vector& b, const Vector&) { return ShiftBits(a, b, true); }},
      {"vsr", [](const Vector& a, const Vector& b, const Vector&) { return ShiftBits(a, b, false); }},
      {"vslo", [](const Vector& a, const Vector& b, const Vector&) { return Result{Octets(a, b.byte[15] >> 3 & 15)}; }},
      {"vsro", [](const Vector& a, const Vector& b, const Vector&) { return Result{Octets(a, -(b.byte[15] >> 3 & 15))}; }},
      {"vpkuhum", Pack(16, [](const Vector& v, int i) { return v.Unsigned(16, i); })},
      {"vpkuwum", Pack(32, [](const Vector& v, int i) { return v.Unsigned(32, i); })},
      {"vpkuhus", Pack(16, [](const Vector& v, int i) { return ToUnsigned(int64_t(v.Unsigned(16, i)), 8); })},
      {"vpkuwus", Pack(32, [](const Vector& v, int i) { return ToUnsigned(int64_t(v.Unsigned(32, i)), 16); })},
      {"vpkshus", Pack(16, [](const Vector& v, int i) { return ToUnsigned(v.Signed(16, i), 8); })},
      {"vpkswus", Pack(32, [](const Vector& v, int i) { return ToUnsigned(v.Signed(32, i), 16); })},
      {"vpkshss", Pack(16, [](const Vector& v, int i) { return ToSigned(v.Signed(16, i), 8); })},
      {"vpkswss", Pack(32, [](const Vector& v, int i) { return ToSigned(v.Signed(32, i), 16); })},
      {"vpkpx", Pack(32, [](const Vector& v, int i) {
         const uint64_t w = v.Unsigned(32, i);
         return (w >> 24 & 1) << 15 | (w >> 19 & 31) << 10 | (w >> 11 & 31) << 5 | (w >> 3 & 31);
       })},
      {"vupkhpx", UnpackPixels(0)},
      {"vupklpx", UnpackPixels(4)},
      {"vmulesb", Product(8, true, 0)},
      {"vmulosb", Product(8, true, 1)},
      {"vmuleub", Product(8, false, 0)},
      {"vmuloub", Product(8, false, 1)},
      {"vmulesh", Product(16, true, 0)},
      {"vmulosh", Product(16, true, 1)},
      {"vmuleuh", Product(16, false, 0)},
      {"vmulouh", Product(16, false, 1)},
      {"vmhaddshs", EachHalfOfThree([](I a, I b, I c) { return ToSigned((a * b >> 15) + c, 16); })},
      {"vmhraddshs", EachHalfOfThree([](I a, I b, I c) { return ToSigned(((a * b + 0x4000) >> 15) + c, 16); })},
      {"vmladduhm", EachHalfOfThree([](I a, I b, I c) { return a * b + c; })},
      {"vmsumubm", ProductSum(8, false, false, [](I s) { return s; })},
      {"vmsummbm", ProductSum(8, true, false, [](I s) { return s; })},
      {"vmsumuhm", ProductSum(16, false, false, [](I s) { return s; })},
      {"vmsumshm", ProductSum(16, true, true, [](I s) { return s; })},
      {"vmsumuhs", ProductSum(16, false, false, [](I s) { return ToUnsigned(s, 32); })},
      {"vmsumshs", ProductSum(16, true, true, [](I s) { return ToSigned(s, 32); })},
      {"vsum4ubs", Sum(8, false, 1)},
      {"vsum4sbs", Sum(8, true, 1)},
      {"vsum4shs", Sum(16, true, 1)},
      {"vsum2sws", Sum(32, true, 2)},
      {"vsumsws", Sum(32, true, 4)},
  };
  return functions;
}

}  // namespace any360::cpu::vmx_integer
