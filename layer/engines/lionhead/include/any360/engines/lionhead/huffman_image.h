// Lionhead engine (2008 build): the streaming decoder's two Huffman-coded 4x4-block image decoders, native.
//
// Both read a bit stream (32-bit big-endian words, bits taken from the low end of each word), set up Huffman tables
// whose symbols' weights come from the stream (one byte a symbol: (v & 15) << (v >> 4)), build each table's tree with
// the engine's own heap (ties broken its way: a different heap gives another tree), give every symbol its code, then
// decode the image block by block. The natives decode a symbol through an 8-bit lookup table, walking the tree a
// bit at a time past 8 bits.
//
// HuffmanDxt1Image (the colour decoder): r3 the stream, r4 the destination's first block, r7 and r8 the bytes from one
// block to the next across and down, r9 and r10 the 256- and 122-symbol tables (index bytes, colour deltas), the
// 62-symbol table (block kinds) and the heap at r1 + 0x54 and r1 + 0x5C. The stream gives the width and the height
// (16 bits each), then each block's kind: two 565 colours read raw, or a block already written (at a kind's offset
// in blocks) copied, each colour optionally moved by a delta and the pair ordered as DXT1's four-colour mode wants,
// then its four index bytes (none when the colours are equal).
//
// HuffmanAlphaImage (the alpha decoder): r3 the stream, r4 the destination, r5 the format (1: four bits a texel,
// 2: DXT5 alpha blocks with their bytes swapped in pairs, anything else: a byte a texel, 4x4 texels a block, r8 apart
// across and r9 apart down), r6 and r7 the width and the height, r8 and r9 the bytes from one block (or texel) to the
// next across and down; the build's three alpha tables (64, 32 and 64 symbols), the 32-symbol run table at r1 + 0x64,
// the heap at r1 + 0x6C. Runs of blocks share a mode: zero, full, one value, or two levels and sixteen 3-bit indices.
// It stores r4, r5 and r9 into its caller's parameter area (r1 + 28, 36, 68), as its code does.
//
// Every byte the title's code leaves outside its own stack frames is left the same: the tables' entries (index, weight,
// code, code length), their tree nodes (three bytes of each copied from a stack slot the code never writes, read from
// the guest's stack below r1, and each leaf's second child from another slot: the last node of the previous tree),
// the heaps' words, the vectors' ends, the trees' roots, the global the heap compares through and the image.
//
// Declines (returns false before writing anything; the title's code then runs) a call outside what was modelled:
// a vector too small for what the call pushes (the title's code would allocate), a node or heap vector not a whole
// number of elements, the alpha decoder's level tables not made yet (their guard byte 0), memory that is not plain,
// any two of the written ranges overlapping, or one of them overlapping the stream's largest possible extent or a
// table the decoding reads.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "any360/xdk/crt.h"

namespace any360::engines::lionhead {

using any360::xdk::Memory;

// The build's globals, given by the binding.
struct HuffmanImageBuild {
  uint32_t heap_table;     // the word naming the table whose nodes the heap compares
  uint32_t levels_ready;   // the byte set once the level tables below are made
  uint32_t alpha_levels;   // 64 bytes: a 6-bit level to an 8-bit alpha
  uint32_t nibble_levels;  // 256 bytes: an alpha to 4 bits
  uint32_t small_levels;   // 16 bytes: 4 bits to an alpha
  uint32_t alpha_tables;   // the alpha decoder's three 36-byte tables (64, 32 and 64 symbols), one after another
  uint32_t block_kinds;    // 62 x {kind, blocks across, blocks down}, 32-bit words
  uint32_t colour_deltas;  // 122 x {red, green, blue}, 32-bit words
};

namespace huffman {

// A table: a vector of 16-byte entries {index, weight, code, code length} at +4, a vector of 12-byte tree nodes
// {leaf, 3 bytes, weight, first child or entry, second child} at +0x14, the tree's root at +0x20.
constexpr uint32_t kTableBytes = 36;
constexpr uint32_t kEntryBytes = 16, kNodeBytes = 12;
// The stack frames: the decoders' and their tree builder's (whose node it pushes is a local at +88).
constexpr uint32_t kDxt1Frame = 240, kAlphaFrame = 352, kTreeFrame = 176;
constexpr uint32_t kNodeLocal = 88, kSecondChildLocal = 98;

inline uint32_t Load32(const Memory& m, uint32_t at) {
  const uint8_t* p = m.Host(at);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
inline uint32_t Load16(const Memory& m, uint32_t at) {
  const uint8_t* p = m.Host(at);
  return uint32_t(p[0]) << 8 | p[1];
}
inline uint32_t Load8(const Memory& m, uint32_t at) { return *m.Host(at); }
inline void Store32(const Memory& m, uint32_t at, uint32_t v) {
  uint8_t* p = m.Host(at);
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
inline void Store16(const Memory& m, uint32_t at, uint32_t v) {
  uint8_t* p = m.Host(at);
  p[0] = uint8_t(v >> 8), p[1] = uint8_t(v);
}
inline void Store8(const Memory& m, uint32_t at, uint32_t v) { *m.Host(at) = uint8_t(v); }

// A symbol's weight from its byte.
inline uint32_t Weight(uint32_t v) { return (v & 15) << ((v & 0xFF) >> 4); }
// slw by a code length: lengths 32 to 63 (mod 64) give no bit.
inline uint32_t CodeBit(uint32_t depth) { return (depth & 63) < 32 ? 1u << (depth & 63) : 0; }
inline int32_t Clamp(int32_t v, int32_t hi) { return v < 0 ? 0 : v > hi ? hi : v; }
// DXT5's eight levels from two.
inline uint32_t Level(uint32_t index, int32_t a, int32_t b) {
  switch (index) {
    case 0: return uint32_t(a);
    case 1: return uint32_t(b);
    case 2: return uint32_t((6 * a + b + 3) / 7);
    case 3: return uint32_t((5 * a + 2 * b + 3) / 7);
    case 4: return uint32_t((4 * a + 3 * b + 3) / 7);
    case 5: return uint32_t((3 * a + 4 * b + 3) / 7);
    case 6: return uint32_t((2 * a + 5 * b + 3) / 7);
    default: return uint32_t((a + 6 * b + 3) / 7);
  }
}
// A 565 colour moved by a delta, each channel clamped.
inline uint32_t MoveColour(uint32_t c, int32_t dr, int32_t dg, int32_t db) {
  const int32_t r = Clamp(int32_t((c >> 11) & 31) + dr, 31), g = Clamp(int32_t((c >> 5) & 63) + dg, 63),
                b = Clamp(int32_t(c & 31) + db, 31);
  return uint32_t((r << 6 | g) << 5 | b) & 0xFFFF;
}

// The ranges a call writes or reads, checked before it writes.
struct Range {
  uint64_t begin, end;
};
struct Ranges {
  Range written[24];
  Range read[8];
  int writes = 0, reads = 0;
  bool ok = true;
  void Write(uint64_t at, uint64_t bytes) { Add(written, writes, at, bytes); }
  void Read(uint64_t at, uint64_t bytes) { Add(read, reads, at, bytes); }
  void Add(Range* list, int& count, uint64_t at, uint64_t bytes) {
    if (bytes == 0) return;
    if (at + bytes > 0x100000000ull || !any360::xdk::IsPlainMemory(uint32_t(at), uint32_t(bytes))) ok = false;
    list[count++] = {at, at + bytes};
  }
  static bool Overlap(const Range& a, const Range& b) { return a.begin < b.end && b.begin < a.end; }
  bool Disjoint() const {
    if (!ok) return false;
    for (int i = 0; i < writes; ++i) {
      for (int j = i + 1; j < writes; ++j) {
        if (Overlap(written[i], written[j])) return false;
      }
      for (int j = 0; j < reads; ++j) {
        if (Overlap(written[i], read[j])) return false;
      }
    }
    return true;
  }
};

// The smallest and largest of a grid of blocks' addresses, dst + x * across + y * down, x < columns, y < rows, plus
// `bytes`; false when it leaves the 32-bit space.
inline bool GridExtent(int64_t dst, int64_t columns, int64_t rows, int32_t across, int32_t down, int64_t bytes,
                       uint64_t& begin, uint64_t& size) {
  const int64_t x = (columns - 1) * across, y = (rows - 1) * down;
  const int64_t lo = dst + std::min<int64_t>(0, x) + std::min<int64_t>(0, y);
  const int64_t hi = dst + std::max<int64_t>(0, x) + std::max<int64_t>(0, y) + bytes;
  if (lo < 0 || hi > int64_t(0x100000000ll)) return false;
  begin = uint64_t(lo), size = uint64_t(hi - lo);
  return true;
}

// A table's vectors as the call finds them: false when the call would grow one (n entries, 2n - 1 nodes).
struct TableAt {
  uint32_t at = 0, entries = 0, entries_end = 0, nodes = 0, nodes_end = 0;
  uint32_t n = 0;
  bool Read(const Memory& m, uint32_t table, uint32_t symbols) {
    at = table, n = symbols;
    entries = Load32(m, table + 4), entries_end = Load32(m, table + 8);
    nodes = Load32(m, table + 0x14), nodes_end = Load32(m, table + 0x18);
    const uint32_t nodes_cap = Load32(m, table + 0x1C);
    const int32_t size = int32_t(entries_end - entries) >> 4;
    if (size < int32_t(n)) return false;
    const int32_t node_bytes = int32_t(nodes_end - nodes);
    if (nodes == 0 || node_bytes < 0 || node_bytes % int32_t(kNodeBytes) != 0) return false;
    if (int32_t(nodes_cap - nodes) / int32_t(kNodeBytes) < int32_t(2 * n - 1)) return false;
    return true;
  }
  void Add(Ranges& r) const {
    r.Write(at, kTableBytes);
    r.Write(entries, uint64_t(n) * kEntryBytes);
    r.Write(nodes, uint64_t(2 * n - 1) * kNodeBytes);
  }
};
struct HeapAt {
  uint32_t at = 0, begin = 0;
  bool Read(const Memory& m, uint32_t heap, uint32_t most) {
    at = heap;
    begin = Load32(m, heap + 4);
    const int32_t bytes = int32_t(Load32(m, heap + 8) - begin);
    if (begin == 0 || bytes < 0 || (bytes & 1) != 0) return false;
    return (int32_t(Load32(m, heap + 12) - begin) >> 1) >= int32_t(most);
  }
};

inline void Put32(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
inline void Put16(uint8_t* p, uint32_t v) {
  const uint16_t h = __builtin_bswap16(uint16_t(v));
  std::memcpy(p, &h, 2);
}

// A tree built on the host the way the engine builds it, then written to the guest as its code leaves it. The heap
// holds {weight, node} pairs (the weight above the node's 16 bits), compared on the weight alone as the engine's heap
// compares its nodes' weights.
template <uint32_t N>
struct Tree {
  static constexpr uint32_t kNodes = 2 * N - 1;
  static constexpr uint32_t kLookupBits = 8;
  uint32_t weight[kNodes];
  uint16_t child[kNodes][2];  // leaves: {entry, the second-child slot's value}
  uint8_t leaf[kNodes];
  uint64_t heap[N];
  uint16_t root;
  uint32_t longest;  // the longest code, in bits
  uint32_t code[N], length[N];
  // The next kLookupBits bits of the stream to {symbol, bits} (bit 31 clear) or {node reached, kLookupBits} (set).
  uint32_t lookup[1u << kLookupBits];

  static uint64_t Key(uint64_t e) { return e >> 16; }
  void Push(uint32_t& size, uint64_t e) {
    uint32_t i = size++;
    while (i != 0) {
      const uint32_t p = (i - 1) >> 1;
      if (Key(heap[p]) < Key(e)) break;
      heap[i] = heap[p];
      i = p;
    }
    heap[i] = e;
  }
  uint64_t Pop(uint32_t& size) {
    const uint64_t out = heap[0];
    const uint64_t e = heap[size - 1];
    const uint64_t w = Key(e);
    --size;
    uint32_t i = 0;
    while (true) {
      const uint32_t c1 = 2 * i + 1, c2 = c1 + 1;
      if (c2 < size) {
        const uint64_t w1 = Key(heap[c1]), w2 = Key(heap[c2]);
        if (w < w1 && w < w2) break;
        const uint32_t c = w2 < w1 ? c2 : c1;
        heap[i] = heap[c];
        i = c;
      } else {
        if (c1 < size && !(w < Key(heap[c1]))) heap[i] = heap[c1], i = c1;
        break;
      }
    }
    heap[i] = e;
    return out;
  }
  // The build in three parts, so that a call's trees are built side by side: Start puts the leaves in the heap, each
  // Step makes one node from the two lightest (false once the root is the only node left), Finish gives the leaves
  // `second` (the second-child slot's value as the engine's builder finds it), takes the root, gives the codes and
  // the lookup table, and returns the last node's second child (the slot's value for the next tree).
  uint32_t size_ = 0, count_ = 0;
  uint16_t last_ = 0;
  void Start(const uint32_t* weights) {
    for (uint32_t i = 0; i < N; ++i) weight[i] = weights[i], leaf[i] = 1, child[i][0] = uint16_t(i);
    size_ = 0, count_ = N;
    for (uint32_t i = 0; i < N; ++i) Push(size_, uint64_t(weights[i]) << 16 | i);
  }
  bool Step() {
    const uint64_t a = Pop(size_), b = Pop(size_);
    const uint32_t w = uint32_t(Key(b) + Key(a));
    weight[count_] = w, leaf[count_] = 0, child[count_][0] = uint16_t(a), child[count_][1] = uint16_t(b);
    Push(size_, uint64_t(w) << 16 | count_++);
    last_ = uint16_t(b);
    return size_ > 1;
  }
  uint16_t Finish(uint16_t second) {
    for (uint32_t i = 0; i < N; ++i) child[i][1] = second;
    root = uint16_t(Pop(size_));
    Codes();
    Lookup();
    return last_;
  }
  void Codes() {
    struct Step {
      uint16_t node;
      uint32_t code, depth;
    };
    Step stack[kNodes + 1];
    int top = 0;
    longest = 0;
    stack[top++] = {root, 0, 0};
    while (top) {
      Step s = stack[--top];
      while (!leaf[s.node]) {
        stack[top++] = {child[s.node][0], s.code, s.depth + 1};
        s.code |= CodeBit(s.depth);
        ++s.depth;
        s.node = child[s.node][1];
      }
      code[child[s.node][0]] = s.code, length[child[s.node][0]] = s.depth;
      longest = std::max(longest, s.depth);
    }
  }
  void Lookup() {
    struct Step {
      uint16_t node;
      uint32_t bits, depth;
    };
    Step stack[2 * kLookupBits + 2];
    int top = 0;
    stack[top++] = {root, 0, 0};
    while (top) {
      const Step s = stack[--top];
      if (leaf[s.node]) {
        const uint32_t e = child[s.node][0] | s.depth << 16;
        for (uint32_t i = s.bits; i < (1u << kLookupBits); i += 1u << s.depth) lookup[i] = e;
      } else if (s.depth == kLookupBits) {
        lookup[s.bits] = s.node | kLookupBits << 16 | 0x80000000u;
      } else {
        stack[top++] = {child[s.node][0], s.bits, s.depth + 1};
        stack[top++] = {child[s.node][1], s.bits | 1u << s.depth, s.depth + 1};
      }
    }
  }
  // The guest's table, its nodes and its heap as the engine's code leaves them; `pad` the three bytes of each node.
  void Store(const Memory& m, const TableAt& t, const HeapAt& h, const uint8_t pad[3]) const {
    uint8_t* e = m.Host(t.entries);
    for (uint32_t i = 0; i < N; ++i, e += kEntryBytes) {
      Put32(e, i), Put32(e + 4, weight[i]), Put32(e + 8, code[i]), Put32(e + 12, length[i]);
    }
    uint8_t* p = m.Host(t.nodes);
    for (uint32_t k = 0; k < kNodes; ++k, p += kNodeBytes) {
      p[0] = leaf[k], p[1] = pad[0], p[2] = pad[1], p[3] = pad[2];
      Put32(p + 4, weight[k]), Put16(p + 8, child[k][0]), Put16(p + 10, child[k][1]);
    }
    uint8_t* q = m.Host(h.begin);
    for (uint32_t i = 0; i < N; ++i) Put16(q + 2 * i, uint32_t(heap[i]));
    if (t.entries_end - t.entries != N * kEntryBytes) Store32(m, t.at + 8, t.entries + N * kEntryBytes);
    Store32(m, t.at + 0x18, t.nodes + kNodes * kNodeBytes);
    Store16(m, t.at + 0x20, root);
    Store32(m, h.at + 8, h.begin);
  }
};

// The stream, 32-bit big-endian words whose bits are taken from the low end, through a 64-bit buffer kept at 32 bits
// or more: it reads up to 12 bytes past the last bit used (the stream's bound leaves room for them).
struct Bits {
  const uint8_t* p;
  uint64_t buf = 0;
  uint32_t count = 0;
  Bits(const Memory& m, uint32_t stream) : p(m.Host(stream)) {}
  void Fill() {
    if (count < 32) {
      uint32_t w;
      std::memcpy(&w, p, 4);
      buf |= uint64_t(__builtin_bswap32(w)) << count;
      p += 4, count += 32;
    }
  }
  uint32_t Read(uint32_t n) {
    Fill();
    const uint32_t v = uint32_t(buf) & ((1u << n) - 1);
    buf >>= n, count -= n;
    return v;
  }
  template <uint32_t N>
  uint32_t Symbol(const Tree<N>& t) {
    Fill();
    const uint32_t e = t.lookup[uint32_t(buf) & ((1u << Tree<N>::kLookupBits) - 1)];
    const uint32_t bits = (e >> 16) & 0xFF;
    buf >>= bits, count -= bits;
    if (!(e & 0x80000000u)) [[likely]] return e & 0xFFFF;
    uint32_t node = e & 0xFFFF;
    while (!t.leaf[node]) {
      Fill();
      node = t.child[node][buf & 1];
      buf >>= 1, --count;
    }
    return t.child[node][0];
  }
};

// The weights of a table's symbols from the stream.
template <uint32_t N>
void ReadWeights(Bits& bits, uint32_t* weights) {
  for (uint32_t i = 0; i < N; ++i) weights[i] = Weight(bits.Read(8));
}

// The bytes of stream a call can read: its header and tables, then every block at its longest (each code at its
// tree's longest), and the 16 bytes the buffer can read ahead.
inline uint64_t StreamBound(uint64_t header_bits, uint64_t blocks, uint64_t block_bits) {
  return (header_bits + blocks * block_bits + 7) / 8 + 16;
}
// The header's bytes, read before the trees give the bound.
constexpr uint32_t kDxt1HeaderBits = 32 + 8 * (256 + 62 + 122), kAlphaHeaderBits = 44 + 8 * (64 + 32 + 64 + 32);

// The bytes of an alpha call's stream its blocks load, from `bits` after the tables: the blocks' symbols read and
// nothing written (no read of the alpha decoder depends on what it writes).
inline uint64_t AlphaStreamBytes(Bits bits, const uint8_t* stream, const Tree<64>& tree_a, const Tree<32>& tree_b,
                                 const Tree<64>& tree_c, const Tree<32>& tree32, uint64_t blocks, uint32_t value_bits) {
  int32_t run = 0;
  uint32_t mode = 0;
  for (uint64_t b = 0; b < blocks; ++b, --run) {
    if (run <= 0) {
      const uint32_t v = bits.Symbol(tree32), k = v & 7;
      mode = v >> 3;
      run = int32_t((1u << k) + (k ? bits.Read(k) : 0));
      if (mode == 2) bits.Read(value_bits);
    }
    if (mode > 2) {
      bits.Symbol(tree_a), bits.Symbol(tree_b);
      for (int i = 0; i < 8; ++i) bits.Symbol(tree_c);
    }
  }
  return uint64_t(bits.p - stream);
}

}  // namespace huffman

// The colour decoder. `r1` the stack pointer at the call; the other registers as the call passes them. With `plan`
// set, nothing is written: the call is only checked, and `plan` gets the ranges it would write and read.
inline bool HuffmanDxt1Image(const Memory& m, const HuffmanImageBuild& build, uint32_t r1, uint32_t r3, uint32_t r4,
                             uint32_t r7, uint32_t r8, uint32_t r9, uint32_t r10, huffman::Ranges* plan = nullptr) {
  using namespace huffman;
  if (!any360::xdk::IsPlainMemory(r1 - kDxt1Frame - kTreeFrame, kDxt1Frame + kTreeFrame + 0x60)) return false;
  const uint32_t frame = r1 - kDxt1Frame - kTreeFrame;
  TableAt t256, t122, t62;
  HeapAt heap;
  if (!t256.Read(m, r9, 256) || !t122.Read(m, r10, 122) || !t62.Read(m, Load32(m, r1 + 0x54), 62) ||
      !heap.Read(m, Load32(m, r1 + 0x5C), 256)) {
    return false;
  }
  if (!any360::xdk::IsPlainMemory(r3, kDxt1HeaderBits / 8 + 16)) return false;
  if (!any360::xdk::IsPlainMemory(build.block_kinds, 62 * 12) ||
      !any360::xdk::IsPlainMemory(build.colour_deltas, 122 * 12)) {
    return false;
  }
  Bits bits{m, r3};
  const uint32_t width = bits.Read(16), height = bits.Read(16);
  uint32_t w256[256], w62[62], w122[122];
  ReadWeights<256>(bits, w256);
  ReadWeights<62>(bits, w62);
  ReadWeights<122>(bits, w122);
  uint8_t pad[3];
  std::memcpy(pad, m.Host(frame + kNodeLocal + 1), 3);
  uint16_t second = uint16_t(Load16(m, frame + kSecondChildLocal));
  Tree<256> tree256;
  Tree<122> tree122;
  Tree<62> tree62;
  tree256.Start(w256), tree122.Start(w122), tree62.Start(w62);
  for (bool a = true, b = true, c = true; a | b | c;) {
    if (a) a = tree256.Step();
    if (b) b = tree122.Step();
    if (c) c = tree62.Step();
  }
  second = tree256.Finish(second);
  second = tree122.Finish(second);
  tree62.Finish(second);

  const uint32_t columns = width >> 2, rows = height >> 2;
  Ranges ranges;
  t256.Add(ranges), t122.Add(ranges), t62.Add(ranges);
  ranges.Write(heap.at, 16);
  ranges.Write(heap.begin, 2 * 256);
  ranges.Write(build.heap_table, 4);
  ranges.Read(build.block_kinds, 62 * 12);
  ranges.Read(build.colour_deltas, 122 * 12);
  ranges.Read(r3, StreamBound(kDxt1HeaderBits, uint64_t(columns) * rows,
                              tree62.longest + std::max<uint64_t>(32, 2 * tree122.longest) + 4 * tree256.longest));
  int32_t kinds[62][3];
  int64_t left = 0, right = 0, up = 0, down_most = 0;
  for (uint32_t i = 0; i < 62; ++i) {
    for (int k = 0; k < 3; ++k) kinds[i][k] = int32_t(Load32(m, build.block_kinds + 12 * i + 4 * k));
    if (kinds[i][0] != 4) {
      left = std::min<int64_t>(left, kinds[i][1]), right = std::max<int64_t>(right, kinds[i][1]);
      up = std::min<int64_t>(up, kinds[i][2]), down_most = std::max<int64_t>(down_most, kinds[i][2]);
    }
  }
  if (columns && rows) {
    uint64_t begin, size;
    const int64_t origin = int64_t(r4) + left * int32_t(r7) + up * int32_t(r8);
    if (!GridExtent(origin, columns + right - left, rows + down_most - up, int32_t(r7), int32_t(r8), 8, begin, size)) {
      return false;
    }
    ranges.Write(begin, size);
  }
  if (!ranges.Disjoint()) return false;
  if (plan) {
    *plan = ranges;
    return true;
  }

  tree256.Store(m, t256, heap, pad);
  tree122.Store(m, t122, heap, pad);
  tree62.Store(m, t62, heap, pad);
  Store32(m, build.heap_table, t62.at);

  int32_t deltas[122][3];
  for (uint32_t i = 0; i < 122; ++i) {
    for (int k = 0; k < 3; ++k) deltas[i][k] = int32_t(Load32(m, build.colour_deltas + 12 * i + 4 * k));
  }
  const uint32_t across = r7, down = r8;
  uint32_t row = r4;
  for (uint32_t y = 0; y < rows; ++y, row += down) {
    uint32_t out = row;
    for (uint32_t x = 0; x < columns; ++x, out += across) {
      const int32_t* kind = kinds[bits.Symbol(tree62)];
      uint32_t c0, c1;
      if (kind[0] == 4) {
        c0 = bits.Read(16);
        c1 = bits.Read(16);
      } else {
        const uint32_t from = uint32_t(kind[1] + int32_t(x)) * across + uint32_t(kind[2] + int32_t(y)) * down + r4;
        c0 = Load16(m, from), c1 = Load16(m, from + 2);
        if (kind[0] == 1 || kind[0] == 3) {
          const int32_t* d = deltas[bits.Symbol(tree122)];
          c0 = MoveColour(c0, d[0], d[1], d[2]);
        }
        if (kind[0] == 2 || kind[0] == 3) {
          const int32_t* d = deltas[bits.Symbol(tree122)];
          c1 = MoveColour(c1, d[0], d[1], d[2]);
        }
        if (c0 < c1) std::swap(c0, c1);
      }
      uint32_t indices = 0;
      if (c0 != c1) {
        const uint32_t s0 = bits.Symbol(tree256), s1 = bits.Symbol(tree256), s2 = bits.Symbol(tree256),
                       s3 = bits.Symbol(tree256);
        indices = ((s1 & 0xF0) | (s0 >> 4)) << 24 | (((s0 & 0x0F) | (s1 << 4)) << 16 & 0xFF0000) |
                  ((s3 & 0xF0) | (s2 >> 4)) << 8 | (((s2 & 0x0F) | (s3 << 4)) & 0xFF);
      }
      uint8_t* o = m.Host(out);
      Put32(o, c0 << 16 | c1), Put32(o + 4, indices);
    }
  }
  return true;
}

// The alpha decoder. `r1` the stack pointer at the call; the other registers as the call passes them. With `plan`
// set, nothing is written: the call is only checked, and `plan` gets the ranges it would write and read.
inline bool HuffmanAlphaImage(const Memory& m, const HuffmanImageBuild& build, uint32_t r1, uint32_t r3, uint32_t r4,
                              uint32_t r5, uint32_t r6, uint32_t r7, uint32_t r8, uint32_t r9,
                              huffman::Ranges* plan = nullptr) {
  using namespace huffman;
  if (!any360::xdk::IsPlainMemory(r1 - kAlphaFrame - kTreeFrame, kAlphaFrame + kTreeFrame + 0x70)) return false;
  if (!any360::xdk::IsPlainMemory(build.levels_ready, 1) || Load8(m, build.levels_ready) == 0) return false;
  const uint32_t frame = r1 - kAlphaFrame - kTreeFrame;
  TableAt ta, tb, tc, t32;
  HeapAt heap;
  if (!ta.Read(m, build.alpha_tables, 64) || !tb.Read(m, build.alpha_tables + kTableBytes, 32) ||
      !tc.Read(m, build.alpha_tables + 2 * kTableBytes, 64) || !t32.Read(m, Load32(m, r1 + 0x64), 32) ||
      !heap.Read(m, Load32(m, r1 + 0x6C), 64)) {
    return false;
  }
  if (!any360::xdk::IsPlainMemory(r3, kAlphaHeaderBits / 8 + 16)) return false;
  Bits bits{m, r3};
  bits.Read(16), bits.Read(16);
  const uint32_t value_bits = bits.Read(4) == 1 ? 4 : 8;
  bits.Read(8);
  uint32_t wa[64], wb[32], wc[64], w32[32];
  ReadWeights<64>(bits, wa);
  ReadWeights<32>(bits, wb);
  ReadWeights<64>(bits, wc);
  ReadWeights<32>(bits, w32);
  uint8_t pad[3];
  std::memcpy(pad, m.Host(frame + kNodeLocal + 1), 3);
  uint16_t second = uint16_t(Load16(m, frame + kSecondChildLocal));
  Tree<64> tree_a, tree_c;
  Tree<32> tree_b, tree32;
  tree_a.Start(wa), tree_b.Start(wb), tree_c.Start(wc), tree32.Start(w32);
  for (bool a = true, b = true, c = true, d = true; a | b | c | d;) {
    if (a) a = tree_a.Step();
    if (b) b = tree_b.Step();
    if (c) c = tree_c.Step();
    if (d) d = tree32.Step();
  }
  second = tree_a.Finish(second);
  second = tree_b.Finish(second);
  second = tree_c.Finish(second);
  tree32.Finish(second);

  const int32_t format = int32_t(r5);
  const int32_t columns = int32_t(r6) >> 2, rows = int32_t(r7) >> 2;
  const int64_t blocks = int64_t(std::max(columns, 0)) * std::max(rows, 0);
  Ranges ranges;
  ta.Add(ranges), tb.Add(ranges), tc.Add(ranges), t32.Add(ranges);
  ranges.Write(heap.at, 16);
  ranges.Write(heap.begin, 2 * 64);
  ranges.Write(build.heap_table, 4);
  ranges.Write(r1 + 28, 4), ranges.Write(r1 + 36, 4), ranges.Write(r1 + 68, 4);
  ranges.Read(build.alpha_levels, 64);
  ranges.Read(build.nibble_levels, 256);
  ranges.Read(build.small_levels, 16);
  ranges.Read(r3, StreamBound(kAlphaHeaderBits, uint64_t(blocks),
                              tree32.longest + 7 + 8 + tree_a.longest + tree_b.longest + 8 * tree_c.longest));
  const int stream_read = ranges.reads - 1;
  if (blocks) {
    int64_t lo = int64_t(r4), hi = int64_t(r4);
    const auto take = [&](int64_t across, int64_t down, int64_t bytes) {
      for (int64_t x : {int64_t(0), across}) {
        for (int64_t y : {int64_t(0), down}) {
          lo = std::min(lo, int64_t(r4) + x + y), hi = std::max(hi, int64_t(r4) + x + y + bytes);
        }
      }
    };
    const int64_t across = int32_t(r8), down = int32_t(r9);
    if (format <= 2) take((columns - 1) * across, (rows - 1) * down, 8);
    if (format != 1 && format != 2) take((columns - 1) * 4 * across + 3 * across, (rows - 1) * 4 * down + 3 * down, 1);
    if (lo < 0 || hi > int64_t(0x100000000ll)) return false;
    ranges.Write(uint64_t(lo), uint64_t(hi - lo));
  }
  if (!ranges.Disjoint()) {
    if (!ranges.ok) return false;
    ranges.read[stream_read].end =
        r3 + AlphaStreamBytes(bits, m.Host(r3), tree_a, tree_b, tree_c, tree32, uint64_t(blocks), value_bits);
    if (!ranges.Disjoint()) return false;
  }
  if (plan) {
    *plan = ranges;
    return true;
  }

  Store32(m, r1 + 28, r4), Store32(m, r1 + 36, r5), Store32(m, r1 + 68, r9);
  tree_a.Store(m, ta, heap, pad);
  tree_b.Store(m, tb, heap, pad);
  tree_c.Store(m, tc, heap, pad);
  tree32.Store(m, t32, heap, pad);
  Store32(m, build.heap_table, t32.at);

  uint8_t alpha[64], nibble[256], short_levels[16];
  std::memcpy(alpha, m.Host(build.alpha_levels), 64);
  std::memcpy(nibble, m.Host(build.nibble_levels), 256);
  std::memcpy(short_levels, m.Host(build.small_levels), 16);
  const uint32_t across = r8, down = r9;
  int32_t run = 0;
  uint32_t mode = 0, value = 0;
  for (int32_t by = 0; by < rows; ++by) {
    for (int32_t bx = 0; bx < columns; ++bx, --run) {
      if (run <= 0) {
        const uint32_t v = bits.Symbol(tree32), k = v & 7;
        mode = v >> 3;
        run = int32_t((1u << k) + (k ? bits.Read(k) : 0));
        value = 0;
        if (mode == 2) {
          const uint32_t u = bits.Read(value_bits);
          value = value_bits == 4 ? (format == 1 ? (u | u << 4) & 0xFF : short_levels[u]) : (format == 1 ? nibble[u] : u);
        }
      }
      const uint32_t block = uint32_t(by) * down + uint32_t(bx) * across;
      const uint32_t texels = r4 + (block << 2);
      uint8_t* o = m.Host(r4 + block);
      const auto fill_texels = [&](uint32_t v) {
        for (uint32_t j = 0; j < 4; ++j) {
          for (uint32_t c = 0; c < 4; ++c) Store8(m, texels + j * down + c * across, v);
        }
      };
      if (mode < 2) {
        const uint32_t v = mode ? 255 : 0;
        if (format > 2) {
          fill_texels(v);
        } else {
          std::memset(o, int(v), 8);
        }
        continue;
      }
      if (mode == 2) {
        if (format == 1) {
          std::memset(o, int(value), 8);
        } else if (format == 2) {
          o[0] = o[1] = uint8_t(value);
          std::memset(o + 2, 0, 5);
        } else {
          fill_texels(value);
        }
        continue;
      }
      const int32_t a = int32_t(bits.Symbol(tree_a)), d = int32_t(bits.Symbol(tree_b));
      const int32_t hi = alpha[Clamp(a + d, 63)], lo = alpha[Clamp(a - d, 63)];
      uint8_t index[4][4];
      for (uint32_t j = 0; j < 4; ++j) {
        const uint32_t s1 = bits.Symbol(tree_c), s2 = bits.Symbol(tree_c);
        index[j][0] = uint8_t(s1 & 7), index[j][1] = uint8_t(s1 >> 3), index[j][2] = uint8_t(s2 & 7),
        index[j][3] = uint8_t(s2 >> 3);
      }
      if (format == 1) {
        for (uint32_t j = 0; j < 4; ++j) {
          const uint32_t l0 = nibble[Level(index[j][0], hi, lo)], l1 = nibble[Level(index[j][1], hi, lo)],
                         l2 = nibble[Level(index[j][2], hi, lo)], l3 = nibble[Level(index[j][3], hi, lo)];
          o[2 * j] = uint8_t(l1 << 4 | l0), o[2 * j + 1] = uint8_t(l3 << 4 | l2);
        }
      } else if (format == 2) {
        uint64_t packed = 0;
        for (uint32_t j = 0; j < 4; ++j) {
          for (uint32_t c = 0; c < 4; ++c) packed |= uint64_t(index[j][c]) << (12 * j + 3 * c);
        }
        o[0] = uint8_t(lo), o[1] = uint8_t(hi);
        for (uint32_t b = 0; b < 6; b += 2) {
          o[2 + b] = uint8_t(packed >> (8 * b + 8)), o[3 + b] = uint8_t(packed >> (8 * b));
        }
      } else {
        for (uint32_t j = 0; j < 4; ++j) {
          for (uint32_t c = 0; c < 4; ++c) Store8(m, texels + j * down + c * across, Level(index[j][c], hi, lo));
        }
      }
    }
  }
  return true;
}

}  // namespace any360::engines::lionhead
