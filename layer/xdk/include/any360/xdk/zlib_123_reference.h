// The reference model of zlib 1.2.3's inflate_fast (any360/xdk/zlib_123.h has the native one): the function's own
// PowerPC written out step by step (Forza Motorsport 2's copy at 0x82802458, its registers' names), the plainest way,
// with what differs from one title's build to another as InflateFast123Build. The unit tests hold the native one to
// it, and it to each title's recompiled copy.
//
// r3 strm: the z_stream (next_in +0, avail_in +4, next_out +12, avail_out +16, msg +24, state +28). r4 start: the
// avail_out inflate() was entered with. The state: mode +0, wsize +40, whave +44, write +48, window +52, hold +56,
// bits +60, lencode +76, distcode +80, lenbits +84, distbits +88 (sane +7104 in 1.2.5). Returns nothing.
//
// Shifts are the PowerPC's (an amount of 32 to 63 gives 0). The model stops, returning false, where the function does
// not end or leaves the tests' memory: at an address `limits` refuses, after 1000 table links in one symbol, and at a
// copy whose count wraps below 0. The unit tests never compare such a call.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

#include "any360/xdk/crt.h"
#include "any360/xdk/zlib_123.h"

namespace any360::xdk::reference {

// Which guest addresses the tests' memory holds (nullptr: every one).
using InflateFast123Limits = bool (*)(uint32_t address, uint32_t size);

inline bool InflateFast123(const Memory& memory, uint32_t r3, uint32_t r4, uint32_t r1, const InflateFast123Build& build,
                           InflateFast123Limits limits = nullptr) {
  bool stopped = false;
  const auto outside = [&](uint32_t a, uint32_t size) {
    if (limits && !limits(a, size)) stopped = true;
    return stopped;
  };
  const auto l8 = [&](uint32_t a) -> uint32_t { return outside(a, 1) ? 0 : *memory.Host(a); };
  const auto l32 = [&](uint32_t a) -> uint32_t {
    if (outside(a, 4)) return 0;
    uint32_t v;
    std::memcpy(&v, memory.Host(a), 4);
    return std::byteswap(v);
  };
  const auto s8 = [&](uint32_t a, uint32_t v) {
    if (!outside(a, 1)) *memory.Host(a) = uint8_t(v);
  };
  const auto s32 = [&](uint32_t a, uint32_t v) {
    if (outside(a, 4)) return;
    v = std::byteswap(v);
    std::memcpy(memory.Host(a), &v, 4);
  };
  const auto slw = [](uint32_t v, uint32_t n) -> uint32_t { return (n & 32) ? 0 : v << (n & 31); };
  const auto srw = [](uint32_t v, uint32_t n) -> uint32_t { return (n & 32) ? 0 : v >> (n & 31); };

  uint32_t op = 0, code_bits = 0, value = 0;
  const auto entry = [&](uint32_t table, uint32_t index) {
    const uint32_t word = l32(table + (index << 2));
    if (build.spills) s32(r1 - 144, word);
    if (build.value_first) {
      value = word >> 16, op = (word >> 8) & 255, code_bits = word & 255;
    } else {
      op = word >> 24, code_bits = (word >> 16) & 255, value = word & 0xFFFF;
    }
  };

  const uint32_t r9 = l32(r3 + 28);                       // state
  uint32_t r30 = l32(r3 + 0) - 1;                         // in
  uint32_t r8 = l32(r3 + 12) - 1;                         // out
  const uint32_t r21 = l32(r3 + 4) + r30 - 5;             // last
  const uint32_t r24 = r8 - (r4 - l32(r3 + 16));          // beg
  const uint32_t r18 = r8 + l32(r3 + 16) - 257;           // end
  const uint32_t r27 = l32(r9 + 40), r20 = l32(r9 + 44);  // wsize, whave
  const uint32_t r28 = l32(r9 + 48), r19 = l32(r9 + 52);  // write, window
  uint32_t r10 = l32(r9 + 56), r11 = l32(r9 + 60);        // hold, bits
  const uint32_t r26 = l32(r9 + 76), r25 = l32(r9 + 80);  // lcode, dcode
  const uint32_t r23 = slw(1, l32(r9 + 84)) - 1;          // lmask
  const uint32_t r22 = slw(1, l32(r9 + 88)) - 1;          // dmask
  const auto byte_in = [&] {
    r30 += 1;
    r10 += slw(l8(r30), r11);
    r11 += 8;
  };
  uint32_t message = 0;

  do {  // 0x828024D0
    if (r11 < 15) byte_in(), byte_in();
    entry(r26, r23 & r10);
    for (uint32_t links = 0;; ) {
      r11 -= code_bits;
      r10 = srw(r10, code_bits);
      if (op == 0 || (op & 16)) break;
      if (op & 64) {  // 0x82802838
        if (op & 32) {
          s32(r9 + 0, 11);  // TYPE: the end of the block
          goto leave;
        }
        message = build.literal_message;
        goto bad;
      }
      if (++links > 1000) return false;
      entry(r26, ((slw(1, op) - 1) & r10) + value);
    }
    if (op == 0) {  // a literal
      r8 += 1;
      s8(r8, value);
    } else {  // 0x82802558: a length
      uint32_t r5 = value;
      uint32_t r7 = op & 15;
      if (r7) {
        if (r11 < r7) byte_in();
        r5 += (slw(1, r7) - 1) & r10;
        r11 -= r7;
        r10 = srw(r10, r7);
      }
      if (r11 < 15) byte_in(), byte_in();
      entry(r25, r22 & r10);
      for (uint32_t links = 0;; ) {  // 0x828025EC
        r11 -= code_bits;
        r10 = srw(r10, code_bits);
        if (op & 16) break;
        if (op & 64) {  // 0x8280282C
          message = build.distance_message;
          goto bad;
        }
        if (++links > 1000) return false;
        entry(r25, ((slw(1, op) - 1) & r10) + value);
      }
      r7 = op & 15;
      if (r11 < r7) {
        byte_in();
        if (r11 < r7) byte_in();
      }
      const uint32_t r31 = value + ((slw(1, r7) - 1) & r10);  // the distance
      r11 -= r7;
      r10 = srw(r10, r7);
      r7 = r8 - r24;
      if (r31 > r7) {  // from the window
        uint32_t r6 = r31 - r7;
        if (r6 > r20 && (!build.checks_sane || l32(r9 + 7104) != 0)) {
          message = build.far_message;
          goto bad;
        }
        const auto copy = [&](uint32_t& from, uint32_t count) {
          do {
            from += 1, r8 += 1;
            s8(r8, l8(from));
          } while (--count && !stopped);
        };
        r7 = r19 - 1;
        if (r28 == 0) {
          r7 += r27 - r6;
          if (r6 < r5) {
            r5 -= r6;
            copy(r7, r6);
            r7 = r8 - r31;
          }
        } else if (r28 < r6) {
          r7 += r27 + r28 - r6;
          r6 -= r28;
          if (r6 < r5) {
            r5 -= r6;
            copy(r7, r6);
            r7 = r19 - 1;
            if (r28 < r5) {
              r6 = r28;
              r5 -= r6;
              copy(r7, r6);
              r7 = r8 - r31;
            }
          }
        } else {
          r7 += r28 - r6;
          if (r6 < r5) {
            r5 -= r6;
            copy(r7, r6);
            r7 = r8 - r31;
          }
        }
        if (r5 > 0xFFFF0000u) return false;
        for (; r5; --r5) {
          r7 += 1, r8 += 1;
          s8(r8, l8(r7));
          if (stopped) return false;
        }
      } else {  // 0x828027A4: three bytes at least
        if (r5 < 3) return false;
        r7 = r8 - r31;
        for (; r5; --r5) {
          r7 += 1, r8 += 1;
          s8(r8, l8(r7));
          if (stopped) return false;
        }
      }
    }
    if (stopped) return false;
  } while (r30 < r21 && r8 < r18);  // 0x8280280C
  goto leave;
bad:  // 0x82802854
  s32(r3 + 24, message);
  s32(r9 + 0, build.bad_mode);
leave: {  // 0x82802860: the whole bytes not used go back
  const uint32_t whole = r11 >> 3;
  r30 -= whole;
  r11 -= whole << 3;
  s32(r3 + 12, r8 + 1);
  s32(r3 + 0, r30 + 1);
  r10 &= slw(1, r11) - 1;
  s32(r3 + 4, r21 - r30 + 5);
  s32(r3 + 16, r18 - r8 + 257);
  s32(r9 + 56, r10);
  s32(r9 + 60, r11);
}
  return !stopped;
}

}  // namespace any360::xdk::reference
