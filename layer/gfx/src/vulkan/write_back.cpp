#include "any360/gfx/vulkan/write_back.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include <immintrin.h>

#include "any360/gfx/command_processor.h"
#include "any360/gfx/vulkan/textures.h"

namespace any360::gfx::vk {

namespace {

// Byte orders as 16-byte shuffles: none, 8 in 16, 8 in 32, 16 in 32 (each 32-bit word), 8 in 64 (8-byte elements).
alignas(16) constexpr uint8_t kShuffles[5][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14},
    {3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12}, {2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13},
    {7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8}};

uint32_t ShuffleIndex(const WriteBack& w) {
  return w.depth || w.endian > 4 || (w.endian == 4 && w.element != 8) ? 0 : w.endian;
}

// The guest's depth word (depth << 8 | stencil), as the CPU depth resolve writes it.
uint32_t DepthWord(const WriteBack& w, const uint8_t* at, uint8_t stencil) {
  float value;
  std::memcpy(&value, at, 4);
  const uint32_t guest =
      w.float24 ? FloatTo20e4(value) : uint32_t(std::lround(std::clamp(value, 0.0f, 1.0f) * float(0xFFFFFF)));
  return GpuSwap(guest << 8 | stencil, Endian(w.endian <= 3 ? w.endian : 0));
}

// The same, without a call a pixel: float24 as FloatTo20e4 does it (textures.cpp), inlined; unorm rounded half
// away from zero in double, as lround does on these non-negative values (a float above 2^23 is a whole number,
// which adding 0.5 in float would round to even); a NaN as lround leaves it.
inline uint32_t FastFloatTo20e4(float value) {
  uint32_t f32 = std::bit_cast<uint32_t>(value);
  if (int32_t(f32) <= 0 || f32 > 0x7F800000u) return 0;  // negative, zero, NaN
  f32 = std::min(f32, 0x3FFFFFF8u);
  if (f32 < 0x38800000u) {
    const uint32_t shift = std::min(113u - (f32 >> 23), 24u);
    f32 = (0x800000u | (f32 & 0x7FFFFFu)) >> shift;
  } else {
    f32 += 0xC8000000u;
  }
  f32 += 3 + ((f32 >> 3) & 1);
  return (f32 >> 3) & 0xFFFFFF;
}
inline uint32_t FastDepthWord(const WriteBack& w, const uint8_t* at, uint8_t stencil) {
  float value;
  std::memcpy(&value, at, 4);
  uint32_t guest;
  if (w.float24) {
    guest = FastFloatTo20e4(value);
  } else {
    const float scaled = std::clamp(value, 0.0f, 1.0f) * float(0xFFFFFF);
    guest = scaled == scaled ? uint32_t(double(scaled) + 0.5) : uint32_t(std::lround(scaled));
  }
  return GpuSwap(guest << 8 | stencil, Endian(w.endian <= 3 ? w.endian : 0));
}

// One element in the destination's byte order (Endian128 on a 32- or 64-bit element).
void SwapElement(uint8_t* bytes, uint32_t size, uint32_t endian) {
  if (endian >= 1 && endian <= 3) {
    for (uint32_t i = 0; i < size; i += 4) {
      uint32_t v;
      std::memcpy(&v, bytes + i, 4);
      v = GpuSwap(v, Endian(endian));
      std::memcpy(bytes + i, &v, 4);
    }
  } else if (endian == 4 && size == 8) {  // 8 in 64
    std::reverse(bytes, bytes + 8);
  }
}

// SSSE3's byte shuffle (every x86-64 CPU this runs on has it; the build targets the baseline).
#if defined(__clang__) || defined(__GNUC__)
#define ANY360_SSSE3 __attribute__((target("ssse3")))
#else
#define ANY360_SSSE3
#endif

ANY360_SSSE3 __m128i Shuffle(__m128i v, __m128i mask) { return _mm_shuffle_epi8(v, mask); }

// An element that does not start a 16-byte group, or ends a row short of one: alone.
template <bool kFast = false>
void WriteOne(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* from, uint32_t address, const WriteBack& w,
              uint8_t stencil) {
  uint8_t bytes[8];
  std::memcpy(bytes, from, w.element);
  if (w.depth) {
    const uint32_t word = kFast ? FastDepthWord(w, bytes, stencil) : DepthWord(w, bytes, stencil);
    std::memcpy(bytes, &word, 4);
  } else {
    SwapElement(bytes, w.element, w.endian);
  }
  if (uint64_t(address) + w.element <= mirror_bytes) std::memcpy(physical + address, bytes, w.element);
}

// One-byte elements (k_8): no byte order; eight elements from an x that is a multiple of 8 are consecutive bytes of
// the tiling (`grouped`), else one at a time.
void WriteBackBytes(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w, bool grouped) {
  for (uint32_t y = 0; y < w.height; ++y) {
    const uint8_t* row = src + size_t(y) * w.width;
    for (uint32_t x = 0; x < w.width;) {
      const uint32_t tx = w.x + x;
      const uint32_t address = w.base + uint32_t(TiledOffset2D(int32_t(tx), int32_t(w.y + y), w.pitch, 0));
      const uint32_t n = grouped && tx % 8 == 0 && x + 8 <= w.width ? 8 : 1;
      if (uint64_t(address) + n <= mirror_bytes) std::memcpy(physical + address, row + x, n);
      x += n;
    }
  }
}

inline uint16_t ExchangeFields(uint16_t v) { return uint16_t((v & 0x83E0) | (v & 0x1F) << 10 | (v >> 10 & 0x1F)); }

bool PairsSwapped(const WriteBack& w) { return w.endian == 2 || w.endian == 3; }

// 2-byte elements, one TiledOffset2D an element.
void WriteBackShortsReference(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w) {
  const auto put = [&](uint32_t x, uint32_t y, uint16_t v) {
    const uint32_t address = w.base + uint32_t(TiledOffset2D(int32_t(x), int32_t(y), w.pitch, 1));
    if (uint64_t(address) + 2 <= mirror_bytes) std::memcpy(physical + address, &v, 2);
  };
  for (uint32_t y = 0; y < w.height; ++y) {
    const uint8_t* row = src + size_t(y) * w.width * 2;
    for (uint32_t x = 0; x < w.width;) {
      uint16_t v[2];
      std::memcpy(v, row + size_t(x) * 2, 2);
      if (w.exchange_5_bit_fields) v[0] = ExchangeFields(v[0]);
      const uint32_t tx = w.x + x;
      if (PairsSwapped(w) && tx % 2 == 0 && x + 1 < w.width) {
        std::memcpy(&v[1], row + size_t(x + 1) * 2, 2);
        if (w.exchange_5_bit_fields) v[1] = ExchangeFields(v[1]);
        const uint32_t word = GpuSwap(uint32_t(v[0]) | uint32_t(v[1]) << 16, Endian(w.endian));
        put(tx, w.y + y, uint16_t(word));
        put(tx + 1, w.y + y, uint16_t(word >> 16));
        x += 2;
        continue;
      }
      put(tx, w.y + y, w.endian == 1 ? std::byteswap(v[0]) : v[0]);
      ++x;
    }
  }
}

// TiledOffset2D's formula, for tables built at compile time.
constexpr uint32_t TiledOffsetConst(uint32_t x, uint32_t y, uint32_t pitch, uint32_t bpp_log2) {
  pitch = (pitch + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << (bpp_log2 + 7);
  const uint32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bpp_log2;
  const uint32_t offset = macro + ((micro & ~0xFu) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FFu) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) +
         (offset & 0x3F);
}
// T(x, y) = T(x - x mod 32, y) - T(0, y mod 32) + T(x mod 32, y mod 32) (pitch 32 on the right), the bits of the
// place in the tile never overlapping the tile's: [log2 bytes 0 or 1][y mod 32][x mod 32] the right-hand terms.
struct SmallTables {
  uint32_t offsets[2][32][32];
};
constexpr SmallTables MakeSmallTables() {
  SmallTables t{};
  for (uint32_t b = 0; b < 2; ++b) {
    for (uint32_t y = 0; y < 32; ++y) {
      for (uint32_t x = 0; x < 32; ++x) t.offsets[b][y][x] = TiledOffsetConst(x, y, 32, b);
    }
  }
  return t;
}
constexpr SmallTables kSmall = MakeSmallTables();

template <uint32_t kLog2>
void WriteSmall(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w) {
  constexpr uint32_t kElement = 1u << kLog2, kGroupBytes = 8 * kElement;
  for (uint32_t y = 0; y < w.height; ++y) {
    const uint32_t ty = w.y + y;
    const uint32_t* place = kSmall.offsets[kLog2][ty & 31];
    const uint8_t* row = src + size_t(y) * w.width * kElement;
    for (uint32_t x = 0; x < w.width;) {
      const uint32_t tx = w.x + x;
      const uint32_t tile = w.base + uint32_t(TiledOffset2D(int32_t(tx & ~31u), int32_t(ty), w.pitch, kLog2)) - place[0];
      const uint32_t end = std::min(w.width, x + (32 - (tx & 31)));
      while (x < end) {
        const uint32_t ux = w.x + x;
        const uint32_t address = tile + place[ux & 31];
        if ((ux & 7) == 0 && x + 8 <= end) {
          if (uint64_t(address) + kGroupBytes <= mirror_bytes) std::memcpy(physical + address, row + size_t(x) * kElement, kGroupBytes);
          x += 8;
        } else {
          if (uint64_t(address) + kElement <= mirror_bytes) std::memcpy(physical + address, row + size_t(x) * kElement, kElement);
          ++x;
        }
      }
    }
  }
}

// 2-byte elements as WriteSmall<1> lays them out, the 5-bit fields exchanged and the byte order applied: 8 at a time
// (one shuffle) from an x that is a multiple of 8, else in pairs from an even x, else one.
ANY360_SSSE3 void WriteBackShorts(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w) {
  const __m128i mask = _mm_load_si128(reinterpret_cast<const __m128i*>(kShuffles[ShuffleIndex(w)]));
  const bool exchange = w.exchange_5_bit_fields, pairs = PairsSwapped(w);
  const __m128i five = _mm_set1_epi16(0x1F), kept = _mm_set1_epi16(int16_t(0x83E0));
  for (uint32_t y = 0; y < w.height; ++y) {
    const uint32_t ty = w.y + y;
    const uint32_t* place = kSmall.offsets[1][ty & 31];
    const uint8_t* row = src + size_t(y) * w.width * 2;
    for (uint32_t x = 0; x < w.width;) {
      const uint32_t tx = w.x + x;
      const uint32_t tile = w.base + uint32_t(TiledOffset2D(int32_t(tx & ~31u), int32_t(ty), w.pitch, 1)) - place[0];
      const uint32_t end = std::min(w.width, x + (32 - (tx & 31)));
      while (x < end) {
        const uint32_t ux = w.x + x;
        const uint32_t address = tile + place[ux & 31];
        const uint8_t* from = row + size_t(x) * 2;
        if ((ux & 7) == 0 && x + 8 <= end && uint64_t(address) + 16 <= mirror_bytes) {
          __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(from));
          if (exchange) {
            v = _mm_or_si128(_mm_and_si128(v, kept),
                             _mm_or_si128(_mm_slli_epi16(_mm_and_si128(v, five), 10), _mm_and_si128(_mm_srli_epi16(v, 10), five)));
          }
          _mm_storeu_si128(reinterpret_cast<__m128i*>(physical + address), Shuffle(v, mask));
          x += 8;
          continue;
        }
        uint16_t v[2];
        std::memcpy(v, from, 2);
        if (exchange) v[0] = ExchangeFields(v[0]);
        if (pairs && (ux & 1) == 0 && x + 1 < end) {
          std::memcpy(&v[1], from + 2, 2);
          if (exchange) v[1] = ExchangeFields(v[1]);
          const uint32_t word = GpuSwap(uint32_t(v[0]) | uint32_t(v[1]) << 16, Endian(w.endian));
          for (uint32_t i = 0; i < 2; ++i) {
            const uint16_t half = uint16_t(word >> (16 * i));
            if (uint64_t(address) + 2 * i + 2 <= mirror_bytes) std::memcpy(physical + address + 2 * i, &half, 2);
          }
          x += 2;
          continue;
        }
        if (w.endian == 1) v[0] = std::byteswap(v[0]);
        if (uint64_t(address) + 2 <= mirror_bytes) std::memcpy(physical + address, v, 2);
        ++x;
      }
    }
  }
}

}  // namespace

void WriteTiledSmall(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w) {
  if (w.element == 2) {
    WriteSmall<1>(physical, mirror_bytes, src, w);
  } else {
    WriteSmall<0>(physical, mirror_bytes, src, w);
  }
}

void WriteBackTiledReference(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w) {
  if (w.element == 1) return WriteBackBytes(physical, mirror_bytes, src, w, false);
  if (w.element == 2) return WriteBackShortsReference(physical, mirror_bytes, src, w);
  const uint32_t element = w.element, bpp_log2 = element == 8 ? 3 : 2;
  // 16 bytes of a tiled row are contiguous from an x aligned to their element count (4 of 4 bytes, 2 of 8): one
  // tiled offset and one shuffle for them.
  const uint32_t group = 16 / element;
  const __m128i mask = _mm_load_si128(reinterpret_cast<const __m128i*>(kShuffles[ShuffleIndex(w)]));
  for (uint32_t y = 0; y < w.height; ++y) {
    const uint8_t* row = src + size_t(y) * w.width * element;
    const uint8_t* stencil_row = w.stencil ? w.stencil + size_t(y) * w.width : nullptr;
    for (uint32_t x = 0; x < w.width;) {
      const uint32_t tx = w.x + x;
      const uint32_t address = w.base + uint32_t(TiledOffset2D(int32_t(tx), int32_t(w.y + y), w.pitch, bpp_log2));
      if (tx % group == 0 && x + group <= w.width) {
        alignas(16) uint8_t bytes[16];
        if (w.depth) {
          for (uint32_t i = 0; i < 4; ++i) {
            const uint32_t word = DepthWord(w, row + size_t(x + i) * 4, stencil_row ? stencil_row[x + i] : 0);
            std::memcpy(bytes + 4 * i, &word, 4);
          }
        } else {
          const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + size_t(x) * element));
          _mm_store_si128(reinterpret_cast<__m128i*>(bytes), Shuffle(v, mask));
        }
        if (uint64_t(address) + 16 <= mirror_bytes) std::memcpy(physical + address, bytes, 16);
        x += group;
        continue;
      }
      WriteOne(physical, mirror_bytes, row + size_t(x) * element, address, w, stencil_row ? stencil_row[x] : 0);
      ++x;
    }
  }
}

namespace {

// Four depth values (floats as the GPU leaves them) as the guest's depth words, before the byte order: what
// FastDepthWord computes, four at a time. False when a float24 value needs FloatTo20e4's denormal path (below
// 2^-14, not zero): the caller converts that group one by one.
ANY360_SSSE3 inline bool DepthWords4(__m128 value, bool float24, __m128i& words) {
  if (float24) {
    __m128i f = _mm_castps_si128(value);
    const __m128i zero = _mm_or_si128(_mm_cmpgt_epi32(_mm_set1_epi32(1), f),  // negative or zero
                                      _mm_cmpgt_epi32(f, _mm_set1_epi32(0x7F800000)));  // NaN
    const __m128i big = _mm_cmpgt_epi32(f, _mm_set1_epi32(0x3FFFFFF8));
    f = _mm_or_si128(_mm_and_si128(big, _mm_set1_epi32(0x3FFFFFF8)), _mm_andnot_si128(big, f));
    const __m128i tiny = _mm_andnot_si128(zero, _mm_cmpgt_epi32(_mm_set1_epi32(0x38800000), f));
    if (_mm_movemask_epi8(tiny)) return false;
    f = _mm_add_epi32(f, _mm_set1_epi32(int32_t(0xC8000000u)));
    f = _mm_add_epi32(f, _mm_add_epi32(_mm_set1_epi32(3), _mm_and_si128(_mm_srli_epi32(f, 3), _mm_set1_epi32(1))));
    f = _mm_and_si128(_mm_srli_epi32(f, 3), _mm_set1_epi32(0xFFFFFF));
    words = _mm_slli_epi32(_mm_andnot_si128(zero, f), 8);
    return true;
  }
  // Clamped to [0, 1] (a NaN to 0, as lround leaves it: shifted out), scaled in float as the scalar path does, then
  // rounded half away from zero (the scalar path adds 0.5 in double): below 0.5 the result is 0 (adding 0.5 in float
  // would round the largest of them, 0.5 - 2^-25, up to 1); from 0.5 to 2^23 adding 0.5 in float is exact; at and
  // above 2^23 the value is already whole.
  const __m128 clamped = _mm_min_ps(_mm_max_ps(value, _mm_setzero_ps()), _mm_set1_ps(1.0f));
  const __m128 scaled = _mm_mul_ps(clamped, _mm_set1_ps(float(0xFFFFFF)));
  const __m128 add = _mm_and_ps(_mm_cmpge_ps(scaled, _mm_set1_ps(0.5f)), _mm_cmplt_ps(scaled, _mm_set1_ps(8388608.0f)));
  const __m128 rounded = _mm_add_ps(scaled, _mm_and_ps(add, _mm_set1_ps(0.5f)));
  words = _mm_slli_epi32(_mm_cvttps_epi32(rounded), 8);
  return true;
}

// One 16-byte group: four depth words (their stencil bytes at `stencil`, or 0) or the colour bytes, in the
// destination's byte order.
template <bool kDepth>
ANY360_SSSE3 inline void WriteGroup(uint8_t* to, const uint8_t* from, const WriteBack& w, __m128i mask,
                                    const uint8_t* stencil = nullptr) {
  if (kDepth) {
    __m128i words;
    if (!DepthWords4(_mm_loadu_ps(reinterpret_cast<const float*>(from)), w.float24, words)) {
      uint32_t scalar[4];
      for (uint32_t i = 0; i < 4; ++i) scalar[i] = FastDepthWord(w, from + 4 * i, stencil ? stencil[i] : 0);
      std::memcpy(to, scalar, 16);
      return;
    }
    if (stencil) {
      int32_t four;
      std::memcpy(&four, stencil, 4);
      const __m128i zero = _mm_setzero_si128();
      words = _mm_or_si128(words, _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(four), zero), zero));
    }
    _mm_storeu_si128(reinterpret_cast<__m128i*>(to), _mm_shuffle_epi8(words, mask));
  } else {
    _mm_storeu_si128(reinterpret_cast<__m128i*>(to),
                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(from)), mask));
  }
}

// A row's whole 32-element spans: the span's 16-byte groups at the row's table offsets, unrolled. Two rows at once
// (an even row and the next): a 64-byte line of the tiling holds 8 elements (4 of 8 bytes) of both, so writing their
// groups in turn fills each line with consecutive stores instead of revisiting it a row later.
template <uint32_t kGroups, bool kDepth>
ANY360_SSSE3 inline void WriteSpan(uint8_t* to, const uint8_t* from, const uint32_t* table, const WriteBack& w, __m128i mask,
                                   const uint8_t* stencil) {
  for (uint32_t g = 0; g < kGroups; ++g) {
    WriteGroup<kDepth>(to + table[g], from + 16 * g, w, mask, kDepth && stencil ? stencil + 4 * g : nullptr);
  }
}
// TiledOffset2D splits into a part of (x mod 32, y mod 32) and the macro tile's: offset(x, y) = Low(x mod 32, y mod 32)
// + ((y / 32) x (pitch rounded up to 32) / 32 + x / 32) << (log2 bytes + 10). The macro part is a multiple of 0x200
// before the bit moves, which carry it whole (shifted left by 3). Low is TiledOffset2D's formula with x, y < 32.
constexpr uint32_t TiledLow(uint32_t x, uint32_t y, uint32_t bpp_log2) {
  const uint32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bpp_log2;
  const uint32_t offset = ((micro & ~0xFu) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FFu) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) +
         (offset & 0x3F);
}
// A row's group offsets for each y mod 32: [0] 4-byte elements (8 groups), [1] 8-byte ones (16 groups); and the
// largest of each row (with the group's 16 bytes, the reach of a span past its start).
struct LowTables {
  uint32_t offsets[2][32][16];
  uint32_t reach[2][32];
};
constexpr LowTables MakeLowTables() {
  LowTables t{};
  for (uint32_t b = 0; b < 2; ++b) {
    const uint32_t group = b ? 2 : 4, groups = 32 / group;
    for (uint32_t y = 0; y < 32; ++y) {
      uint32_t most = 0;
      for (uint32_t g = 0; g < groups; ++g) {
        t.offsets[b][y][g] = TiledLow(g * group, y, b + 2);
        most = t.offsets[b][y][g] > most ? t.offsets[b][y][g] : most;
      }
      t.reach[b][y] = most + 16;
    }
  }
  return t;
}
constexpr LowTables kLow = MakeLowTables();

template <uint32_t kGroups, bool kDepth>
ANY360_SSSE3 inline void WriteSpans2(uint8_t* to, const uint8_t* from0, const uint8_t* from1, const uint32_t* table0,
                                     const uint32_t* table1, const WriteBack& w, __m128i mask, const uint8_t* stencil0,
                                     const uint8_t* stencil1) {
  for (uint32_t g = 0; g < kGroups; ++g) {
    WriteGroup<kDepth>(to + table0[g], from0 + 16 * g, w, mask, kDepth && stencil0 ? stencil0 + 4 * g : nullptr);
    WriteGroup<kDepth>(to + table1[g], from1 + 16 * g, w, mask, kDepth && stencil1 ? stencil1 + 4 * g : nullptr);
  }
}

// A row pair's (or a row's) whole spans in one loop, the destination a span step and the source a span further each
// turn. A function of its own with the helpers' target, so they inline into it (a lambda in WriteBackTiled would not
// carry the target and called them a span at a time, ~3 cycles a 64-byte line). With a limit, spans whose reach
// passes the end of memory are skipped (the caller writes those group by group).
template <uint32_t kGroups, bool kDepth, bool kPair>
ANY360_SSSE3 void WriteSpanRun(uint8_t* to, const uint8_t* from0, const uint8_t* from1, const uint32_t* table0,
                               const uint32_t* table1, uint32_t spans, uint32_t span_step, uint64_t limit,
                               const WriteBack& w, __m128i mask, const uint8_t* stencil0 = nullptr,
                               const uint8_t* stencil1 = nullptr) {
  constexpr size_t kSpanBytes = size_t(kGroups) * 16;
  // A depth span's 32 words take 32 stencil bytes.
  for (uint32_t i = 0; i < spans; ++i, to += span_step, from0 += kSpanBytes, from1 += kSpanBytes) {
    if (uint64_t(i) * span_step >= limit) break;
    const uint8_t* s0 = stencil0 ? stencil0 + size_t(i) * 32 : nullptr;
    const uint8_t* s1 = stencil1 ? stencil1 + size_t(i) * 32 : nullptr;
    if constexpr (kPair) {
      WriteSpans2<kGroups, kDepth>(to, from0, from1, table0, table1, w, mask, s0, s1);
    } else {
      WriteSpan<kGroups, kDepth>(to, from0, table0, w, mask, s0);
    }
  }
}

#if defined(__clang__) || defined(__GNUC__)
#define ANY360_AVX2 __attribute__((target("avx2")))
#else
#define ANY360_AVX2
#endif

// DepthWords4 on eight values.
ANY360_AVX2 inline bool DepthWords8(__m256 value, bool float24, __m256i& words) {
  if (float24) {
    __m256i f = _mm256_castps_si256(value);
    const __m256i zero = _mm256_or_si256(_mm256_cmpgt_epi32(_mm256_set1_epi32(1), f),
                                         _mm256_cmpgt_epi32(f, _mm256_set1_epi32(0x7F800000)));
    const __m256i big = _mm256_cmpgt_epi32(f, _mm256_set1_epi32(0x3FFFFFF8));
    f = _mm256_or_si256(_mm256_and_si256(big, _mm256_set1_epi32(0x3FFFFFF8)), _mm256_andnot_si256(big, f));
    const __m256i tiny = _mm256_andnot_si256(zero, _mm256_cmpgt_epi32(_mm256_set1_epi32(0x38800000), f));
    if (_mm256_movemask_epi8(tiny)) return false;
    f = _mm256_add_epi32(f, _mm256_set1_epi32(int32_t(0xC8000000u)));
    f = _mm256_add_epi32(f, _mm256_add_epi32(_mm256_set1_epi32(3), _mm256_and_si256(_mm256_srli_epi32(f, 3), _mm256_set1_epi32(1))));
    f = _mm256_and_si256(_mm256_srli_epi32(f, 3), _mm256_set1_epi32(0xFFFFFF));
    words = _mm256_slli_epi32(_mm256_andnot_si256(zero, f), 8);
    return true;
  }
  const __m256 clamped = _mm256_min_ps(_mm256_max_ps(value, _mm256_setzero_ps()), _mm256_set1_ps(1.0f));
  const __m256 scaled = _mm256_mul_ps(clamped, _mm256_set1_ps(float(0xFFFFFF)));
  const __m256 add = _mm256_and_ps(_mm256_cmp_ps(scaled, _mm256_set1_ps(0.5f), _CMP_GE_OQ),
                                   _mm256_cmp_ps(scaled, _mm256_set1_ps(8388608.0f), _CMP_LT_OQ));
  const __m256 rounded = _mm256_add_ps(scaled, _mm256_and_ps(add, _mm256_set1_ps(0.5f)));
  words = _mm256_slli_epi32(_mm256_cvttps_epi32(rounded), 8);
  return true;
}

// Two consecutive depth groups of a row (32 source bytes, 8 stencil bytes or none) to their two destinations.
ANY360_AVX2 inline void WriteDepthGroups2(uint8_t* to0, uint8_t* to1, const uint8_t* from, const WriteBack& w, __m256i mask,
                                          const uint8_t* stencil) {
  __m256i words;
  if (!DepthWords8(_mm256_loadu_ps(reinterpret_cast<const float*>(from)), w.float24, words)) {
    uint32_t scalar[8];
    for (uint32_t i = 0; i < 8; ++i) scalar[i] = FastDepthWord(w, from + 4 * i, stencil ? stencil[i] : 0);
    std::memcpy(to0, scalar, 16);
    std::memcpy(to1, scalar + 4, 16);
    return;
  }
  if (stencil) {
    words = _mm256_or_si256(words, _mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(stencil))));
  }
  words = _mm256_shuffle_epi8(words, mask);
  _mm_storeu_si128(reinterpret_cast<__m128i*>(to0), _mm256_castsi256_si128(words));
  _mm_storeu_si128(reinterpret_cast<__m128i*>(to1), _mm256_extracti128_si256(words, 1));
}

// WriteSpanRun for depth (8 groups a span), two groups a step.
template <bool kPair>
ANY360_AVX2 void WriteDepthSpanRunAvx2(uint8_t* to, const uint8_t* from0, const uint8_t* from1, const uint32_t* table0,
                                       const uint32_t* table1, uint32_t spans, uint32_t span_step, uint64_t limit,
                                       const WriteBack& w, __m128i mask128, const uint8_t* stencil0,
                                       const uint8_t* stencil1) {
  const __m256i mask = _mm256_broadcastsi128_si256(mask128);
  for (uint32_t i = 0; i < spans; ++i, to += span_step, from0 += 128, from1 += 128) {
    if (uint64_t(i) * span_step >= limit) break;
    const uint8_t* s0 = stencil0 ? stencil0 + size_t(i) * 32 : nullptr;
    const uint8_t* s1 = stencil1 ? stencil1 + size_t(i) * 32 : nullptr;
    for (uint32_t g = 0; g < 8; g += 2) {
      WriteDepthGroups2(to + table0[g], to + table0[g + 1], from0 + 16 * g, w, mask, s0 ? s0 + 4 * g : nullptr);
      if constexpr (kPair) {
        WriteDepthGroups2(to + table1[g], to + table1[g + 1], from1 + 16 * g, w, mask, s1 ? s1 + 4 * g : nullptr);
      }
    }
  }
}

}  // namespace

// The tiled offset of (x, y) is that of (x mod 32, y) plus (x / 32) << (log2 bytes + 10): the 32-element step of the
// macro tile lands in the offset's bits from 9 up (log2 bytes 2 or 3), which the tiling moves as a whole (shifted
// left by 3), and nothing else depends on x / 32. So a row's offsets are one table of the 16-byte groups of the
// first 32 elements (8 groups of 4-byte elements, 16 of 8-byte ones) and a step a span. A row's whole spans go
// unrolled over the table with one bounds check a span, two rows at a time (WriteSpans2); depth is converted four
// values at a time (DepthWords4), whole spans of it eight with AVX2 (kAvx2Depth: `w.depth` only).
template <bool kAvx2Depth>
ANY360_SSSE3 static void WriteBackRows(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w) {
  const uint32_t element = w.element, bpp_log2 = element == 8 ? 3 : 2;
  const uint32_t group = 16 / element, groups_a_span = 32 / group;
  const uint32_t span_step = 1u << (bpp_log2 + 10);
  // Depth words take Endian128's 32-bit orders (1-3) and nothing else.
  const __m128i mask = _mm_load_si128(reinterpret_cast<const __m128i*>(
      kShuffles[w.depth ? (w.endian <= 3 ? w.endian : 0) : ShuffleIndex(w)]));
  // A row's parts, the same for every row: elements alone [0, a), groups [a, b), whole spans [b, c), groups [c, d),
  // elements alone [d, width).
  const uint32_t a = std::min(w.width, (group - w.x % group) % group);
  uint32_t b = a;
  while (b + group <= w.width && ((w.x + b) & 31) != 0) b += group;
  const uint32_t c = ((w.x + b) & 31) == 0 ? b + (w.width - b) / 32 * 32 : b;
  const uint32_t d = c + (w.width - c) / group * group;
  const uint32_t b_index = element == 8 ? 1 : 0;
  const uint32_t macro_row = ((w.pitch + 31) / 32) << (bpp_log2 + 10);  // a row of macro tiles (32 rows)
  for (uint32_t y = 0; y < w.height;) {
    const uint32_t rows = y + 1 < w.height && ((w.y + y) & 1) == 0 ? 2 : 1;
    const uint32_t row_base = w.base + ((w.y + y) >> 5) * macro_row;  // both rows of a pair: the same 32 rows
    const uint32_t* table[2];
    const uint8_t* row[2];
    const uint8_t* stencil_row[2] = {};
    uint32_t reach = 0;
    for (uint32_t r = 0; r < rows; ++r) {
      table[r] = kLow.offsets[b_index][(w.y + y + r) & 31];
      reach = std::max(reach, kLow.reach[b_index][(w.y + y + r) & 31]);
      row[r] = src + size_t(y + r) * w.width * element;
      if (w.depth && w.stencil) stencil_row[r] = w.stencil + size_t(y + r) * w.width;
    }
    // Whether a span of the row passes the end of memory: then the spans go group by group, each checked.
    const bool spans_checked = c > b && uint64_t(row_base) + ((w.x + c - 32) >> 5) * span_step + reach > mirror_bytes;
    for (uint32_t r = 0; r < rows; ++r) {
      const uint32_t ty = (w.y + y + r) & 31;
      const auto one = [&](uint32_t x) {
        const uint32_t tx = w.x + x;
        WriteOne<true>(physical, mirror_bytes, row[r] + size_t(x) * element,
                       row_base + (tx >> 5) * span_step + TiledLow(tx & 31, ty, bpp_log2), w,
                       stencil_row[r] ? stencil_row[r][x] : 0);
      };
      const auto group_at = [&](uint32_t x) {
        const uint32_t tx = w.x + x;
        const uint32_t address = row_base + table[r][(tx & 31) / group] + (tx >> 5) * span_step;
        if (uint64_t(address) + 16 > mirror_bytes) return;
        if (w.depth) {
          WriteGroup<true>(physical + address, row[r] + size_t(x) * element, w, mask,
                           stencil_row[r] ? stencil_row[r] + x : nullptr);
        } else {
          WriteGroup<false>(physical + address, row[r] + size_t(x) * element, w, mask);
        }
      };
      for (uint32_t x = 0; x < a; ++x) one(x);
      for (uint32_t x = a; x < b; x += group) group_at(x);
      for (uint32_t x = c; x < d; x += group) group_at(x);
      for (uint32_t x = d; x < w.width; ++x) one(x);
      if (spans_checked) {
        for (uint32_t x = b; x < c; x += 32) {
          if (uint64_t(row_base) + ((w.x + x) >> 5) * span_step + reach > mirror_bytes) {
            for (uint32_t g = 0; g < 32; g += group) group_at(x + g);
          }
        }
      }
    }
    // The whole spans, in one WriteSpanRun loop for the case (depth or colour, 4- or 8-byte elements, a pair or one row).
    if (c > b) {
      // Spans that fit: all, or (when the last passes the end of memory) those before the first that does not;
      // span starts rise, so the ones that fit come first. The rest went group by group above.
      uint8_t* to = physical + row_base + ((w.x + b) >> 5) * span_step;
      const uint32_t spans = (c - b) / 32;
      uint64_t limit = UINT64_MAX;
      if (spans_checked) {
        const uint64_t start = uint64_t(to - physical);
        limit = start + reach <= mirror_bytes ? (uint64_t(mirror_bytes) - reach - start) / span_step * span_step + 1 : 0;
      }
      const uint32_t* t0 = table[0];
      const uint32_t* t1 = rows == 2 ? table[1] : table[0];
      const uint8_t* r0 = row[0] + size_t(b) * element;
      const uint8_t* r1 = (rows == 2 ? row[1] : row[0]) + size_t(b) * element;
      if (w.depth) {  // 4-byte elements only
        const uint8_t* s0 = stencil_row[0] ? stencil_row[0] + b : nullptr;
        const uint8_t* s1 = rows == 2 && stencil_row[1] ? stencil_row[1] + b : s0;
        if constexpr (kAvx2Depth) {
          if (rows == 2) WriteDepthSpanRunAvx2<true>(to, r0, r1, t0, t1, spans, span_step, limit, w, mask, s0, s1);
          else WriteDepthSpanRunAvx2<false>(to, r0, r1, t0, t1, spans, span_step, limit, w, mask, s0, s1);
        } else if (rows == 2) WriteSpanRun<8, true, true>(to, r0, r1, t0, t1, spans, span_step, limit, w, mask, s0, s1);
        else WriteSpanRun<8, true, false>(to, r0, r1, t0, t1, spans, span_step, limit, w, mask, s0, s1);
      } else if (group == 4) {
        if (rows == 2) WriteSpanRun<8, false, true>(to, r0, r1, t0, t1, spans, span_step, limit, w, mask);
        else WriteSpanRun<8, false, false>(to, r0, r1, t0, t1, spans, span_step, limit, w, mask);
      } else {
        if (rows == 2) WriteSpanRun<16, false, true>(to, r0, r1, t0, t1, spans, span_step, limit, w, mask);
        else WriteSpanRun<16, false, false>(to, r0, r1, t0, t1, spans, span_step, limit, w, mask);
      }
    }
    y += rows;
  }
}

void WriteBackTiledSimd(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w,
                        xdk::HostSimd simd) {
  if (w.element == 1) return WriteSmall<0>(physical, mirror_bytes, src, w);
  if (w.element == 2) return WriteBackShorts(physical, mirror_bytes, src, w);
  if (w.depth && xdk::UseAvx2(simd)) return WriteBackRows<true>(physical, mirror_bytes, src, w);
  WriteBackRows<false>(physical, mirror_bytes, src, w);
}

void WriteBackTiled(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w) {
  WriteBackTiledSimd(physical, mirror_bytes, src, w, xdk::HostSimd::kAuto);
}

}  // namespace any360::gfx::vk
