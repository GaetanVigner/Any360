// The Lionhead engine's two Huffman-coded block image decoders (huffman_image.h) as their PowerPC code does them, one
// guest load and store at a time: the tables resized, the weights read, each tree built through the engine's heap in
// guest memory with the builder's node local on the guest's stack, the codes given recursively, every symbol decoded
// by walking the guest's nodes a bit at a time. The model the unit tests compare the native with. Written for clarity,
// not speed.
//
// `Source` gives the bits: GuestBits reads the stream as the title's reader does; a test's source may make them up
// instead (a random walk down each tree), which writes a valid stream as the model decodes it.
// The vectors must already be large enough (the native's conditions): the model does not grow them.
#pragma once

#include <cstdint>

#include "huffman_image.h"

namespace any360::engines::lionhead::reference {

using namespace huffman;

// The title's bit reader: the word holding the next bit (and the one after when the read crosses into it).
struct GuestBits {
  const Memory* m;
  uint32_t stream, pos = 0;
  uint32_t Read(uint32_t n) {
    const uint32_t s = pos & 31, at = stream + uint32_t(int32_t(pos) >> 5) * 4, mask = (1u << n) - 1;
    const uint32_t v = s + n <= 32 ? Load32(*m, at) >> s : (Load32(*m, at + 4) << (32 - s)) | (Load32(*m, at) >> s);
    pos += n;
    return v & mask;
  }
  uint32_t Bit() {
    const uint32_t v = (Load32(*m, stream + uint32_t(int32_t(pos) >> 5) * 4) >> (pos & 31)) & 1;
    ++pos;
    return v;
  }
};

// sub_82B8BA70's work: n entries {i, 0}, the vector cut to n when longer.
inline void Resize(const Memory& m, uint32_t t, uint32_t n) {
  const uint32_t begin = Load32(m, t + 4), end = Load32(m, t + 8);
  if (uint32_t(int32_t(end - begin) >> 4) > n && begin + 16 * n != end) Store32(m, t + 8, begin + 16 * n);
  for (uint32_t i = 0; i < n; ++i) {
    Store32(m, Load32(m, t + 4) + 16 * i, i);
    Store32(m, Load32(m, t + 4) + 16 * i + 4, 0);
  }
}
inline uint32_t Size(const Memory& m, uint32_t t) { return uint32_t(int32_t(Load32(m, t + 8) - Load32(m, t + 4)) >> 4); }
template <class Source>
void Weights(const Memory& m, Source& src, uint32_t t) {
  for (uint32_t i = 0; i < Size(m, t); ++i) Store32(m, Load32(m, t + 4) + 16 * i + 4, Weight(src.Read(8)));
}

// sub_82B8F7B8: a node pushed at the vector's end (it has room).
inline void PushNode(const Memory& m, uint32_t vec, uint32_t node) {
  const uint32_t end = Load32(m, vec + 8);
  if (end != 0) {
    for (uint32_t k = 0; k < 12; k += 4) Store32(m, end + k, Load32(m, node + k));
  }
  Store32(m, vec + 8, end + 12);
}
inline uint32_t NodeWeight(const Memory& m, uint32_t global, uint32_t h, uint32_t i) {
  return Load32(m, Load32(m, Load32(m, global) + 0x14) + 12 * Load16(m, Load32(m, h + 4) + 2 * i) + 4);
}
inline void Swap(const Memory& m, uint32_t h, uint32_t i, uint32_t j) {
  const uint32_t b = Load32(m, h + 4), x = Load16(m, b + 2 * i), y = Load16(m, b + 2 * j);
  Store16(m, b + 2 * i, y);
  Store16(m, b + 2 * j, x);
}
// sub_82B8F860: a node's index pushed and sifted up (ties move up).
inline void PushHeap(const Memory& m, uint32_t global, uint32_t h, uint32_t value) {
  const uint32_t end = Load32(m, h + 8);
  if (end != 0) Store16(m, end, Load16(m, value));
  Store32(m, h + 8, end + 2);
  const int32_t size = int32_t(Load32(m, h + 8) - Load32(m, h + 4)) >> 1;
  if (size == 1) return;
  for (uint32_t i = uint32_t(size - 1); i != 0;) {
    const uint32_t p = (i - 1) >> 1;
    if (NodeWeight(m, global, h, p) < NodeWeight(m, global, h, i)) return;
    Swap(m, h, i, p);
    i = p;
  }
}
// sub_82B8F9F8: the top popped into `out`, the last moved to the top and sifted down.
inline void PopHeap(const Memory& m, uint32_t global, uint32_t h, uint32_t out) {
  const uint32_t begin = Load32(m, h + 4), end = Load32(m, h + 8);
  const uint32_t size = uint32_t(int32_t(end - begin) >> 1);
  Store16(m, out, Load16(m, begin));
  Store16(m, begin, Load16(m, begin + 2 * size - 2));
  if (((end - begin) & ~1u) != 0) Store32(m, h + 8, end - 2);
  if (((Load32(m, h + 8) - begin) & ~1u) == 0) return;
  uint32_t i = 0;
  while (true) {
    const uint32_t c1 = 2 * i + 1, c2 = c1 + 1;
    const uint32_t n = uint32_t(int32_t(Load32(m, h + 8) - Load32(m, h + 4)) >> 1);
    if (c2 < n) {
      if (NodeWeight(m, global, h, i) < NodeWeight(m, global, h, c1) &&
          NodeWeight(m, global, h, i) < NodeWeight(m, global, h, c2)) {
        return;
      }
      const uint32_t c = NodeWeight(m, global, h, c2) < NodeWeight(m, global, h, c1) ? c2 : c1;
      Swap(m, h, i, c);
      i = c;
    } else {
      if (c1 < n && !(NodeWeight(m, global, h, i) < NodeWeight(m, global, h, c1))) Swap(m, h, i, c1);
      return;
    }
  }
}
// sub_82B8BB60: each leaf's code and length (the bit of a length 32-63 mod 64 lost, as slw loses it).
inline void Codes(const Memory& m, uint32_t t, uint32_t node, uint32_t code, uint32_t depth) {
  uint32_t p = Load32(m, t + 0x14) + 12 * node;
  while (Load8(m, p) == 0) {
    Codes(m, t, Load16(m, p + 8), code, depth + 1);
    code |= CodeBit(depth);
    ++depth;
    p = Load32(m, t + 0x14) + 12 * Load16(m, p + 10);
  }
  const uint32_t e = Load32(m, t + 4) + 16 * Load16(m, p + 8);
  Store32(m, e + 8, code);
  Store32(m, e + 12, depth);
}
// sub_82B8BC08: the tree, its frame at `frame` (its r1).
inline void BuildTree(const Memory& m, uint32_t global, uint32_t t, uint32_t h, uint32_t frame) {
  const uint32_t vec = t + 0x10, local = frame + kNodeLocal;
  const uint32_t nb = Load32(m, t + 0x14), ne = Load32(m, t + 0x18);
  if (int32_t(ne - nb) / 12 != 0 && nb != ne) Store32(m, t + 0x18, nb);
  for (uint32_t i = 0; i < Size(m, t); i = (i + 1) & 0xFFFF) {
    Store16(m, frame + 96, i);
    Store8(m, local, 1);
    Store32(m, frame + 92, Load32(m, Load32(m, t + 4) + 16 * i + 4));
    PushNode(m, vec, local);
  }
  Store32(m, global, t);
  const uint32_t hb = Load32(m, h + 4), he = Load32(m, h + 8);
  if ((int32_t(he - hb) >> 1) != 0 && hb != he) Store32(m, h + 8, hb);
  for (uint32_t i = 0; i < uint32_t(int32_t(Load32(m, t + 0x18) - Load32(m, t + 0x14)) / 12); i = (i + 1) & 0xFFFF) {
    Store16(m, frame + 80, i);
    PushHeap(m, global, h, frame + 80);
  }
  while (uint32_t(int32_t(Load32(m, h + 8) - Load32(m, h + 4)) >> 1) > 1) {
    PopHeap(m, global, h, frame + 82);
    const uint32_t a = Load16(m, frame + 82);
    PopHeap(m, global, h, frame + 84);
    const uint32_t b = Load16(m, frame + 84);
    const uint32_t nodes = Load32(m, t + 0x14);
    Store16(m, frame + 96, a);
    Store16(m, frame + 98, b);
    Store8(m, local, 0);
    Store32(m, frame + 92, Load32(m, nodes + 12 * b + 4) + Load32(m, nodes + 12 * a + 4));
    const uint32_t index = uint32_t(int32_t(Load32(m, t + 0x18) - Load32(m, t + 0x14)) / 12);
    PushNode(m, vec, local);
    Store16(m, frame + 80, index);
    PushHeap(m, global, h, frame + 80);
  }
  PopHeap(m, global, h, frame + 84);
  const uint32_t root = Load16(m, frame + 84);
  Store16(m, t + 0x20, root);
  Codes(m, t, root, 0, 0);
}
// A symbol: the walk from the root, then the entry's index word.
template <class Source>
uint32_t Decode(const Memory& m, Source& src, uint32_t t) {
  if constexpr (requires { src.Decoded(); }) src.Decoded();
  const uint32_t nodes = Load32(m, t + 0x14);
  uint32_t p = nodes + 12 * Load16(m, t + 0x20);
  while (Load8(m, p) == 0) p = nodes + 12 * Load16(m, p + 8 + 2 * src.Bit());
  return Load32(m, Load32(m, t + 4) + 16 * Load16(m, p + 8));
}

// sub_82B8C1C8.
template <class Source>
void HuffmanDxt1Image(const Memory& m, const HuffmanImageBuild& build, uint32_t r1, Source& src, uint32_t r4,
                      uint32_t r7, uint32_t r8, uint32_t r9, uint32_t r10) {
  const uint32_t frame = r1 - kDxt1Frame, tree_frame = frame - kTreeFrame;
  const uint32_t t256 = r9, t122 = r10, t62 = Load32(m, r1 + 0x54), heap = Load32(m, r1 + 0x5C);
  const uint32_t width = src.Read(16), height = src.Read(16);
  Resize(m, t256, 256);
  Resize(m, t122, 122);
  Resize(m, t62, 62);
  for (uint32_t i = 0; i < 256; ++i) Store32(m, Load32(m, t256 + 4) + 16 * i + 4, Weight(src.Read(8)));
  Weights(m, src, t62);
  Weights(m, src, t122);
  BuildTree(m, build.heap_table, t256, heap, tree_frame);
  BuildTree(m, build.heap_table, t122, heap, tree_frame);
  BuildTree(m, build.heap_table, t62, heap, tree_frame);
  const int32_t rows = int32_t(height >> 2), columns = int32_t(width >> 2);
  for (int32_t y = 0; y < rows; ++y) {
    for (int32_t x = 0; x < columns; ++x) {
      const uint32_t out = r4 + uint32_t(x) * r7 + uint32_t(y) * r8;
      const uint32_t kind = build.block_kinds + 12 * Decode(m, src, t62);
      const int32_t type = int32_t(Load32(m, kind));
      if (type == 4) {
        Store16(m, out, src.Read(16));
        Store16(m, out + 2, src.Read(16));
      } else {
        const uint32_t from =
            (Load32(m, kind + 4) + uint32_t(x)) * r7 + (Load32(m, kind + 8) + uint32_t(y)) * r8 + r4;
        uint32_t c0 = Load16(m, from), c1 = Load16(m, from + 2);
        if (type == 1 || type == 3) {
          const uint32_t d = build.colour_deltas + 12 * Decode(m, src, t122);
          c0 = MoveColour(c0, int32_t(Load32(m, d)), int32_t(Load32(m, d + 4)), int32_t(Load32(m, d + 8)));
        }
        if (type == 2 || type == 3) {
          const uint32_t d = build.colour_deltas + 12 * Decode(m, src, t122);
          c1 = MoveColour(c1, int32_t(Load32(m, d)), int32_t(Load32(m, d + 4)), int32_t(Load32(m, d + 8)));
        }
        if (c0 < c1) std::swap(c0, c1);
        Store16(m, out, c0);
        Store16(m, out + 2, c1);
      }
      if (Load16(m, out) == Load16(m, out + 2)) {
        for (uint32_t k = 4; k < 8; ++k) Store8(m, out + k, 0);
      } else {
        for (uint32_t k = 0; k < 4; ++k) Store8(m, frame + 80 + k, Decode(m, src, t256));
        const uint32_t s0 = Load8(m, frame + 80), s1 = Load8(m, frame + 81), s2 = Load8(m, frame + 82),
                       s3 = Load8(m, frame + 83);
        Store8(m, out + 5, (s1 << 4) | (s0 & 0x0F));
        Store8(m, out + 4, (s1 & 0xF0) | (s0 >> 4));
        Store8(m, out + 7, (s3 << 4) | (s2 & 0x0F));
        Store8(m, out + 6, (s3 & 0xF0) | (s2 >> 4));
      }
    }
  }
}

// sub_82B8D010 (its level tables made: the guard byte set).
template <class Source>
void HuffmanAlphaImage(const Memory& m, const HuffmanImageBuild& build, uint32_t r1, Source& src, uint32_t r4,
                       uint32_t r5, uint32_t r6, uint32_t r7, uint32_t r8, uint32_t r9) {
  const uint32_t frame = r1 - kAlphaFrame, tree_frame = frame - kTreeFrame;
  Store32(m, r1 + 36, r5);
  Store32(m, r1 + 68, r9);
  Store32(m, r1 + 28, r4);
  src.Read(16);
  src.Read(16);
  const uint32_t short_values = src.Read(4);
  src.Read(8);
  const int32_t columns = int32_t(r6) >> 2, rows = int32_t(r7) >> 2;
  const uint32_t ta = build.alpha_tables, tb = ta + kTableBytes, tc = ta + 2 * kTableBytes;
  Resize(m, ta, 64);
  Resize(m, tb, 32);
  Resize(m, tc, 64);
  Weights(m, src, ta);
  Weights(m, src, tb);
  Weights(m, src, tc);
  const uint32_t t32 = Load32(m, r1 + 0x64), heap = Load32(m, r1 + 0x6C);
  BuildTree(m, build.heap_table, ta, heap, tree_frame);
  BuildTree(m, build.heap_table, tb, heap, tree_frame);
  BuildTree(m, build.heap_table, tc, heap, tree_frame);
  Resize(m, t32, 32);
  Weights(m, src, t32);
  BuildTree(m, build.heap_table, t32, heap, tree_frame);
  const int32_t format = int32_t(Load32(m, r1 + 36));
  int32_t run = 0, mode = -1;
  uint32_t value = 0;
  for (int32_t by = 0; by < rows; ++by) {
    for (int32_t bx = 0; bx < columns; ++bx) {
      if (run <= 0) {
        const uint32_t v = Decode(m, src, t32), k = v & 7;
        mode = int32_t(v) >> 3;
        const uint32_t extra = k ? src.Read(k) : 0;
        value = 0;
        run = int32_t((1u << k) + extra);
        if (mode == 2) {
          if (short_values == 1) {
            const uint32_t u = src.Read(4);
            value = format == 1 ? (u | (u << 4)) & 0xFF : Load8(m, build.small_levels + u);
          } else {
            const uint32_t u = src.Read(8);
            value = format == 1 ? Load8(m, build.nibble_levels + u) : u;
          }
        }
      }
      const uint32_t block = uint32_t(by) * r9 + uint32_t(bx) * r8;
      const uint32_t out = r4 + block, texels = r4 + (block << 2);
      const auto fill_texels = [&](uint32_t v) {
        for (uint32_t j = 0; j < 4; ++j) {
          for (uint32_t c = 0; c < 4; ++c) Store8(m, texels + j * r9 + c * r8, v);
        }
      };
      if (mode == 0 || mode == 1) {
        const uint32_t v = mode ? 255 : 0;
        if (format > 2) {
          fill_texels(v);
        } else {
          for (uint32_t k = 0; k < 8; ++k) Store8(m, out + k, v);
        }
      } else if (mode == 2) {
        if (format == 1) {
          for (uint32_t k = 0; k < 8; ++k) Store8(m, out + k, value);
        } else if (format == 2) {
          Store8(m, out, value);
          Store8(m, out + 1, value);
          for (uint32_t k = 2; k < 7; ++k) Store8(m, out + k, 0);
        } else {
          fill_texels(value);
        }
      } else {
        const int32_t a = int32_t(Decode(m, src, ta)), d = int32_t(Decode(m, src, tb));
        const int32_t hi = int32_t(Load8(m, build.alpha_levels + uint32_t(Clamp(a + d, 63))));
        const int32_t lo = int32_t(Load8(m, build.alpha_levels + uint32_t(Clamp(a - d, 63))));
        uint32_t index[4][4];
        for (uint32_t j = 0; j < 4; ++j) {
          const uint32_t s1 = Decode(m, src, tc), s2 = Decode(m, src, tc);
          index[j][0] = s1 & 7, index[j][1] = uint32_t(int32_t(s1) >> 3), index[j][2] = s2 & 7,
          index[j][3] = uint32_t(int32_t(s2) >> 3);
        }
        if (format == 1) {
          for (uint32_t j = 0; j < 4; ++j) {
            const auto nib = [&](uint32_t c) { return Load8(m, build.nibble_levels + Level(index[j][c], hi, lo)); };
            Store8(m, out + 2 * j, nib(0));
            Store8(m, out + 2 * j, (nib(1) << 4) | nib(0));
            Store8(m, out + 2 * j + 1, nib(2));
            Store8(m, out + 2 * j + 1, (nib(3) << 4) | nib(2));
          }
        } else if (format == 2) {
          Store8(m, out, uint32_t(hi));
          Store8(m, out + 1, uint32_t(lo));
          for (uint32_t k = 2; k < 8; ++k) Store8(m, out + k, 0);
          uint32_t bit = 0;
          for (uint32_t j = 0; j < 4; ++j) {
            for (uint32_t c = 0; c < 4; ++c) {
              for (uint32_t b = 0; b < 3; ++b, ++bit) {
                const uint32_t at = out + 2 + (bit >> 3);
                Store8(m, at, Load8(m, at) | (((index[j][c] >> b) & 1) << (bit & 7)));
              }
            }
          }
          for (uint32_t k = 0; k < 8; k += 2) {
            const uint32_t x = Load8(m, out + k), y = Load8(m, out + k + 1);
            Store8(m, out + k + 1, x);
            Store8(m, out + k, y);
          }
        } else {
          for (uint32_t j = 0; j < 4; ++j) {
            for (uint32_t c = 0; c < 4; ++c) Store8(m, texels + j * r9 + c * r8, Level(index[j][c], hi, lo));
          }
        }
      }
      --run;
    }
  }
}

}  // namespace any360::engines::lionhead::reference
