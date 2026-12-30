// One call of zlib 1.2.3's inflate_fast for the tests and benchmarks (any360/xdk/zlib_123.h): random codes, symbols,
// window and room, laid out in a megabyte of guest memory as inflate() leaves them.
#pragma once

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

#include "any360/xdk/crt.h"
#include "xdk_zlib_123_streams.h"

namespace xdk_zlib123 {

constexpr uint32_t kArena = 1u << 20;
constexpr uint32_t kStream = 0x1000, kState = 0x2000, kCodes = 0x8000, kInput = 0x10000, kWindow = 0x40000;
constexpr uint32_t kOutput = 0x60000, kStackPointer = kArena - 0x400;

inline void Put32(const any360::xdk::Memory& m, uint32_t at, uint32_t v) {
  uint8_t* p = m.Host(at);
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
inline uint32_t Get32(const any360::xdk::Memory& m, uint32_t at) {
  const uint8_t* p = m.Host(at);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

struct Call {
  std::vector<Code> table;
  uint32_t dists = 0, lens_bits = 9, dists_bits = 6;  // dists: the distance table's first entry
  std::vector<uint8_t> input;
  uint32_t hold = 0, bits = 0;
  uint32_t wsize = 0, whave = 0, write = 0;
  uint32_t earlier = 0, avail_out = 0;  // the bytes this inflate() wrote before, the room left
};

struct CallShape {
  bool fixed = false;
  uint32_t symbols = 200, literal_share = 50;
  bool overreach = false;   // some distances past what the window holds
  bool end_of_block = true;
  uint32_t window = 32768;  // 0: no window yet
  uint32_t reach = 32768;   // the largest distance
};

inline Call MakeCall(std::mt19937& rng, const CallShape& shape) {
  Call c;
  std::vector<uint32_t> ll, dl;
  if (shape.fixed) {
    ll.assign(288, 8);
    for (uint32_t i = 144; i < 256; ++i) ll[i] = 9;
    for (uint32_t i = 256; i < 280; ++i) ll[i] = 7;
    dl.assign(32, 5);
    c.dists_bits = 5;
  } else {
    const uint32_t spread = 1 + rng() % 14;
    std::vector<uint64_t> lw(286), dw(30);
    for (auto& v : lw) v = 1 + (rng() >> (32 - spread));
    for (auto& v : dw) v = 1 + (rng() >> (32 - spread));
    ll = HuffmanLengths(lw, 15), dl = HuffmanLengths(dw, 15);
  }
  InflateTable(false, ll, c.table, c.lens_bits);
  c.dists = uint32_t(c.table.size());
  InflateTable(true, dl, c.table, c.dists_bits);
  if (shape.window) {
    c.wsize = shape.window;
    if (rng() % 2) {
      c.whave = c.wsize, c.write = rng() % c.wsize;
    } else {
      c.whave = c.write = rng() % c.wsize;
    }
  }
  c.earlier = rng() % 3 ? rng() % 2000 : 0;
  const auto lc = Codes(ll), dc = Codes(dl);
  BitWriter w;
  const uint32_t skip = rng() % 8;
  w.Put(rng() & ((1u << skip) - 1), skip);
  size_t written = c.earlier;
  for (uint32_t i = 0; i < shape.symbols; ++i) {
    const size_t held = std::min<size_t>(written + c.whave, shape.reach);
    if (rng() % 100 < shape.literal_share || (!held && !shape.overreach)) {
      const uint32_t lit = rng() % 256;
      w.Put(lc[lit], ll[lit]);
      ++written;
      continue;
    }
    const uint32_t ls = rng() % 29, le = kLenExtra[ls] ? rng() % (1u << kLenExtra[ls]) : 0;
    uint32_t ds = rng() % 30;
    if (!shape.overreach || rng() % 64) {
      if (!held) continue;
      while (kDists[ds] > held) ds = rng() % 30;
    }
    uint32_t de = kDistExtra[ds] ? rng() % (1u << kDistExtra[ds]) : 0;
    if (!shape.overreach && kDists[ds] + de > held) de = uint32_t(held) - kDists[ds];
    w.Put(lc[257 + ls], ll[257 + ls]);
    if (kLenExtra[ls]) w.Put(le, kLenExtra[ls]);
    w.Put(dc[ds], dl[ds]);
    if (kDistExtra[ds]) w.Put(de, kDistExtra[ds]);
    written += kLens[ls] + le;
  }
  if (shape.end_of_block) w.Put(lc[256], ll[256]);
  for (int i = 0; i < 8; ++i) w.Put(rng() & 255, 8);
  w.Flush();
  // The buffer inflate() comes with: under a byte, or up to three more.
  c.bits = 8 - skip, c.hold = w.bytes[0] >> skip;
  size_t used = 1;
  for (uint32_t more = rng() % 4 == 0 ? rng() % 3 : 0; more && w.bytes.size() > used + 8; --more) {
    c.hold |= uint32_t(w.bytes[used++]) << c.bits, c.bits += 8;
  }
  c.input.assign(w.bytes.begin() + long(used), w.bytes.end());
  const uint32_t all = uint32_t(written - c.earlier);
  c.avail_out = 258 + (rng() % 2 ? all : rng() % (all + 1));
  return c;
}

// Where a call's parts lie, `value_first` the build's order of a table entry. The rest of the memory is left as is.
inline void Place(const any360::xdk::Memory& m, const Call& c, bool value_first) {
  for (size_t i = 0; i < c.table.size(); ++i) {
    const Code& e = c.table[i];
    Put32(m, kCodes + uint32_t(i) * 4,
          value_first ? uint32_t(e.value) << 16 | uint32_t(e.op) << 8 | e.bits
                      : uint32_t(e.op) << 24 | uint32_t(e.bits) << 16 | e.value);
  }
  std::copy(c.input.begin(), c.input.end(), m.Host(kInput));
  Put32(m, kStream + 0, kInput), Put32(m, kStream + 4, uint32_t(c.input.size()));
  Put32(m, kStream + 12, kOutput + c.earlier), Put32(m, kStream + 16, c.avail_out);
  Put32(m, kStream + 28, kState);
  Put32(m, kState + 0, 18);
  Put32(m, kState + 40, c.wsize), Put32(m, kState + 44, c.whave), Put32(m, kState + 48, c.write);
  Put32(m, kState + 52, c.wsize ? kWindow : 0);
  Put32(m, kState + 56, c.hold), Put32(m, kState + 60, c.bits);
  Put32(m, kState + 76, kCodes), Put32(m, kState + 80, kCodes + c.dists * 4);
  Put32(m, kState + 84, c.lens_bits), Put32(m, kState + 88, c.dists_bits);
  Put32(m, kState + 7104, 1);
}
inline uint32_t Start(const Call& c) { return c.earlier + c.avail_out; }

// A shape drawn for the tests: every kind of block, window and share of literals.
inline CallShape RandomShape(std::mt19937& rng, bool overreach) {
  CallShape s;
  s.fixed = rng() % 4 == 0;
  s.symbols = rng() % 4 ? 1 + rng() % 60 : 100 + rng() % 500;
  s.literal_share = rng() % 101;
  s.overreach = overreach;
  s.end_of_block = rng() % 2 == 0;
  s.window = rng() % 4 ? 32768 : rng() % 2 ? 0 : 512u << (rng() % 6);
  s.reach = rng() % 3 ? 32768 : 1 + rng() % 40;
  return s;
}

// Entries zlib's tables never have, or codes that end the block with an error.
inline void Corrupt(std::mt19937& rng, Call& c) {
  for (uint32_t i = 1 + rng() % 4; i; --i) {
    Code& e = c.table[rng() % c.table.size()];
    switch (rng() % 8) {
      case 0: e.op = 64; break;                           // an invalid code
      case 1: e.bits = uint8_t(12 + rng() % 24); break;   // more bits than there may be: the count wraps
      case 2: e.op = uint8_t(1 + rng() % 15); break;      // a link
      case 3: e.value = uint16_t(rng() % 4); break;       // short copies, a distance of 0
      case 4: e.value = uint16_t(rng()); break;           // long copies, far distances, links past the tables
      case 5: e.op = uint8_t(16 + rng() % 16); break;     // any count of extra bits
      case 6: e.op = 96; break;                           // the end of the block
      default: e.op = uint8_t(rng()), e.bits = uint8_t(rng() % 16); break;
    }
  }
}

}  // namespace xdk_zlib123
