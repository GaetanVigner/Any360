// The copy crt.h's memcpy, forward copy and memmove used before the aligned-piece copy (two ends of the range read first and
// overlapping, the host's memmove above 128 bytes), kept for the race test and the benchmark to compare with.
#pragma once

#include <cstdint>
#include <cstring>

#include "any360/xdk/crt.h"

namespace any360::xdk::before {

using detail::Bytes32;
using detail::Load256;
using detail::Load32;
using detail::Load64;
using detail::Store256;
using detail::Store32;
using detail::Store64;

inline void Move(uint8_t* d, const uint8_t* s, uint32_t n) {
  if (n <= 32) {
    if (n >= 16) {
      const uint64_t a = Load64(s), b = Load64(s + 8), c = Load64(s + n - 16), e = Load64(s + n - 8);
      Store64(d, a);
      Store64(d + 8, b);
      Store64(d + n - 16, c);
      Store64(d + n - 8, e);
    } else if (n >= 8) {
      const uint64_t a = Load64(s), b = Load64(s + n - 8);
      Store64(d, a);
      Store64(d + n - 8, b);
    } else if (n >= 4) {
      const uint32_t a = Load32(s), b = Load32(s + n - 4);
      Store32(d, a);
      Store32(d + n - 4, b);
    } else if (n) {
      const uint8_t a = s[0], b = s[n >> 1], c = s[n - 1];
      d[0] = a;
      d[n >> 1] = b;
      d[n - 1] = c;
    }
    return;
  }
  if (n <= 64) {
    const Bytes32 a = Load256(s), b = Load256(s + n - 32);
    Store256(d, a);
    Store256(d + n - 32, b);
    return;
  }
  if (n <= 128) {
    const Bytes32 a = Load256(s), b = Load256(s + 32), c = Load256(s + n - 64), e = Load256(s + n - 32);
    Store256(d, a);
    Store256(d + 32, b);
    Store256(d + n - 64, c);
    Store256(d + n - 32, e);
    return;
  }
  std::memmove(d, s, n);
}

}  // namespace any360::xdk::before
