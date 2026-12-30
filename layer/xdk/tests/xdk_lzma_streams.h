// LZMA streams for the tests of any360/xdk/lzma.h: the format's range encoder and its symbols, written from the LZMA
// specification, so that a test chooses each symbol; and a greedy encoder of real bytes for the benchmark. `out` is
// what follows the five property bytes: a byte 0, the first four bytes of code, the rest.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "any360/xdk/lzma.h"

namespace xdk_lzma {
namespace lz = any360::xdk::lzma;

class Encoder {
 public:
  Encoder(uint32_t lc, uint32_t lp, uint32_t pb)
      : lc_(lc), lp_mask_((1u << lp) - 1), pb_mask_((1u << pb) - 1), probs_(lz::Probs(lc, lp), 1024) {}

  std::vector<uint8_t> data, out;
  uint64_t bits = 0;  // the bits a decoder takes one by one

  void Literal(uint8_t byte) {
    Bit(IsMatch(), 0);
    const uint32_t n = uint32_t(data.size()), before = n ? data[n - 1] : 0;
    const uint32_t table = lz::kLiteral + lz::kLiteralSize * (((n & lp_mask_) << lc_) + (before >> (8 - lc_)));
    uint32_t m = 1;
    if (state_ < lz::kLiteralStates) {
      for (int i = 7; i >= 0; --i) Step(table, m, byte >> i & 1);
    } else {
      uint32_t match = data[n - reps[0]], offset = 0x100;
      for (int i = 7; i >= 0; --i) {
        match <<= 1;
        const uint32_t with = match & offset, bit = byte >> i & 1;
        Bit(table + offset + with + m, bit);
        m = 2 * m + bit;
        offset = bit ? with : offset & ~with;
      }
    }
    state_ = lz::kLiteralNext[state_];
    data.push_back(byte);
  }
  // `distance` from 1; 0 the end marker.
  void Match(uint32_t distance, uint32_t length) {
    Bit(IsMatch(), 1);
    Bit(lz::kIsRep + state_, 0);
    Length(lz::kLenCoder, length);
    Distance(distance - 1, length - 2);
    if (!distance) return;
    reps[3] = reps[2], reps[2] = reps[1], reps[1] = reps[0], reps[0] = distance;
    state_ = state_ < lz::kLiteralStates ? 7 : 10;
    Copy(length);
  }
  void Marker() { Match(0, 2); }
  void Repeat(uint32_t which, uint32_t length) {
    Bit(IsMatch(), 1);
    Bit(lz::kIsRep + state_, 1);
    Bit(lz::kIsRepG0 + state_, which != 0);
    if (!which) {
      Bit(lz::kIsRep0Long + 16 * state_ + PosState(), 1);
    } else {
      Bit(lz::kIsRepG1 + state_, which > 1);
      if (which > 1) Bit(lz::kIsRepG2 + state_, which > 2);
      const uint32_t distance = reps[which];
      for (uint32_t i = which; i; --i) reps[i] = reps[i - 1];
      reps[0] = distance;
    }
    Length(lz::kRepLenCoder, length);
    state_ = state_ < lz::kLiteralStates ? 8 : 11;
    Copy(length);
  }
  void ShortRepeat() {
    Bit(IsMatch(), 1);
    Bit(lz::kIsRep + state_, 1);
    Bit(lz::kIsRepG0 + state_, 0);
    Bit(lz::kIsRep0Long + 16 * state_ + PosState(), 0);
    state_ = state_ < lz::kLiteralStates ? 9 : 11;
    Copy(1);
  }
  void Finish() {
    for (int i = 0; i < 5; ++i) Shift();
  }
  uint32_t reps[4] = {1, 1, 1, 1};

 private:
  uint32_t PosState() const { return uint32_t(data.size()) & pb_mask_; }
  uint32_t IsMatch() const { return 16 * state_ + PosState(); }
  void Copy(uint32_t length) {
    for (uint32_t i = 0; i < length; ++i) data.push_back(data[data.size() - reps[0]]);
  }
  void Shift() {
    if (uint32_t(low_) < 0xFF000000u || low_ >> 32) {
      for (uint8_t held = cache_; pending_; --pending_, held = 0xFF) out.push_back(uint8_t(held + (low_ >> 32)));
      cache_ = uint8_t(low_ >> 24);
    }
    ++pending_;
    low_ = uint64_t(uint32_t(low_) << 8);
  }
  void Bit(uint32_t index, uint32_t bit) {
    ++bits;
    uint16_t& p = probs_[index];
    const uint32_t bound = (range_ >> 11) * p;
    if (bit) low_ += bound, range_ -= bound, p = uint16_t(p - (p >> 5));
    else range_ = bound, p = uint16_t(p + ((2048 - p) >> 5));
    while (range_ < 1u << 24) range_ <<= 8, Shift();
  }
  void Step(uint32_t table, uint32_t& m, uint32_t bit) { Bit(table + m, bit), m = 2 * m + bit; }
  void Tree(uint32_t table, uint32_t value, int count) {
    uint32_t m = 1;
    for (int i = count - 1; i >= 0; --i) Step(table, m, value >> i & 1);
  }
  void Length(uint32_t coder, uint32_t length) {
    length -= 2;
    Bit(coder, length >= 8);
    if (length < 8) return Tree(coder + 2 + 8 * PosState(), length, 3);
    Bit(coder + 1, length >= 16);
    if (length < 16) return Tree(coder + lz::kLenMid + 8 * PosState(), length - 8, 3);
    Tree(coder + lz::kLenHigh, length - 16, 8);
  }
  void Distance(uint32_t distance, uint32_t length) {
    uint32_t slot = distance;
    if (distance >= 4) {
      const uint32_t top = 31 - uint32_t(__builtin_clz(distance));
      slot = 2 * top + (distance >> (top - 1) & 1);
    }
    Tree(lz::kPosSlot + 64 * (length < 4 ? length : 3), slot, 6);
    if (slot < 4) return;
    const uint32_t count = (slot >> 1) - 1, base = (2 | (slot & 1)) << count, rest = distance - base;
    uint32_t m = 1;
    if (slot < 14) {
      for (uint32_t i = 0; i < count; ++i) Step(lz::kSpecPos + base - slot - 1, m, rest >> i & 1);
      return;
    }
    for (uint32_t i = count; i-- > 4;) {
      ++bits;
      range_ >>= 1;
      if (rest >> i & 1) low_ += range_;
      while (range_ < 1u << 24) range_ <<= 8, Shift();
    }
    for (uint32_t i = 0; i < 4; ++i) Step(lz::kAlign, m, rest >> i & 1);
  }

  uint32_t lc_, lp_mask_, pb_mask_, state_ = 0, range_ = 0xFFFFFFFF;
  uint64_t low_ = 0, pending_ = 1;
  uint8_t cache_ = 0;
  std::vector<uint16_t> probs_;
};

// Real bytes, each match the longest of the last positions with the same three bytes, a repeat when it is as long.
inline void Encode(Encoder& e, const std::vector<uint8_t>& bytes) {
  const uint32_t size = uint32_t(bytes.size());
  std::vector<uint32_t> head(1 << 16, ~0u), next(size, ~0u);
  const auto hash = [&](uint32_t at) {
    return (bytes[at] * 506832829u ^ bytes[at + 1] * 2654435761u ^ bytes[at + 2] * 3266489917u) >> 16;
  };
  const auto same = [&](uint32_t at, uint32_t distance) {
    uint32_t n = 0;
    while (distance <= at && n < 273 && at + n < size && bytes[at + n] == bytes[at + n - distance]) ++n;
    return n;
  };
  for (uint32_t at = 0; at < size;) {
    uint32_t best = 0, distance = 0, repeat = 0, which = 0;
    for (uint32_t i = 0; i < 4 && at; ++i)
      if (const uint32_t n = same(at, e.reps[i]); n > repeat) repeat = n, which = i;
    if (at + 2 < size) {
      uint32_t from = head[hash(at)];
      for (int tries = 0; from != ~0u && tries < 32; ++tries, from = next[from])
        if (const uint32_t n = same(at, at - from); n > best) best = n, distance = at - from;
    }
    uint32_t taken = 1;
    if (repeat >= 2 && repeat + 1 >= best) e.Repeat(which, taken = repeat);
    else if (best >= 3) e.Match(distance, taken = best);
    else if (at && repeat == 1 && !which) e.ShortRepeat();
    else e.Literal(bytes[at]);
    for (uint32_t end = at + taken; at < end; ++at)
      if (at + 2 < size) next[at] = head[hash(at)], head[hash(at)] = at;
  }
  e.Finish();
}

}  // namespace xdk_lzma
