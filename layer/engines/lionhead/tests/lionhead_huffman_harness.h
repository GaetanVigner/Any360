// What lionhead_huffman_image_tests and lionhead_huffman_image_builds_tests share: a sparse guest space laid out like
// the streaming decoder's object (its tables one after another, the heap), the stack, the stream and the image; the
// tables' vectors in the states a call can find them in; streams made by the reference model itself, decoding while a
// random source picks every bit (each tree walked at random to a leaf), so that any stream it makes is one the
// title's code decodes the same way.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "any360/engines/lionhead/huffman_image.h"
#include "any360/engines/lionhead/huffman_image_reference.h"

namespace lionhead_test {

namespace lh = any360::engines::lionhead;
using any360::xdk::Memory;

inline int g_failures = 0;
inline uint64_t g_checks = 0;
#define CHECK(condition)                                                                                 \
  do {                                                                                                   \
    ++lionhead_test::g_checks;                                                                           \
    if (!(condition) && ++lionhead_test::g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)
// A fault reported with the address it read or wrote (a model's or the native's), the output left unbuffered.
inline void ReportFaults() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
#if defined(_WIN32)
  SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG {
    std::printf("fault %08lX at %p, address %llX\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress,
                (unsigned long long)(e->ExceptionRecord->NumberParameters > 1 ? e->ExceptionRecord->ExceptionInformation[1] : 0));
    return EXCEPTION_EXECUTE_HANDLER;
  });
#endif
}
inline int Finish(const char* name) {
  std::printf("%s: %llu checks, %d failing\n", name, (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}

struct Guest {
  uint8_t* base = nullptr;
  Guest() {
#if defined(_WIN32)
    base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS));
#else
    void* p = mmap(nullptr, 0x100000000ull, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    base = p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
  }
  ~Guest() {
#if defined(_WIN32)
    VirtualFree(base, 0, MEM_RELEASE);
#else
    munmap(base, 0x100000000ull);
#endif
  }
  Guest(const Guest&) = delete;
  void Commit(uint32_t at, uint32_t size) {
    const uint32_t begin = at & ~0xFFFu, end = (at + size + 0xFFF) & ~0xFFFu;
#if defined(_WIN32)
    VirtualAlloc(base + begin, end - begin, MEM_COMMIT, PAGE_READWRITE);
#else
    mprotect(base + begin, end - begin, PROT_READ | PROT_WRITE);
#endif
  }
};

// The layout: the decoder's object (its tables 36 bytes apart, as the title's is), the vectors' storage, the stack
// (r1 with 128 KB below it for the trees' recursion), the stream, the image with room around it for the blocks a
// kind copies, and the build's globals where a test without the title's image puts them.
constexpr uint32_t kObject = 0x100000, kStorage = 0x110000, kStorageEnd = 0x140000;
constexpr uint32_t kStackLow = 0x1E0000, kStack = 0x200000, kStackHigh = 0x201000;
constexpr uint32_t kStream = 0x300000, kStreamEnd = 0x500000;
constexpr uint32_t kImageLow = 0x600000, kImage = 0x700000, kImageEnd = 0x900000;
constexpr uint32_t kGlobals = 0x0F0000, kGlobalsEnd = 0x0F4000;
constexpr uint32_t kT256 = kObject + 4, kT122 = kObject + 40, kT62 = kObject + 76, kT32 = kObject + 220,
                   kHeap = kObject + 328;
constexpr uint32_t kAlphaTables = kObject + 0x400;

constexpr lh::HuffmanImageBuild kSyntheticBuild{kGlobals, kGlobals + 4, kGlobals + 0x100, kGlobals + 0x200,
                                                kGlobals + 0x300, kAlphaTables, kGlobals + 0x400, kGlobals + 0x800};

struct Side {
  Guest guest;
  Memory m;
  Side() {
    for (auto [a, b] : {std::pair{kObject, kStorageEnd}, {kStackLow, kStackHigh}, {kStream, kStreamEnd},
                        {kImageLow, kImageEnd}, {kGlobals, kGlobalsEnd}}) {
      guest.Commit(a, b - a);
    }
    m.base = guest.base;
  }
  uint8_t* At(uint32_t a) const { return m.Host(a); }
  void Put32(uint32_t a, uint32_t v) { lh::huffman::Store32(m, a, v); }
  uint32_t Get32(uint32_t a) const { return lh::huffman::Load32(m, a); }
};

// Every region a call can write or read, the stack below r1 left out (the frames: each side's own).
inline const std::vector<std::pair<uint32_t, uint32_t>>& Regions() {
  static const std::vector<std::pair<uint32_t, uint32_t>> r{
      {kObject, kStorageEnd}, {kStack, kStackHigh}, {kStream, kStreamEnd}, {kImageLow, kImageEnd}, {kGlobals, kGlobalsEnd}};
  return r;
}
inline bool Same(const Side& a, const Side& b, const char* what, const std::vector<std::pair<uint32_t, uint32_t>>& extra = {}) {
  std::vector<std::pair<uint32_t, uint32_t>> all = Regions();
  all.insert(all.end(), extra.begin(), extra.end());
  for (auto [begin, end] : all) {
    if (std::memcmp(a.At(begin), b.At(begin), end - begin) != 0) {
      uint32_t at = begin;
      while (*a.At(at) == *b.At(at)) ++at;
      if (g_failures < 5) std::printf("  %s: first difference at %08X: %02X / %02X\n", what, at, *a.At(at), *b.At(at));
      return false;
    }
  }
  return true;
}

inline void Copy(Side& to, const Side& from) {
  for (auto [begin, end] : Regions()) std::memcpy(to.At(begin), from.At(begin), end - begin);
  std::memcpy(to.At(kStackLow), from.At(kStackLow), kStack - kStackLow);
}
inline void Randomize(Side& s, uint32_t seed) {
  std::mt19937 rng(seed);
  std::vector<std::pair<uint32_t, uint32_t>> all = Regions();
  all.push_back({kStackLow, kStack});
  for (auto [begin, end] : all) {
    for (uint32_t a = begin; a < end; a += 4) {
      const uint32_t v = rng();
      std::memcpy(s.At(a), &v, 4);
    }
  }
}

// How a table's vectors are found: exactly n entries or more (the call cuts them), nodes empty or left from a
// previous call, room beyond what the call needs or exactly that.
struct VectorShape {
  uint32_t extra_entries = 0, old_nodes = 0, extra_nodes = 0;
};
inline void PlaceTable(Side& s, uint32_t table, uint32_t n, uint32_t& storage, VectorShape shape) {
  const uint32_t entries = storage;
  storage += 16 * (n + shape.extra_entries) + 16;
  const uint32_t nodes = storage;
  const uint32_t node_room = 2 * n - 1 + shape.extra_nodes;
  storage += 12 * node_room + 16;
  s.Put32(table + 4, entries);
  s.Put32(table + 8, entries + 16 * (n + shape.extra_entries));
  s.Put32(table + 12, entries + 16 * (n + shape.extra_entries));
  s.Put32(table + 0x14, nodes);
  s.Put32(table + 0x18, nodes + 12 * std::min(shape.old_nodes, node_room));
  s.Put32(table + 0x1C, nodes + 12 * node_room);
}
inline void PlaceHeap(Side& s, uint32_t heap, uint32_t room, uint32_t old, uint32_t& storage) {
  const uint32_t begin = storage;
  storage += 2 * room + 16;
  s.Put32(heap + 4, begin);
  s.Put32(heap + 8, begin + 2 * std::min(old, room));
  s.Put32(heap + 12, begin + 2 * room);
}
inline VectorShape RandomShape(std::mt19937& rng, uint32_t n) {
  VectorShape v;
  v.extra_entries = rng() % 3 == 0 ? rng() % 8 : 0;
  v.old_nodes = rng() % 2 ? 2 * n - 1 : rng() % 2 ? 0 : rng() % (2 * n);
  v.extra_nodes = rng() % 2 ? rng() % 40 : 0;
  return v;
}

// The synthetic build's globals: level tables, block kinds (most copying a block nearby, some read raw, a few kinds
// no branch takes) and colour deltas.
inline void SyntheticGlobals(Side& s, std::mt19937& rng, bool ready = true) {
  s.Put32(kSyntheticBuild.heap_table, 0);
  *s.At(kSyntheticBuild.levels_ready) = ready ? 1 : 0;
  for (uint32_t i = 0; i < 64; ++i) *s.At(kSyntheticBuild.alpha_levels + i) = uint8_t(rng());
  for (uint32_t i = 0; i < 256; ++i) *s.At(kSyntheticBuild.nibble_levels + i) = uint8_t(rng() % 3 ? rng() % 16 : rng());
  for (uint32_t i = 0; i < 16; ++i) *s.At(kSyntheticBuild.small_levels + i) = uint8_t(rng());
  for (uint32_t i = 0; i < 62; ++i) {
    const uint32_t r = rng() % 20;
    const int32_t kind = r < 4 ? 4 : r < 7 ? 0 : r < 10 ? 1 : r < 13 ? 2 : r < 17 ? 3 : r == 17 ? 5 : r == 18 ? -1 : 7;
    s.Put32(kSyntheticBuild.block_kinds + 12 * i, uint32_t(kind));
    s.Put32(kSyntheticBuild.block_kinds + 12 * i + 4, uint32_t(int32_t(rng() % 5) - 3));
    s.Put32(kSyntheticBuild.block_kinds + 12 * i + 8, uint32_t(int32_t(rng() % 4) - 2));
  }
  for (uint32_t i = 0; i < 122; ++i) {
    for (uint32_t k = 0; k < 3; ++k) s.Put32(kSyntheticBuild.colour_deltas + 12 * i + 4 * k, uint32_t(int32_t(rng() % 81) - 40));
  }
}

// A source of bits that makes the stream: the header and weights given, every other read random, each tree walked
// at random; the bits written as the title's reader takes them.
struct MakeBits {
  explicit MakeBits(std::mt19937* r) : rng(r) {}
  std::mt19937* rng;
  std::vector<uint32_t> preset;
  size_t next = 0;
  std::vector<uint32_t> words;
  uint64_t count = 0;
  uint32_t ones = 50;  // percent of tree walk steps taking the second child
  uint64_t decodes = 0;
  void Decoded() { ++decodes; }
  void Put(uint32_t v, uint32_t n) {
    for (uint32_t b = 0; b < n; ++b, ++count) {
      if (count % 32 == 0) words.push_back(0);
      words.back() |= ((v >> b) & 1) << (count % 32);
    }
  }
  uint32_t Read(uint32_t n) {
    const uint32_t v = (next < preset.size() ? preset[next++] : (*rng)()) & ((1u << n) - 1);
    Put(v, n);
    return v;
  }
  uint32_t Bit() {
    const uint32_t b = (*rng)() % 100 < ones ? 1 : 0;
    Put(b, 1);
    return b;
  }
  // The stream into the guest, followed by random words (a reader may load the word after its last bit).
  void Write(Side& s, uint32_t at, uint32_t seed) const {
    std::mt19937 tail(seed);
    for (size_t i = 0; i < words.size() + 16; ++i) s.Put32(at + 4 * uint32_t(i), i < words.size() ? words[i] : tail());
  }
};

// The weight bytes of a table: random, all zero, all equal, doubling (the deepest trees), few values, the
// title's kind (small weights, mostly non-zero).
enum class Weights { kRandom, kZero, kEqual, kDoubling, kFew, kTypical, kCount };
inline void AddWeights(std::vector<uint32_t>& out, std::mt19937& rng, uint32_t n, Weights w) {
  const uint32_t equal = rng() & 0xFF, few[3] = {rng() & 0xFF, rng() & 0xFF, rng() & 0xFF};
  for (uint32_t i = 0; i < n; ++i) {
    switch (w) {
      case Weights::kRandom: out.push_back(rng() & 0xFF); break;
      case Weights::kZero: out.push_back(rng() % 2 ? 0 : (rng() & 0xF0)); break;
      case Weights::kEqual: out.push_back(equal); break;
      case Weights::kDoubling: out.push_back(((i % 16) << 4) | (1 + i / 16 % 15)); break;
      case Weights::kFew: out.push_back(few[rng() % 3]); break;
      default: out.push_back(rng() % 8 == 0 ? 0 : 0x10 | (1 + rng() % 15)); break;
    }
  }
}

// A colour call: the tables placed, the stack's arguments, r1..r10.
struct Dxt1Call {
  uint32_t r1 = kStack, r3 = kStream, r4 = kImage, r7 = 8, r8 = 0, r9 = kT256, r10 = kT122;
  uint32_t width = 0, height = 0;
};
struct AlphaCall {
  uint32_t r1 = kStack, r3 = kStream, r4 = kImage, r5 = 2, r6 = 0, r7 = 0, r8 = 8, r9 = 0;
  uint32_t value_bits = 1;
};

inline void PlaceDxt1(Side& s, std::mt19937& rng, const Dxt1Call& c, bool shapes = true) {
  uint32_t storage = kStorage;
  PlaceTable(s, kT256, 256, storage, shapes ? RandomShape(rng, 256) : VectorShape{});
  PlaceTable(s, kT122, 122, storage, shapes ? RandomShape(rng, 122) : VectorShape{});
  PlaceTable(s, kT62, 62, storage, shapes ? RandomShape(rng, 62) : VectorShape{});
  PlaceHeap(s, kHeap, 256 + (shapes ? rng() % 8 : 0), shapes ? rng() % 300 : 0, storage);
  s.Put32(c.r1 + 0x54, kT62);
  s.Put32(c.r1 + 0x5C, kHeap);
}
inline void PlaceAlpha(Side& s, std::mt19937& rng, const AlphaCall& c, const lh::HuffmanImageBuild& build,
                       bool shapes = true) {
  uint32_t storage = kStorage;
  PlaceTable(s, build.alpha_tables, 64, storage, shapes ? RandomShape(rng, 64) : VectorShape{});
  PlaceTable(s, build.alpha_tables + 36, 32, storage, shapes ? RandomShape(rng, 32) : VectorShape{});
  PlaceTable(s, build.alpha_tables + 72, 64, storage, shapes ? RandomShape(rng, 64) : VectorShape{});
  PlaceTable(s, kT32, 32, storage, shapes ? RandomShape(rng, 32) : VectorShape{});
  PlaceHeap(s, kHeap, 256 + (shapes ? rng() % 8 : 0), shapes ? rng() % 300 : 0, storage);
  s.Put32(c.r1 + 0x64, kT32);
  s.Put32(c.r1 + 0x6C, kHeap);
}

// The stream of a colour call, made by the reference model on `scratch` (a copy of the sides' memory).
inline MakeBits MakeDxt1(Side& scratch, std::mt19937& rng, const lh::HuffmanImageBuild& build, const Dxt1Call& c,
                         Weights w) {
  MakeBits bits{&rng};
  bits.ones = rng() % 3 == 0 ? 50 : rng() % 2 ? 12 : 88;
  bits.preset = {c.width, c.height};
  AddWeights(bits.preset, rng, 256, w);
  AddWeights(bits.preset, rng, 62, w);
  AddWeights(bits.preset, rng, 122, w);
  lh::reference::HuffmanDxt1Image(scratch.m, build, c.r1, bits, c.r4, c.r7, c.r8, c.r9, c.r10);
  return bits;
}
inline MakeBits MakeAlpha(Side& scratch, std::mt19937& rng, const lh::HuffmanImageBuild& build, const AlphaCall& c,
                          Weights w) {
  MakeBits bits{&rng};
  bits.ones = rng() % 3 == 0 ? 50 : rng() % 2 ? 12 : 88;
  bits.preset = {rng() & 0xFFFF, rng() & 0xFFFF, c.value_bits, rng() & 0xFF};
  AddWeights(bits.preset, rng, 64, w);
  AddWeights(bits.preset, rng, 32, w);
  AddWeights(bits.preset, rng, 64, w);
  AddWeights(bits.preset, rng, 32, w == Weights::kDoubling ? Weights::kRandom : w);
  lh::reference::HuffmanAlphaImage(scratch.m, build, c.r1, bits, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9);
  return bits;
}

// Where a call's stream sits against its image: as the test placed them, the image right after the stream's bound
// (the native's longest read), the stream right after the image's last byte, the image starting 64 bytes before the
// end of the stream's words (or of its bound, the nearer), or the image from the middle of the stream's words on
// (the last two declined); or the image right after the stream's words and 16 bytes (an alpha call takes it: past
// its bound, it finds the bytes its blocks load); or, from a plan with the stream's exact end, the image at the
// first 8-byte step after it (taken) or 8 bytes before that (declined).
enum class Placement { kAsPlaced, kAfter, kBefore, kInsideBound, kOverlap, kAfterStream, kAtStreamEnd, kInsideStreamEnd };
// The image's extent (the last range a call plans to write, the blocks a kind copies included) and the end of the
// stream's bound (the range read at r3).
struct Plan {
  uint64_t image_begin = 0, image_end = 0, stream_end = 0;
};
inline Plan PlanOf(const lh::huffman::Ranges& r, uint32_t r3) {
  Plan p;
  if (r.writes) p.image_begin = r.written[r.writes - 1].begin, p.image_end = r.written[r.writes - 1].end;
  for (int i = 0; i < r.reads; ++i) {
    if (r.read[i].begin == r3) p.stream_end = r.read[i].end;
  }
  return p;
}
// Moves the image (r4) or the stream (r3) of `c` to `where`; true when the stream moved.
template <class Call>
bool Move(Call& c, const Plan& p, Placement where, uint64_t stream_bytes = 0) {
  const auto up8 = [](int64_t v) { return (v + 7) & ~int64_t(7); };
  switch (where) {
    case Placement::kAfter: c.r4 = uint32_t(int64_t(c.r4) + up8(int64_t(p.stream_end) - int64_t(p.image_begin))); return false;
    case Placement::kInsideBound: {
      const uint64_t end = stream_bytes ? std::min<uint64_t>(p.stream_end, c.r3 + stream_bytes) : p.stream_end;
      c.r4 = uint32_t(int64_t(c.r4) + up8(int64_t(end) - int64_t(p.image_begin)) - 64);
      return false;
    }
    case Placement::kOverlap: {
      const uint64_t end = stream_bytes ? c.r3 + stream_bytes : p.stream_end;
      c.r4 = uint32_t(int64_t(c.r4) + up8(int64_t(c.r3 + (end - c.r3) / 2) - int64_t(p.image_begin)));
      return false;
    }
    case Placement::kBefore: c.r3 = uint32_t((p.image_end + 3) & ~3ull); return true;
    case Placement::kAfterStream:
      c.r4 = uint32_t(int64_t(c.r4) + up8(int64_t(c.r3 + stream_bytes + 16) - int64_t(p.image_begin)));
      return false;
    case Placement::kAtStreamEnd:
    case Placement::kInsideStreamEnd:
      c.r4 = uint32_t(int64_t(c.r4) + up8(int64_t(p.stream_end) - int64_t(p.image_begin)) -
                      (where == Placement::kInsideStreamEnd ? 8 : 0));
      return false;
    default: return false;
  }
}

// The longest code a table's entries were given (their length words).
inline uint32_t LongestCode(const Side& s, uint32_t table, uint32_t n) {
  uint32_t most = 0;
  for (uint32_t i = 0; i < n; ++i) most = std::max(most, s.Get32(s.Get32(table + 4) + 16 * i + 12));
  return most;
}

}  // namespace lionhead_test
