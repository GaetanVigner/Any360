// The lower bound of a call of zlib 1.2.3's inflate_fast (any360/xdk/zlib_123.h): its chain of table lookups alone.
// A code's place in the input is known only once the code before it has been looked up, so the lookups follow one
// another whatever else a decoder does at once. The plan says beforehand which table each lookup reads, its mask and the
// extra bits after it; what is left is the load, the shift by the bits it gives and the mask, and the input's next bytes
// every other lookup. No output, no copy, no branch on the input.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "any360/xdk/crt.h"
#include "xdk_zlib_123_calls.h"

namespace xdk_zlib123 {

struct Lookup {
  const uint8_t* table;
  uint32_t mask, extra;
};
struct Chain {
  const uint8_t* in = nullptr;
  uint64_t hold = 0;
  uint32_t bits = 0;
  std::vector<Lookup> lookups;
};

// The lookups of the call laid out in `m`, from its first symbol to the one it stops before.
inline Chain PlanChain(const any360::xdk::Memory& m, bool value_first) {
  const uint32_t state = Get32(m, kStream + 28), begin = Get32(m, kStream);
  const uint32_t last = begin + Get32(m, kStream + 4) - 5, end = Get32(m, kStream + 12) + Get32(m, kStream + 16) - 257;
  const uint8_t *const lens = m.Host(Get32(m, state + 76)), *const dists = m.Host(Get32(m, state + 80));
  const uint32_t lens_mask = (1u << Get32(m, state + 84)) - 1, dists_mask = (1u << Get32(m, state + 88)) - 1;
  Chain c;
  c.in = m.Host(begin), c.hold = Get32(m, state + 56), c.bits = Get32(m, state + 60);
  uint64_t hold = c.hold;
  uint32_t bits = c.bits, in = begin, out = Get32(m, kStream + 12);
  const auto lookup = [&](const uint8_t* table, uint32_t mask, uint32_t& op, uint32_t& value) {
    while (bits < 32) hold |= uint64_t(*m.Host(in++)) << bits, bits += 8;
    const uint8_t* e = table + (hold & mask) * 4;
    op = value_first ? e[2] : e[0];
    const uint32_t drop = value_first ? e[3] : e[1];
    value = value_first ? e[0] * 256u + e[1] : e[2] * 256u + e[3];
    hold >>= drop, bits -= drop;
    const uint32_t extra = op & 16 ? op & 15 : 0;
    c.lookups.push_back({table, mask, extra});
    value += op & 16 ? uint32_t(hold & ((1u << extra) - 1)) : 0;
    hold >>= extra, bits -= extra;
  };
  // The input's place as the function counts it: its bytes read ahead given back.
  while (in - bits / 8 < last && out < end) {
    uint32_t op, value;
    lookup(lens, lens_mask, op, value);
    if (op && !(op & 0xF0)) lookup(lens + value * 4, (1u << op) - 1, op, value);
    if (!op) {
      ++out;
      continue;
    }
    if (!(op & 16)) break;
    out += value;
    lookup(dists, dists_mask, op, value);
    if (op && !(op & 0xF0)) lookup(dists + value * 4, (1u << op) - 1, op, value);
    if (!(op & 16)) break;
  }
  return c;
}

template <bool kValueFirst>
[[gnu::noinline]] uint64_t RunChain(const Chain& c) {
  using any360::xdk::detail::Load32;
  using any360::xdk::detail::Load64;
  uint64_t buffer = c.hold;
  uint32_t have = c.bits;
  const uint8_t* in = c.in;
  const auto step = [&](const Lookup& l) {
    const uint32_t e = Load32(l.table + (buffer & l.mask) * 4);
    const uint32_t drop = (kValueFirst ? e >> 24 : (e >> 8) & 255) + l.extra;
    buffer >>= drop, have -= drop;
  };
  for (size_t i = 0; i < c.lookups.size(); i += 2) {
    buffer |= Load64(in) << have;
    in += (63 - have) >> 3, have |= 56;
    step(c.lookups[i]);
    if (i + 1 < c.lookups.size()) step(c.lookups[i + 1]);
  }
  return buffer;
}

}  // namespace xdk_zlib123
