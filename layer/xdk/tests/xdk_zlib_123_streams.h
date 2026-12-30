// Deflate streams for the tests and benchmarks of zlib 1.2.3's inflate_fast (any360/xdk/zlib_123.h): an encoder of
// whole streams (stored, fixed and dynamic blocks; codes of the block's own symbols, or random complete ones), text
// and bytes to compress, inflate_table as zlib 1.2.3 builds its tables (4-byte entries), and the guest layout of one
// call of the function.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

#include "xdk_zlib_streams.h"

namespace xdk_zlib123 {

using xdk_zlib::BitWriter;
using xdk_zlib::Codes;
using xdk_zlib::kDistExtra;
using xdk_zlib::kDists;
using xdk_zlib::kLenExtra;
using xdk_zlib::kLens;

struct Token {
  uint16_t length = 0, distance = 0;  // length 0: the literal `distance`
};

// Code lengths (at most `most`) for the symbols of non-zero weight; a lone symbol's is 1.
inline std::vector<uint32_t> HuffmanLengths(std::vector<uint64_t> weight, uint32_t most) {
  for (;;) {
    std::vector<std::pair<uint64_t, int>> heap;
    std::vector<int> parent(2 * weight.size(), -1);
    for (size_t i = 0; i < weight.size(); ++i) {
      if (weight[i]) heap.push_back({weight[i], int(i)});
    }
    std::vector<uint32_t> lengths(weight.size(), 0);
    if (heap.size() == 1) lengths[size_t(heap[0].second)] = 1;
    if (heap.size() < 2) return lengths;
    const auto after = [](const auto& a, const auto& b) { return a > b; };
    std::make_heap(heap.begin(), heap.end(), after);
    int next = int(weight.size());
    const auto pop = [&] {
      std::pop_heap(heap.begin(), heap.end(), after);
      const auto v = heap.back();
      heap.pop_back();
      return v;
    };
    while (heap.size() > 1) {
      const auto a = pop(), b = pop();
      parent[size_t(a.second)] = parent[size_t(b.second)] = next;
      heap.push_back({a.first + b.first, next++});
      std::push_heap(heap.begin(), heap.end(), after);
    }
    bool fits = true;
    for (size_t i = 0; i < weight.size(); ++i) {
      if (!weight[i]) continue;
      for (int p = int(i); parent[size_t(p)] >= 0; p = parent[size_t(p)]) ++lengths[i];
      fits = fits && lengths[i] <= most;
    }
    if (fits) return lengths;
    for (auto& w : weight) w = w ? w / 2 + 1 : 0;
  }
}

inline uint32_t LengthSymbol(uint32_t length) {
  if (length == 258) return 28;
  uint32_t s = 27;
  while (kLens[s] > length) --s;
  return s;
}
inline uint32_t DistanceSymbol(uint32_t distance) {
  uint32_t s = 29;
  while (kDists[s] > distance) --s;
  return s;
}

// The matches of `data` by a hash of three bytes, the nearest candidate of each (`reach`: the largest distance).
inline std::vector<Token> Tokens(const std::vector<uint8_t>& data, uint32_t reach = 32768) {
  std::vector<Token> tokens;
  std::vector<int64_t> head(1u << 15, -1), previous(data.size(), -1);
  const auto hash = [&](size_t i) { return ((data[i] << 10) ^ (data[i + 1] << 5) ^ data[i + 2]) & 0x7FFF; };
  const auto insert = [&](size_t i) {
    if (i + 2 < data.size()) previous[i] = head[size_t(hash(i))], head[size_t(hash(i))] = int64_t(i);
  };
  for (size_t i = 0; i < data.size();) {
    size_t best = 0, from = 0;
    if (i + 2 < data.size()) {
      int64_t at = head[size_t(hash(i))];
      for (int tries = 0; at >= 0 && tries < 16 && i - size_t(at) <= reach; ++tries, at = previous[size_t(at)]) {
        size_t n = 0;
        while (n < 258 && i + n < data.size() && data[size_t(at) + n] == data[i + n]) ++n;
        if (n > best) best = n, from = size_t(at);
      }
    }
    if (best >= 3) {
      tokens.push_back({uint16_t(best), uint16_t(i - from)});
      for (size_t k = 0; k < best; ++k) insert(i + k);
      i += best;
    } else {
      tokens.push_back({0, data[i]});
      insert(i++);
    }
  }
  return tokens;
}

// Random symbols: lengths and distances of every size as long as the output so far holds them.
inline std::vector<Token> RandomTokens(std::mt19937& rng, size_t count, uint32_t literal_share, uint32_t reach = 32768) {
  std::vector<Token> tokens;
  size_t size = 0;
  for (size_t i = 0; i < count; ++i) {
    if (size == 0 || rng() % 100 < literal_share) {
      tokens.push_back({0, uint16_t(rng() % 256)});
      ++size;
      continue;
    }
    const uint32_t ls = rng() % 29;
    const uint32_t length = kLens[ls] + (kLenExtra[ls] ? rng() % (1u << kLenExtra[ls]) : 0);
    const uint32_t most = uint32_t(std::min<size_t>(size, std::min(reach, 32768u)));
    uint32_t ds = rng() % 30;
    while (kDists[ds] > most) ds = rng() % 30;
    const uint32_t distance = std::min(most, kDists[ds] + (kDistExtra[ds] ? rng() % (1u << kDistExtra[ds]) : 0));
    tokens.push_back({uint16_t(std::min(length, 258u)), uint16_t(distance)});
    size += std::min(length, 258u);
  }
  return tokens;
}

inline std::vector<uint8_t> Expand(const std::vector<Token>& tokens) {
  std::vector<uint8_t> out;
  for (const Token& t : tokens) {
    if (!t.length) out.push_back(uint8_t(t.distance));
    for (uint32_t i = 0; i < t.length; ++i) out.push_back(out[out.size() - t.distance]);
  }
  return out;
}

enum class Blocks { kDynamic, kFixed, kStored, kRandomCodes, kMixed };

// `tokens` as a deflate stream, in blocks of `block` tokens; `zlib`: with its header and Adler-32.
inline std::vector<uint8_t> Deflate(const std::vector<Token>& tokens, std::mt19937& rng, Blocks kind, size_t block = 16384,
                                    bool zlib = true) {
  const std::vector<uint8_t> plain = Expand(tokens);
  BitWriter w;
  if (zlib) w.Put(0x78, 8), w.Put(0x9C, 8);
  size_t at = 0, position = 0;
  do {
    const size_t end = std::min(tokens.size(), at + block);
    const bool final_block = end == tokens.size();
    Blocks k = kind;
    if (k == Blocks::kMixed) k = Blocks(rng() % 4);
    size_t bytes = 0;
    for (size_t i = at; i < end; ++i) bytes += tokens[i].length ? tokens[i].length : 1;
    if (k == Blocks::kStored) {
      for (size_t left = bytes, first = 1; first || left; first = 0) {
        const uint32_t part = uint32_t(std::min<size_t>(left, 65535));
        left -= part;
        w.Put(final_block && !left, 1), w.Put(0, 2);
        if (w.count) w.Put(0, 8 - w.count);
        w.Put(part, 16), w.Put(part ^ 0xFFFF, 16);
        for (uint32_t i = 0; i < part; ++i) w.Put(plain[position + i], 8);
        position += part;
      }
      at = end;
      continue;
    }
    std::vector<uint32_t> ll, dl;
    w.Put(final_block, 1);
    if (k == Blocks::kFixed) {
      w.Put(1, 2);
      ll.assign(288, 8);
      for (uint32_t i = 144; i < 256; ++i) ll[i] = 9;
      for (uint32_t i = 256; i < 280; ++i) ll[i] = 7;
      dl.assign(30, 5);
    } else {
      w.Put(2, 2);
      std::vector<uint64_t> lw(286, 0), dw(30, 0);
      if (k == Blocks::kRandomCodes) {
        const uint32_t spread = 1 + rng() % 14;
        for (auto& v : lw) v = 1 + (rng() >> (32 - spread));
        for (auto& v : dw) v = 1 + (rng() >> (32 - spread));
      } else {
        lw[256] = 1;
        for (size_t i = at; i < end; ++i) {
          if (tokens[i].length) {
            ++lw[257 + LengthSymbol(tokens[i].length)], ++dw[DistanceSymbol(tokens[i].distance)];
          } else {
            ++lw[tokens[i].distance];
          }
        }
        if (std::count(lw.begin(), lw.end(), 0u) == 285) lw[0] = 1;
      }
      ll = HuffmanLengths(lw, 15), dl = HuffmanLengths(dw, 15);
      // The code lengths' own code: 4 bits for each of 0 to 15.
      static constexpr uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      w.Put(286 - 257, 5), w.Put(30 - 1, 5), w.Put(19 - 4, 4);
      std::vector<uint32_t> cl(19, 4);
      cl[16] = cl[17] = cl[18] = 0;
      for (uint8_t s : kOrder) w.Put(cl[s], 3);
      const auto codes = Codes(cl);
      for (uint32_t l : ll) w.Put(codes[l], 4);
      for (uint32_t l : dl) w.Put(codes[l], 4);
    }
    const auto lc = Codes(ll), dc = Codes(dl);
    for (size_t i = at; i < end; ++i) {
      const Token& t = tokens[i];
      if (!t.length) {
        w.Put(lc[t.distance], ll[t.distance]);
        continue;
      }
      const uint32_t ls = LengthSymbol(t.length), ds = DistanceSymbol(t.distance);
      w.Put(lc[257 + ls], ll[257 + ls]);
      if (kLenExtra[ls]) w.Put(t.length - kLens[ls], kLenExtra[ls]);
      w.Put(dc[ds], dl[ds]);
      if (kDistExtra[ds]) w.Put(t.distance - kDists[ds], kDistExtra[ds]);
    }
    w.Put(lc[256], ll[256]);
    at = end, position += bytes;
  } while (at < tokens.size());
  w.Flush();
  if (zlib) {
    uint32_t a = 1, b = 0;
    for (uint8_t v : plain) a = (a + v) % 65521, b = (b + a) % 65521;
    for (uint32_t v : {b >> 8, b & 255, a >> 8, a & 255}) w.bytes.push_back(uint8_t(v));
  }
  return w.bytes;
}

// Text-like bytes: words of a small vocabulary, numbers and punctuation.
inline std::vector<uint8_t> Text(std::mt19937& rng, size_t size) {
  std::vector<std::vector<uint8_t>> words(300);
  for (auto& word : words) {
    for (uint32_t i = 0, n = 2 + rng() % 9; i < n; ++i) word.push_back(uint8_t('a' + std::min(rng() % 26, rng() % 26)));
  }
  std::vector<uint8_t> out;
  while (out.size() < size) {
    if (rng() % 8 == 0) {
      for (uint32_t i = 0, n = 1 + rng() % 5; i < n; ++i) out.push_back(uint8_t('0' + rng() % 10));
    } else {
      const auto& word = words[std::min(rng() % 300, rng() % 300)];
      out.insert(out.end(), word.begin(), word.end());
    }
    out.push_back(uint8_t(" ,.=\n <>\""[rng() % 9]));
  }
  out.resize(size);
  return out;
}

struct Code {
  uint8_t op = 0, bits = 0;
  uint16_t value = 0;
};

// An altered form of zlib 1.2.3's inflate_table (inftrees.c, Copyright (C) 1995-2005 Mark Adler, zlib licence), not the
// original software, for the literal/length and distance codes: `bits` in and out, the entries appended to `table`. 0: done; 1: an incomplete code; -1: an over-subscribed one.
inline int InflateTable(bool distances, const std::vector<uint32_t>& lens, std::vector<Code>& table, uint32_t& bits) {
  uint32_t count[16] = {}, offs[16] = {};
  for (uint32_t l : lens) count[l]++;
  uint32_t root = bits, most = 15, least = 1;
  while (most >= 1 && !count[most]) --most;
  root = std::min(root, most);
  if (most == 0) {
    table.push_back({64, 1, 0}), table.push_back({64, 1, 0});
    bits = 1;
    return 0;
  }
  while (least <= 15 && !count[least]) ++least;
  root = std::max(root, least);
  int left = 1;
  for (uint32_t l = 1; l <= 15; ++l) {
    left = left * 2 - int(count[l]);
    if (left < 0) return -1;
  }
  if (left > 0 && (!distances || most != 1)) return 1;
  for (uint32_t l = 1; l < 15; ++l) offs[l + 1] = offs[l] + count[l];
  std::vector<uint16_t> work(lens.size());
  for (uint32_t s = 0; s < lens.size(); ++s) {
    if (lens[s]) work[offs[lens[s]]++] = uint16_t(s);
  }
  uint32_t huff = 0, sym = 0, len = least, curr = root, drop = 0, low = ~0u, used = 1u << root;
  const uint32_t mask = used - 1;
  size_t next = table.size();
  const size_t first = next;
  table.resize(next + used);
  Code here;
  for (;;) {
    here.bits = uint8_t(len - drop);
    if (!distances && work[sym] < 256) {
      here.op = 0, here.value = work[sym];
    } else if (!distances && work[sym] == 256) {
      here.op = 96, here.value = 0;
    } else {
      const uint32_t s = distances ? work[sym] : work[sym] - 257u;
      const bool bad = s >= (distances ? 30u : 29u);
      here.op = uint8_t(bad ? 64 : 16 + (distances ? kDistExtra[s] : kLenExtra[s]));
      here.value = uint16_t(bad ? 0 : distances ? kDists[s] : kLens[s]);
    }
    uint32_t incr = 1u << (len - drop), fill = 1u << curr;
    const uint32_t size = fill;
    do {
      fill -= incr;
      table[next + (huff >> drop) + fill] = here;
    } while (fill);
    incr = 1u << (len - 1);
    while (huff & incr) incr >>= 1;
    huff = incr ? (huff & (incr - 1)) + incr : 0;
    ++sym;
    if (--count[len] == 0) {
      if (len == most) break;
      len = lens[work[sym]];
    }
    if (len > root && (huff & mask) != low) {
      if (!drop) drop = root;
      next += size;
      curr = len - drop;
      left = 1 << curr;
      while (curr + drop < most) {
        left -= int(count[curr + drop]);
        if (left <= 0) break;
        ++curr, left <<= 1;
      }
      used += 1u << curr;
      table.resize(first + used);
      low = huff & mask;
      table[first + low] = {uint8_t(curr), uint8_t(root), uint16_t(next - first)};
    }
  }
  // An incomplete distance code of one symbol: the other half is invalid.
  here = {64, uint8_t(len - drop), 0};
  while (huff) {
    if (drop && (huff & mask) != low) drop = 0, len = root, next = first, here.bits = uint8_t(len);
    table[next + (huff >> drop)] = here;
    uint32_t incr = 1u << (len - 1);
    while (huff & incr) incr >>= 1;
    huff = incr ? (huff & (incr - 1)) + incr : 0;
  }
  bits = root;
  return 0;
}

}  // namespace xdk_zlib123
