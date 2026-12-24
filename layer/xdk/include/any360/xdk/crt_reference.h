// What the replaced functions do, written for clarity and not for speed: the models the unit tests compare the
// replacements of crt.h with. They say what reaches memory for the calls a replacement accepts; in a title, the
// any360_xdk_verify setting compares each replacement with the function's real code on every call, which is what
// ties these models to the titles.
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>

#include "crt.h"

namespace any360::xdk::reference {

// A forward copy, one byte at a time.
inline void CopyForward(const Memory& memory, uint32_t dest, uint32_t source, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) *memory.Host(dest + i) = *memory.Host(source + i);
}

// memcpy of the XDK's CRT: its save of the destination's register below the stack pointer (std r3,-8(r1): the 64
// bits of the register, big-endian), then the forward copy to the address in the register's low half.
inline void Memcpy(const Memory& memory, uint64_t dest_register, uint32_t source, uint32_t size,
                   uint32_t stack_pointer) {
  for (uint32_t i = 0; i < 8; ++i) *memory.Host(stack_pointer - 8 + i) = uint8_t(dest_register >> (8 * (7 - i)));
  CopyForward(memory, uint32_t(dest_register), source, size);
}

// memmove of the XDK's CRT, as its code does it: nothing for a destination that is the source; memcpy (above) for a
// destination below the source, the two addresses compared as signed; otherwise the bytes from the last to the
// first.
inline void Memmove(const Memory& memory, uint64_t dest_register, uint32_t source, uint32_t size,
                    uint32_t stack_pointer) {
  const uint32_t dest = uint32_t(dest_register);
  if (dest == source) return;
  if (int32_t(dest) < int32_t(source)) {
    Memcpy(memory, dest_register, source, size, stack_pointer);
    return;
  }
  for (uint32_t i = size; i-- > 0;) *memory.Host(dest + i) = *memory.Host(source + i);
}

// memset: the low byte of `value`, `size` times.
inline void Memset(const Memory& memory, uint32_t dest, uint32_t value, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) *memory.Host(dest + i) = uint8_t(value);
}

// The string functions, each written after its instructions (the registers named as the code names them).

// wcslen: r11 walks the halfwords to past the first zero one; r3 = ((r11 - r3) >> 1) - 1.
inline uint64_t Wcslen(const Memory& memory, uint32_t string) {
  uint32_t r11 = string;
  uint16_t r10;
  do {
    r10 = uint16_t(*memory.Host(r11) << 8 | *memory.Host(r11 + 1));
    r11 += 2;
  } while (r10 != 0);
  return uint64_t(int64_t(int32_t(r11 - string) >> 1) - 1);
}

// strchr: with r4 zero, to the terminator; otherwise to the first byte equal to r4 (0 at the terminator).
inline uint64_t Strchr(const Memory& memory, uint64_t r3, uint32_t r4) {
  uint32_t at = uint32_t(r3);
  uint32_t r6 = *memory.Host(at);
  if (int32_t(r4) == 0) {
    while (r6 != 0) r6 = *memory.Host(++at);
    return (r3 & 0xFFFFFFFF00000000ull) | at;
  }
  for (;;) {
    if (r6 == 0) return 0;
    if (int32_t(r6) == int32_t(r4)) return (r3 & 0xFFFFFFFF00000000ull) | at;
    r6 = *memory.Host(++at);
  }
}

// strncmp: nothing for a count that is not positive; r3 = r8 - r7 for each pair of bytes, until the counter runs
// out, the first string ends or the difference is not zero.
inline uint64_t Strncmp(const Memory& memory, uint32_t r3, uint32_t r4, uint32_t r5) {
  if (int32_t(r5) <= 0) return 0;
  uint32_t ctr = r5;
  for (;;) {
    const uint64_t r8 = *memory.Host(r3++), r7 = *memory.Host(r4++);
    const uint64_t difference = r8 - r7;
    if (--ctr == 0 || r8 == 0) return difference;
    if (uint32_t(difference) != 0) return difference;
  }
}

// strncpy: bytes copied until the terminator has been or the count runs out, then count - 1 - copied zeros.
inline void Strncpy(const Memory& memory, uint32_t r3, uint32_t r4, uint32_t r5) {
  uint32_t r11 = r3;
  if (r5 == 0) return;
  for (;;) {
    const uint8_t r10 = *memory.Host(r4++);
    *memory.Host(r11++) = r10;
    if (r10 == 0) break;
    if (--r5 == 0) return;
  }
  for (uint32_t zeros = r5 - 1; zeros != 0; --zeros) *memory.Host(r11++) = 0;
}

// strrchr: r3 is the last place the byte was seen, r9 walks; with r4 zero, r3 itself walks to the terminator.
inline uint64_t Strrchr(const Memory& memory, uint64_t r3, uint32_t r4) {
  const uint64_t high = r3 & 0xFFFFFFFF00000000ull;
  uint32_t r9 = uint32_t(r3);
  uint32_t r5 = *memory.Host(r9);
  if (int32_t(r4) == 0) {
    while (r5 != 0) r5 = *memory.Host(++r9);
    return high | r9;
  }
  uint64_t found = 0;
  if (int32_t(r5) == int32_t(r4)) found = high | r9;
  while (r5 != 0) {
    r5 = *memory.Host(++r9);
    if (int32_t(r4) == int32_t(r5)) found = high | r9;
  }
  return found;
}

inline uint64_t Tolower(uint64_t r3) {
  const uint32_t r11 = uint32_t(r3) - 65;
  return r11 > 25 ? r3 : r3 + 32;
}
inline uint64_t Toupper(uint64_t r3) {
  const uint32_t r11 = uint32_t(r3) - 97;
  return r11 > 25 ? r3 : r3 - 32;
}

// wcsncpy: strncpy's steps on halfwords.
inline void Wcsncpy(const Memory& memory, uint32_t r3, uint32_t r4, uint32_t r5) {
  uint32_t r11 = r3;
  if (r5 == 0) return;
  for (;;) {
    const uint8_t high = *memory.Host(r4), low = *memory.Host(r4 + 1);
    r4 += 2;
    *memory.Host(r11) = high;
    *memory.Host(r11 + 1) = low;
    r11 += 2;
    if (!(high | low)) break;
    if (--r5 == 0) return;
  }
  for (uint32_t zeros = r5 - 1; zeros != 0; --zeros, r11 += 2) *memory.Host(r11) = *memory.Host(r11 + 1) = 0;
}

// wcscpy: halfwords copied until the zero one has been.
inline void Wcscpy(const Memory& memory, uint32_t r3, uint32_t r4) {
  for (uint32_t r11 = r3;; r11 += 2, r4 += 2) {
    const uint8_t high = *memory.Host(r4), low = *memory.Host(r4 + 1);
    *memory.Host(r11) = high;
    *memory.Host(r11 + 1) = low;
    if (!(high | low)) return;
  }
}

// strncat: r11 to the destination's terminator; then bytes copied until the source's terminator has been, or, the
// count run out, a terminator written.
inline void Strncat(const Memory& memory, uint32_t r3, uint32_t r4, uint32_t r5) {
  uint32_t r11 = r3;
  while (*memory.Host(r11) != 0) ++r11;
  while (r5 != 0) {
    const uint8_t r10 = *memory.Host(r4++);
    --r5;
    *memory.Host(r11++) = r10;
    if (r10 == 0) return;
  }
  *memory.Host(r11) = 0;
}

// wcscmp: r11 = the first string's halfword less the second's; while it is zero and the second's is not, the next
// two; then -1, 0 or 1 as r11 is negative, zero or positive.
inline uint64_t Wcscmp(const Memory& memory, uint32_t r3, uint32_t r4) {
  const auto half = [&](uint32_t at) { return uint32_t(*memory.Host(at)) << 8 | *memory.Host(at + 1); };
  int64_t r11;
  for (;;) {
    r11 = int64_t(half(r3));
    const int64_t r10 = int64_t(half(r4));
    r11 = r11 - r10;
    if (r11 != 0 || r10 == 0) break;
    r4 += 2;
    r3 += 2;
  }
  if (r11 < 0) return uint64_t(int64_t(-1));
  return r11 > 0 ? 1 : 0;
}

// strlen, the loop of bytes: r3 walks to past the terminator; r3 = the low half of (r3 - r11 - 1).
inline uint64_t Strlen(const Memory& memory, uint32_t r3) {
  const uint32_t r11 = r3;
  uint8_t r10;
  do {
    r10 = *memory.Host(r3);
    ++r3;
  } while (r10 != 0);
  return uint32_t(r3 - r11 - 1);
}

// strcmp, the loop of bytes: r3 = r10 - r9 for each pair of bytes, until the first string ends or r3 is not zero.
inline uint64_t Strcmp(const Memory& memory, uint32_t r3, uint32_t r4) {
  uint32_t r11 = r3;
  for (;;) {
    const int64_t r10 = *memory.Host(r11), r9 = *memory.Host(r4);
    const int64_t difference = r10 - r9;
    if (r10 == 0) return uint64_t(difference);
    ++r11;
    ++r4;
    if (difference != 0) return uint64_t(difference);
  }
}

// mbtowc: 0 with no source or no count; the byte read; for the terminator, a zero halfword stored when there is a
// destination, and 0; otherwise the byte stored as a halfword when there is a destination, and 1.
inline uint64_t Mbtowc(const Memory& memory, uint32_t r3, uint32_t r4, uint32_t r5) {
  if (r4 == 0 || r5 == 0) return 0;
  const uint8_t r11 = *memory.Host(r4);
  if (r11 == 0) {
    if (r3 != 0) *memory.Host(r3) = 0, *memory.Host(r3 + 1) = 0;
    return 0;
  }
  if (r3 != 0) *memory.Host(r3) = 0, *memory.Host(r3 + 1) = r11;
  return 1;
}

// _stricmp: r6 and r5 the next bytes of the second and the first string; r3 = r5 - r6; out at the second's end;
// equal, the next two; otherwise each lowered when it is 'A' to 'Z', r3 = r5 - r6 again, and out unless that is 0.
inline uint64_t Stricmp(const Memory& memory, uint32_t r3, uint32_t r4) {
  uint32_t r9 = r3 - 1;
  r4 = r4 - 1;
  for (;;) {
    int64_t r6 = *memory.Host(++r4), r5 = *memory.Host(++r9);
    int64_t difference = r5 - r6;
    if (r6 == 0) return uint64_t(difference);
    if (difference == 0) continue;
    if (r6 >= 65 && r6 <= 90) r6 |= 32;
    if (r5 >= 65 && r5 <= 90) r5 |= 32;
    difference = r5 - r6;
    if (difference != 0) return uint64_t(difference);
  }
}

// strstr: r3 as it came for an empty needle; 0 for an empty string; from each place of the string, the needle's
// bytes against the string's until one differs or either ends; found when the needle has ended.
inline uint64_t Strstr(const Memory& memory, uint64_t r3, uint32_t r4) {
  if (*memory.Host(r4) == 0) return r3;
  if (*memory.Host(uint32_t(r3)) == 0) return 0;
  for (;;) {
    uint32_t r11 = r4;
    const uint32_t r9 = uint32_t(r3) - r4;
    for (;;) {
      const uint8_t r10 = *memory.Host(r11);
      if (r10 == 0) break;
      if (*memory.Host(r9 + r11) != r10) break;
      ++r11;
      if (*memory.Host(r9 + r11) == 0) break;
    }
    if (*memory.Host(r11) == 0) return r3;
    ++r3;
    if (*memory.Host(uint32_t(r3)) == 0) return 0;
  }
}

// strlen, the C runtime's own (bytes to a word boundary, then whole words): r3 counts the bytes before the first
// zero one, the words tested with ((w & 0x7F7F7F7F) + 0x7F7F7F7F | w | 0x7F7F7F7F) inverted, a zero byte's place in
// the word by its leading zeros.
inline uint64_t StrlenWords(const Memory& memory, uint32_t r3) {
  auto byte = [&](uint32_t at) { return uint32_t(*memory.Host(at)); };
  uint32_t r7 = r3 + 1;
  uint64_t count = 0;
  if (byte(r3) == 0) return 0;
  while (r7 & 3) {
    const uint32_t r4 = byte(r7);
    ++r7;
    ++count;
    if (r4 == 0) return count;
  }
  ++count;
  for (;;) {
    const uint32_t w = byte(r7) << 24 | byte(r7 + 1) << 16 | byte(r7 + 2) << 8 | byte(r7 + 3);
    const uint32_t r8 = ~(((w & 0x7F7F7F7Fu) + 0x7F7F7F7Fu) | w | 0x7F7F7F7Fu);
    if (r8) return count + uint32_t(__builtin_clz(r8)) / 8;
    r7 += 4;
    count += 4;
  }
}

// wcschr: r3 walks the halfwords while its element is not zero and not the low half of r4; r3 when it stops on
// that value (the terminator when r4's low half is 0), else 0. r3 moves by 64-bit adds.
inline uint64_t Wcschr(const Memory& memory, uint64_t r3, uint32_t r4) {
  auto half = [&](uint64_t at) { return uint32_t(*memory.Host(uint32_t(at))) << 8 | *memory.Host(uint32_t(at) + 1); };
  const uint32_t r10 = r4 & 0xFFFF;
  uint32_t r11 = half(r3);
  while (r11 != 0 && r11 != r10) {
    r3 += 2;
    r11 = half(r3);
  }
  return half(r3) == r10 ? r3 : 0;
}

// wcsstr: r3 as it came for an empty needle; 0 for an empty string; from each place of the string (r3 moved by
// 64-bit adds), the needle's halfwords against the string's until one differs or either ends; found when the
// needle has ended.
inline uint64_t Wcsstr(const Memory& memory, uint64_t r3, uint32_t r4) {
  auto half = [&](uint32_t at) { return uint32_t(*memory.Host(at)) << 8 | *memory.Host(at + 1); };
  if (half(r4) == 0) return r3;
  if (half(uint32_t(r3)) == 0) return 0;
  for (;;) {
    uint32_t r11 = r4;
    const uint32_t r9 = uint32_t(r3) - r4;
    for (;;) {
      const uint32_t r10 = half(r11);
      if (r10 == 0) break;
      if (half(r9 + r11) != r10) break;
      r11 += 2;
      if (half(r9 + r11) == 0) break;
    }
    if (half(r11) == 0) return r3;
    r3 += 2;
    if (half(uint32_t(r3)) == 0) return 0;
  }
}

// The helpers on a double's bits, each after its instructions: the double stored at r1 + 16, then read back in
// halfwords and words.
namespace doubles {
inline void Store(const Memory& memory, uint32_t at, uint64_t v) {
  for (uint32_t i = 0; i < 8; ++i) *memory.Host(at + i) = uint8_t(v >> (56 - 8 * i));
}
inline uint32_t Half(const Memory& memory, uint32_t at) { return uint32_t(*memory.Host(at)) << 8 | *memory.Host(at + 1); }
inline uint32_t Word(const Memory& memory, uint32_t at) { return Half(memory, at) << 16 | Half(memory, at + 2); }
inline uint64_t Load(const Memory& memory, uint32_t at) { return uint64_t(Word(memory, at)) << 32 | Word(memory, at + 4); }
}  // namespace doubles
// _finite: r11 = (the top halfword & 0x7FF0) - 0x7FF0; r3 = 1 unless that is zero.
inline uint64_t Finite(const Memory& memory, uint32_t r1, uint64_t f1) {
  doubles::Store(memory, r1 + 16, f1);
  const uint32_t r11 = (doubles::Half(memory, r1 + 16) & 0x7FF0) - 32752;
  return r11 == 0 ? 0 : 1;
}
// _isnan: with r11 = the top halfword & 0x7FF8: 0x7FF0 and a bit set in the low 19 of the top word or in the low
// word, 1; otherwise 1 when r11 is 0x7FF8, else 0.
inline uint64_t Isnan(const Memory& memory, uint32_t r1, uint64_t f1) {
  doubles::Store(memory, r1 + 16, f1);
  const uint32_t r11 = doubles::Half(memory, r1 + 16) & 0x7FF8;
  if (r11 == 32752) {
    if ((doubles::Word(memory, r1 + 16) & 0x7FFFF) != 0) return 1;
    if (doubles::Word(memory, r1 + 20) != 0) return 1;
  }
  return r11 == 32760 ? 1 : 0;
}
// _sptype: the top word 0x7FF00000 and the low one 0, 1; 0xFFF00000 and 0, 2; then as _isnan's two cases, 3 for
// 0x7FF8 and 4 for 0x7FF0 with a bit set; 0 otherwise.
inline uint64_t Sptype(const Memory& memory, uint32_t r1, uint64_t f1) {
  doubles::Store(memory, r1 + 16, f1);
  const uint32_t r10 = doubles::Word(memory, r1 + 16), r9 = doubles::Word(memory, r1 + 20);
  if (r10 == 0x7FF00000u) {
    if (r9 == 0) return 1;
  } else if (r10 == 0xFFF00000u && r9 == 0) {
    return 2;
  }
  const uint32_t r11 = doubles::Half(memory, r1 + 16) & 0x7FF8;
  if (r11 == 32760) return 3;
  if (r11 == 32752 && ((r10 & 0x7FFFF) != 0 || r9 != 0)) return 4;
  return 0;
}
// _get_exp: r11 = ((the top halfword >> 4) & 0x7FF) - 1022; r3 = its low 16 bits sign-extended.
inline uint64_t GetExp(const Memory& memory, uint32_t r1, uint64_t f1) {
  doubles::Store(memory, r1 + 16, f1);
  const uint32_t r11 = ((doubles::Half(memory, r1 + 16) >> 4) & 0x7FF) - 1022;
  return uint64_t(int64_t(int16_t(uint16_t(r11))));
}
// _set_exp: the double at r1 + 16 and at r1 - 16; r11 = (r4 + 1022) << 4, or'd with the top halfword & 0x800F, its
// low 16 bits stored over the top of the copy at r1 - 16, which is the double returned.
inline uint64_t SetExp(const Memory& memory, uint32_t r1, uint64_t f1, uint32_t r4) {
  doubles::Store(memory, r1 + 16, f1);
  uint32_t r11 = r4 + 1022;
  doubles::Store(memory, r1 - 16, f1);
  r11 = r11 << 4;
  const uint32_t r10 = doubles::Half(memory, r1 + 16) & 32783;
  r11 |= r10;
  *memory.Host(r1 - 16) = uint8_t(r11 >> 8);
  *memory.Host(r1 - 15) = uint8_t(r11);
  return doubles::Load(memory, r1 - 16);
}
// _add_exp: the double at r1 - 8, r1 + 16 and r1 - 16; r11 = (((the top halfword >> 4) & 0x7FF) + r4) << 4, then
// as _set_exp.
inline uint64_t AddExp(const Memory& memory, uint32_t r1, uint64_t f1, uint32_t r4) {
  doubles::Store(memory, r1 - 8, f1);
  doubles::Store(memory, r1 + 16, f1);
  const uint32_t r10 = doubles::Half(memory, r1 - 8);
  uint32_t r11 = doubles::Half(memory, r1 + 16);
  doubles::Store(memory, r1 - 16, f1);
  r11 = (r11 >> 4) & 0x7FF;
  r11 = (r11 + r4) << 4;
  r11 |= r10 & 32783;
  *memory.Host(r1 - 16) = uint8_t(r11 >> 8);
  *memory.Host(r1 - 15) = uint8_t(r11);
  return doubles::Load(memory, r1 - 16);
}

// memcpy_s and memmove_s as their instructions run on the accepted paths: a count of 0 gives 0; otherwise memcpy
// (memmove) from the function's frame, then 0.
inline uint64_t MemcpyS(const Memory& memory, uint64_t r3, uint32_t r4, uint32_t r5, uint32_t r6, uint32_t r1) {
  (void)r4;
  if (r6) Memcpy(memory, r3, r5, r6, r1 - 112);
  return 0;
}
inline uint64_t MemmoveS(const Memory& memory, uint64_t r3, uint32_t r4, uint32_t r5, uint32_t r6, uint32_t r1) {
  (void)r4;
  if (r6) Memmove(memory, r3, r5, r6, r1 - 96);
  return 0;
}

// _wcsicmp's loop: each element lowered when it is 65 to 90, the walk stopping at a lowered first element of 0 or
// at elements that differ; r3 = the first's lowered element minus the second's (subf on 64 bits).
inline uint64_t Wcsicmp(const Memory& memory, uint32_t r3, uint32_t r4) {
  const auto half = [&](uint32_t at) { return uint32_t(*memory.Host(at)) << 8 | *memory.Host(at + 1); };
  uint64_t r9, r10;
  for (;;) {
    uint64_t r11 = half(r3);
    r10 = (r11 < 65 || r11 > 90) ? r11 : r11 + 32;
    r9 = r10 & 0xFFFF;
    r11 = half(r4);
    r10 = (r11 < 65 || r11 > 90) ? r11 : r11 + 32;
    r3 += 2;
    r4 += 2;
    if ((r9 & 0xFFFF) == 0 || (r9 & 0xFFFF) != (r10 & 0xFFFF)) break;
  }
  return (r9 & 0xFFFF) - (r10 & 0xFFFF);
}

// floor and ceil, instruction by instruction: fctidz (toward 0, saturated, NaN to the most negative), fcfid, fsub
// / fadd, three fsel (a >= 0 or -0 takes the second operand; NaN the third).
namespace rounding {
inline double Fsel(double a, double b, double c) { return a >= 0.0 ? b : c; }
inline double FctidzFcfid(double x) {
  if (std::isnan(x)) return -9223372036854775808.0;
  if (x >= 9223372036854775808.0) return double(INT64_MAX);
  if (x <= -9223372036854775808.0) return -9223372036854775808.0;
  return double(int64_t(std::trunc(x)));
}
}  // namespace rounding
inline uint64_t Floor(uint64_t f1_bits) {
  const double f1 = std::bit_cast<double>(f1_bits);
  const double f0 = rounding::FctidzFcfid(f1), f13a = std::fabs(f1), f12 = 1e18 - f13a, f11 = -f13a;
  const double f10 = f1 - f0, f13 = f0 - 1.0;
  double r = rounding::Fsel(f10, f0, f13);
  r = rounding::Fsel(f12, r, f1);
  return std::bit_cast<uint64_t>(rounding::Fsel(f11, f1, r));
}
inline uint64_t Ceil(uint64_t f1_bits) {
  const double f1 = std::bit_cast<double>(f1_bits);
  const double f0 = rounding::FctidzFcfid(f1), f13a = std::fabs(f1), f12 = 1e18 - f13a, f11 = -f13a;
  const double f10 = f0 - f1, f13 = f0 + 1.0;
  double r = rounding::Fsel(f10, f0, f13);
  r = rounding::Fsel(f12, r, f1);
  return std::bit_cast<uint64_t>(rounding::Fsel(f11, f1, r));
}

// The unsigned 64-bit to double helper: cntlzd, sld, then for a value not 0 the mantissa (rldicl 53,12) under the
// exponent 1086 - shift (rldimi 52,1); std r3,-8(r1); the bits in f1.
inline uint64_t Uint64ToDouble(const Memory& memory, uint32_t r1, uint64_t r3) {
  const uint64_t r5 = r3 ? uint64_t(__builtin_clzll(r3)) : 64;
  r3 = r5 < 64 ? r3 << r5 : 0;
  if (r3) {
    const uint64_t exponent = 1086 - r5;
    r3 = ((r3 << 53 | r3 >> 11) & 0x000FFFFFFFFFFFFFull) | (exponent << 52 & 0x7FF0000000000000ull);
  }
  doubles::Store(memory, r1 - 8, r3);
  return r3;
}

// The character class functions: lis/addi the static locale, lwz its table (+200), rlwinm the 32-bit index c * 2,
// lhzx the class word, then rlwinm or andi. of the function's bits.
inline uint64_t Ctype(const Memory& memory, uint32_t locale, uint32_t mask, uint64_t r3) {
  const auto word = [&](uint32_t at) {
    const uint8_t* p = memory.Host(at);
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  const uint32_t r10 = uint32_t(r3) << 1;
  const uint32_t r11 = word(locale + 200);
  const uint8_t* p = memory.Host(r11 + r10);
  return (uint32_t(p[0]) << 8 | p[1]) & mask;
}

// The strtol core, branch by branch as its code goes (r25 the string, r23 the end pointer, r28 the base, r24 the
// flags, r26 the value, r29 the next byte's address, r31 the byte). What it ends with: the paths that call errno
// (EINVAL with _invalid_parameter, ERANGE) are reported, not taken; the end pointer's stores are made in order.
struct StrtolResult {
  enum Path { kDone, kInvalid, kRange, kMultibyte } path;
  uint64_t r3;
};
inline StrtolResult Strtol(const Memory& memory, uint32_t locale_pointer, uint32_t r25, uint32_t r23, uint32_t r28,
                           uint32_t r24) {
  const auto word = [&](uint32_t at) {
    const uint8_t* p = memory.Host(at);
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  const auto store = [&](uint32_t at, uint32_t v) {
    uint8_t* p = memory.Host(at);
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  };
  const auto byte = [&](uint32_t at) { return uint32_t(*memory.Host(at)); };
  const auto half = [&](uint32_t at) { return uint32_t(*memory.Host(at)) << 8 | *memory.Host(at + 1); };
  const auto extsb = [](uint32_t b) { return int32_t(int8_t(uint8_t(b))); };
  if (r23) store(r23, r25);
  if (!r25) return {StrtolResult::kInvalid, 0};
  if (r28 != 0 && (int32_t(r28) < 2 || int32_t(r28) > 36)) return {StrtolResult::kInvalid, 0};
  uint32_t r31 = byte(r25), r29 = r25 + 1;
  uint64_t r26 = 0;
  const uint32_t r10 = word(locale_pointer);
  for (;;) {
    if (int32_t(word(r10 + 172)) > 1) return {StrtolResult::kMultibyte, 0};
    if (!(half(word(r10 + 200) + (r31 & 0xFF) * 2) & 8)) break;
    r31 = byte(r29++);
  }
  if (extsb(r31) == 45) r24 |= 2;
  if (extsb(r31) == 45 || extsb(r31) == 43) r31 = byte(r29++);
  if (r28 == 0) {
    if (extsb(r31) != 48) {
      r28 = 10;
    } else {
      const int32_t x = extsb(byte(r29));
      r28 = (x == 120 || x == 88) ? 16 : 8;
    }
  }
  if (r28 == 16 && extsb(r31) == 48) {
    const int32_t x = extsb(byte(r29));
    if (x == 120 || x == 88) {
      r31 = byte(r29 + 1);
      r29 += 2;
    }
  }
  const uint32_t r8 = word(r10 + 200), r9 = 0xFFFFFFFFu / r28;
  for (;;) {
    const uint32_t r11c = half(r8 + (r31 & 0xFF) * 2);
    uint32_t r11;
    if (r11c & 4) {
      r11 = uint32_t(extsb(r31) - 48);
    } else if (r11c & 259) {
      int32_t u = extsb(r31);
      if (u >= 97 && u <= 122) u -= 32;
      r11 = uint32_t(u - 55);
    } else {
      break;
    }
    if (r11 >= r28) break;
    r24 |= 8;
    if (uint32_t(r26) < r9 || (uint32_t(r26) == r9 && r11 <= 0xFFFFFFFFu - r9 * r28)) {
      r26 = uint64_t(int64_t(int32_t(uint32_t(r26))) * int64_t(int32_t(r28))) + uint64_t(int64_t(int32_t(r11)));
    } else {
      r24 |= 4;
      if (!r23) break;
    }
    r31 = byte(r29++);
  }
  r29 -= 1;
  if (!(r24 & 8)) {
    if (r23) r29 = r25;
    r26 = 0;
  } else if (r24 & 4) {
    return {StrtolResult::kRange, 0};
  } else if (!(r24 & 1)) {
    if ((r24 & 2) ? uint32_t(r26) > 0x80000000u : uint32_t(r26) > 0x7FFFFFFFu) return {StrtolResult::kRange, 0};
  }
  if (r23) store(r23, r29);
  if (r24 & 2) r26 = uint64_t(0) - r26;
  return {StrtolResult::kDone, r26};
}
// _strtoi64's core: the same branches, the value in 64 bits (divdu, cmpld, mulld; the digit zero-extended).
inline StrtolResult Strtoi64(const Memory& memory, uint32_t locale_pointer, uint32_t r25, uint32_t r23, uint32_t r28,
                           uint32_t r24) {
  const auto word = [&](uint32_t at) {
    const uint8_t* p = memory.Host(at);
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  const auto store = [&](uint32_t at, uint32_t v) {
    uint8_t* p = memory.Host(at);
    p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
  };
  const auto byte = [&](uint32_t at) { return uint32_t(*memory.Host(at)); };
  const auto half = [&](uint32_t at) { return uint32_t(*memory.Host(at)) << 8 | *memory.Host(at + 1); };
  const auto extsb = [](uint32_t b) { return int32_t(int8_t(uint8_t(b))); };
  if (r23) store(r23, r25);
  if (!r25) return {StrtolResult::kInvalid, 0};
  if (r28 != 0 && (int32_t(r28) < 2 || int32_t(r28) > 36)) return {StrtolResult::kInvalid, 0};
  uint32_t r31 = byte(r25), r29 = r25 + 1;
  uint64_t r26 = 0;
  const uint32_t r10 = word(locale_pointer);
  for (;;) {
    if (int32_t(word(r10 + 172)) > 1) return {StrtolResult::kMultibyte, 0};
    if (!(half(word(r10 + 200) + (r31 & 0xFF) * 2) & 8)) break;
    r31 = byte(r29++);
  }
  if (extsb(r31) == 45) r24 |= 2;
  if (extsb(r31) == 45 || extsb(r31) == 43) r31 = byte(r29++);
  if (r28 == 0) {
    if (extsb(r31) != 48) {
      r28 = 10;
    } else {
      const int32_t x = extsb(byte(r29));
      r28 = (x == 120 || x == 88) ? 16 : 8;
    }
  }
  if (r28 == 16 && extsb(r31) == 48) {
    const int32_t x = extsb(byte(r29));
    if (x == 120 || x == 88) {
      r31 = byte(r29 + 1);
      r29 += 2;
    }
  }
  const uint32_t r7 = word(r10 + 200);
  const uint64_t r9 = uint64_t(int64_t(int32_t(r28))), r8 = ~0ull / r9;
  for (;;) {
    const uint32_t r11c = half(r7 + (r31 & 0xFF) * 2);
    uint32_t r11;
    if (r11c & 4) {
      r11 = uint32_t(extsb(r31) - 48);
    } else if (r11c & 259) {
      int32_t u = extsb(r31);
      if (u >= 97 && u <= 122) u -= 32;
      r11 = uint32_t(u - 55);
    } else {
      break;
    }
    if (r11 >= r28) break;
    r24 |= 8;
    if (r26 < r8 || (r26 == r8 && uint64_t(r11) <= ~0ull - (~0ull / r9) * r9)) {
      r26 = r9 * r26 + uint64_t(r11);
    } else {
      r24 |= 4;
      if (!r23) break;
    }
    r31 = byte(r29++);
  }
  r29 -= 1;
  if (!(r24 & 8)) {
    if (r23) r29 = r25;
    r26 = 0;
  } else if (r24 & 4) {
    return {StrtolResult::kRange, 0};
  } else if (!(r24 & 1)) {
    if ((r24 & 2) ? r26 > 0x8000000000000000ull : r26 > 0x7FFFFFFFFFFFFFFFull) return {StrtolResult::kRange, 0};
  }
  if (r23) store(r23, r29);
  if (r24 & 2) r26 = uint64_t(0) - r26;
  return {StrtolResult::kDone, r26};
}

}  // namespace any360::xdk::reference
