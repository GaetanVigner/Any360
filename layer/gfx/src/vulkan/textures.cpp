#include "any360/gfx/vulkan/textures.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <bit>
#include <cstdio>
#include <cstring>
#include <span>
#include <thread>

#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif

namespace any360::gfx::vk {

namespace {
// Xenos swizzle codes.
constexpr uint32_t Swizzle(uint32_t x, uint32_t y, uint32_t z, uint32_t w) { return x | y << 3 | z << 6 | w << 9; }
constexpr uint32_t kRGBA = Swizzle(0, 1, 2, 3), kRRRR = Swizzle(0, 0, 0, 0), kRGGG = Swizzle(0, 1, 1, 1),
                   kRGBB = Swizzle(0, 1, 2, 2);

// Byte orders as 16-byte shuffles (each 32-bit word): none, 8 in 16, 8 in 32, 16 in 32.
alignas(16) constexpr uint8_t kWordShuffles[4][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14},
    {3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12}, {2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13}};
// SSSE3's byte shuffle (every x86-64 CPU this runs on has it; the build targets the baseline).
#if defined(__clang__) || defined(__GNUC__)
__attribute__((target("ssse3")))
#endif
__m128i ShuffleBytes(__m128i v, __m128i mask) {
  return _mm_shuffle_epi8(v, mask);
}

uint32_t Swap(uint32_t v, uint32_t endian) {
  switch (endian) {
    case 1: return ((v << 8) & 0xFF00FF00) | ((v >> 8) & 0x00FF00FF);  // 8 in 16
    case 2: return std::byteswap(v);                                     // 8 in 32
    case 3: return (v >> 16) | (v << 16);                                // 16 in 32
    default: return v;
  }
}

#if defined(__clang__) || defined(__GNUC__)
#define ANY360_SSSE3 __attribute__((target("ssse3")))
#else
#define ANY360_SSSE3
#endif

// One tiled 2D row of a level into host order (the grouped path of TextureCache::LoadLevel). A tiled offset splits
// into its 32x32-block macro tile's part and the block's place in the tile, T(32 mx + xi, y) = T(32 mx, y) -
// T(0, y & 31) + T(xi, y & 31), their bits never overlapping (gfx_texture_load_tests checks it exhaustively); the place
// in the tile depends on neither the pitch nor the tile, so `pattern` holds it for the row's group starts (TilePattern,
// once a level), and from 4-byte blocks up the macro part grows by 1 << (bpb_log2 + 10) a tile along the row (its bits
// above the low 9, shifted by 3). Each group (16 bytes of 4, 8 or 16-byte blocks, 8 blocks of 2 or 1 byte) is one load,
// one byte shuffle and one store; a tile wholly in the row and the mirrored memory goes without checks. Returns the
// blocks done from the row's start: it stops where a group would leave the row or the mirrored memory, the caller going
// on block by block (the same bytes as before: guest memory read at the same addresses, in 32-bit arithmetic as there).
struct TilePattern {
  uint32_t group = 0, groups = 0;
  uint32_t offsets[32][32];  // [y & 31][group]: T(group * size, y & 31)
  uint32_t max[32];          // [y & 31]: the largest of the row's
  explicit TilePattern(uint32_t bpb_log2) {
    const uint32_t bpb = 1u << bpb_log2;
    group = bpb >= 4 ? 16 / bpb : 8, groups = 32 / group;
    for (uint32_t y = 0; y < 32; ++y) {
      max[y] = 0;
      for (uint32_t g = 0; g < groups; ++g) {
        offsets[y][g] = uint32_t(TiledOffset2D(int32_t(g * group), int32_t(y), 32, bpb_log2));
        max[y] = std::max(max[y], offsets[y][g]);
      }
    }
  }
};

template <bool kWide>
ANY360_SSSE3 inline void UntileGroup(const uint8_t* source, uint8_t* out, __m128i mask) {
  const __m128i v = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(source)), mask);
  if constexpr (kWide) {
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out), v);
  } else {
    _mm_storel_epi64(reinterpret_cast<__m128i*>(out), v);
  }
}

// A tiled row's whole groups, a tile row at a time; returns the blocks done (the caller does the rest block by block).
// The tile bases step: T(32 (m + P), y) = T(32 m, y) + P << (bpb_log2 + 10), P = 4 tiles of 1-byte blocks, 2 of 2-byte, 1
// above (the macro tile index's low bits land in the offset's bank bits below 4 bytes a block); one TiledOffset2D for
// each of the row's first P tiles only.
template <bool kWide, uint32_t kGroups>
ANY360_SSSE3 uint32_t UntileRowT(const uint8_t* physical, uint32_t mirror_bytes, uint32_t slice_address, uint32_t ty,
                                 uint32_t px, uint32_t bw, uint32_t pitch, uint32_t bpb_log2, const TilePattern& tp,
                                 __m128i mask, uint8_t* row) {
  constexpr uint32_t group = 32 / kGroups;
  const uint32_t bpb = 1u << bpb_log2, group_bytes = group * bpb;
  if (px % group) return 0;
  const uint32_t* pattern = tp.offsets[ty & 31];
  const uint32_t pattern_max = tp.max[ty & 31];
  const uint32_t period_mask = bpb_log2 >= 2 ? 0 : (4u >> bpb_log2) - 1, tile_step = 1u << (bpb_log2 + 10);
  uint32_t ring[4], ring_mx[4] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
  uint32_t x = 0;
  while (x + group <= bw) {
    const uint32_t tx = x + px, mx = tx >> 5, slot = mx & period_mask;
    uint32_t tile;
    if (ring_mx[slot] != UINT32_MAX) {
      tile = ring[slot] + (mx - ring_mx[slot]) * tile_step;
    } else {
      tile = slice_address + uint32_t(TiledOffset2D(int32_t(tx & ~31u), int32_t(ty), pitch, bpb_log2)) - pattern[0];
    }
    ring[slot] = tile, ring_mx[slot] = mx;
    uint32_t g = (tx & 31) / group;
    if (g == 0 && x + 32 <= bw && uint64_t(tile) + pattern_max + 16 <= mirror_bytes && tile + pattern_max >= tile) {
      // The whole tile row: no checks.
      uint8_t* out = row + size_t(x) * bpb;
#pragma clang loop unroll(full)
      for (uint32_t k = 0; k < kGroups; ++k) UntileGroup<kWide>(physical + uint32_t(tile + pattern[k]), out + k * group_bytes, mask);
      x += 32;
      continue;
    }
    for (; g < kGroups && x + group <= bw; ++g, x += group) {
      const uint32_t address = tile + pattern[g];
      if (uint64_t(address) + 16 > mirror_bytes) return x;
      UntileGroup<kWide>(physical + address, row + size_t(x) * bpb, mask);
    }
  }
  return x;
}

uint32_t UntileRow(const uint8_t* physical, uint32_t mirror_bytes, uint32_t slice_address, uint32_t ty, uint32_t px,
                   uint32_t bw, uint32_t pitch, uint32_t bpb_log2, const TilePattern& tp, __m128i mask, uint8_t* row) {
  switch (bpb_log2) {
    case 0: return UntileRowT<false, 4>(physical, mirror_bytes, slice_address, ty, px, bw, pitch, 0, tp, mask, row);
    case 1: return UntileRowT<true, 4>(physical, mirror_bytes, slice_address, ty, px, bw, pitch, 1, tp, mask, row);
    case 2: return UntileRowT<true, 8>(physical, mirror_bytes, slice_address, ty, px, bw, pitch, 2, tp, mask, row);
    case 3: return UntileRowT<true, 16>(physical, mirror_bytes, slice_address, ty, px, bw, pitch, 3, tp, mask, row);
    default: return UntileRowT<true, 32>(physical, mirror_bytes, slice_address, ty, px, bw, pitch, 4, tp, mask, row);
  }
}

// A linear row's whole 16-byte steps into host order (the rows path of LoadLevel); returns the bytes done.
ANY360_SSSE3 uint32_t SwapRow(const uint8_t* physical, uint32_t mirror_bytes, uint32_t start, uint32_t row_bytes,
                              __m128i mask, uint8_t* row) {
  uint32_t i = 0;
  for (; i + 16 <= row_bytes && uint64_t(start) + i + 16 <= mirror_bytes; i += 16) {
    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(physical + start + i));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(row + i), _mm_shuffle_epi8(v, mask));
  }
  return i;
}

// 16-bit texel conversions, 8 texels a step (SSE2) and the rest one by one: the same bits as the scalar forms.
template <typename Vector, typename Scalar>
void Convert16(std::vector<uint8_t>& blocks, Vector vector, Scalar scalar) {
  size_t i = 0;
  for (; i + 16 <= blocks.size(); i += 16) {
    __m128i* p = reinterpret_cast<__m128i*>(&blocks[i]);
    _mm_storeu_si128(p, vector(_mm_loadu_si128(p)));
  }
  for (; i + 2 <= blocks.size(); i += 2) {
    uint16_t v;
    std::memcpy(&v, &blocks[i], 2);
    v = scalar(v);
    std::memcpy(&blocks[i], &v, 2);
  }
}

VkComponentSwizzle Component(uint32_t code) {
  switch (code) {
    case 0: return VK_COMPONENT_SWIZZLE_R;
    case 1: return VK_COMPONENT_SWIZZLE_G;
    case 2: return VK_COMPONENT_SWIZZLE_B;
    case 3: return VK_COMPONENT_SWIZZLE_A;
    case 4: return VK_COMPONENT_SWIZZLE_ZERO;
    default: return VK_COMPONENT_SWIZZLE_ONE;
  }
}

VkSamplerAddressMode AddressMode(uint32_t clamp) {
  switch (clamp) {
    case 0: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case 1: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case 2: case 4: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;  // halfway: edge until the halfway rule is done
    case 6: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;  // the mirror-once modes (core only from Vulkan 1.2 features)
  }
}

// A content hash of guest memory (a texture is hashed whenever it may have changed). Eight 64-bit lanes, 64 bytes a
// step, as XXH3 accumulates: each 8-byte word w of a step, k = w ^ secret, adds lo32(k) * hi32(k) to its own lane and w
// itself to its neighbour (lane ^ 1), so a change of any one word always changes the neighbour lane by exactly its
// difference; then each lane mixed (bijective) and folded with the length, the last bytes FNV-folded in. The AVX2 and
// SSE2 forms give the same hash (gfx_texture_load_tests checks them against each other); bound by reading the bytes.
constexpr uint64_t kHashSecret[8] = {0xBE4BA423396CFEB8ull, 0x1CAD21F72C81017Cull, 0xDB979083E96DD4DEull,
                                     0x1F67B3B7A4A44072ull, 0x78E5C0CC4EE679CBull, 0x2172FFCC7DD05A82ull,
                                     0x8E2443F7744608B8ull, 0x4C263A81E69035E0ull};

uint64_t HashFinish(const uint64_t (&lanes)[8], const uint8_t* tail, size_t tail_bytes, size_t size) {
  uint64_t hash = size * 0x9E3779B97F4A7C15ull;
  for (uint64_t lane : lanes) {
    lane ^= lane >> 33, lane *= 0xFF51AFD7ED558CCDull, lane ^= lane >> 29;
    hash = (hash ^ lane) * 0xC4CEB9FE1A85EC53ull;
  }
  for (size_t i = 0; i < tail_bytes; ++i) hash = (hash ^ tail[i]) * 0x100000001B3ull;
  hash ^= hash >> 32, hash *= 0xD6E8FEB86659FD93ull, hash ^= hash >> 32;
  return hash;
}

uint64_t HashMemorySse2(const uint8_t* data, size_t size) {
  __m128i acc[4], secret[4];
  for (int i = 0; i < 4; ++i) {
    acc[i] = _mm_setzero_si128();
    secret[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(kHashSecret + 2 * i));
  }
  size_t at = 0;
  for (; at + 64 <= size; at += 64) {
    for (int i = 0; i < 4; ++i) {
      const __m128i w = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + at + 16 * i));
      const __m128i k = _mm_xor_si128(w, secret[i]);
      const __m128i product = _mm_mul_epu32(k, _mm_srli_epi64(k, 32));
      acc[i] = _mm_add_epi64(acc[i], _mm_add_epi64(product, _mm_shuffle_epi32(w, _MM_SHUFFLE(1, 0, 3, 2))));
    }
  }
  alignas(16) uint64_t lanes[8];
  for (int i = 0; i < 4; ++i) _mm_store_si128(reinterpret_cast<__m128i*>(lanes + 2 * i), acc[i]);
  return HashFinish(lanes, data + at, size - at, size);
}

#if defined(__clang__) || defined(__GNUC__)
#define ANY360_AVX2 __attribute__((target("avx2")))
#else
#define ANY360_AVX2
#endif
ANY360_AVX2 inline __m256i HashStep(__m256i acc, __m256i w, __m256i secret) {
  const __m256i k = _mm256_xor_si256(w, secret);
  const __m256i product = _mm256_mul_epu32(k, _mm256_srli_epi64(k, 32));
  return _mm256_add_epi64(acc, _mm256_add_epi64(product, _mm256_shuffle_epi32(w, _MM_SHUFFLE(1, 0, 3, 2))));
}

ANY360_AVX2 uint64_t HashMemoryAvx2(const uint8_t* data, size_t size) {
  const __m256i secret0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(kHashSecret));
  const __m256i secret1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(kHashSecret + 4));
  __m256i acc0 = _mm256_setzero_si256(), acc1 = _mm256_setzero_si256();
  size_t at = 0;
  for (; at + 64 <= size; at += 64) {
    acc0 = HashStep(acc0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(data + at)), secret0);
    acc1 = HashStep(acc1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(data + at + 32)), secret1);
  }
  alignas(32) uint64_t lanes[8];
  _mm256_store_si256(reinterpret_cast<__m256i*>(lanes), acc0);
  _mm256_store_si256(reinterpret_cast<__m256i*>(lanes + 4), acc1);
  return HashFinish(lanes, data + at, size - at, size);
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((target("xsave")))
#endif
bool ProcessorHasAvx2() {
  int leaf[4] = {};
#if defined(_MSC_VER)
  __cpuidex(leaf, 0, 0);
  if (leaf[0] < 7) return false;
  __cpuidex(leaf, 1, 0);
  const bool os_avx = (leaf[2] & (1 << 27)) && (leaf[2] & (1 << 28));
  if (!os_avx || (_xgetbv(0) & 6) != 6) return false;
  __cpuidex(leaf, 7, 0);
  return leaf[1] & (1 << 5);
#else
  unsigned a, b, c, d;
  if (__get_cpuid_max(0, nullptr) < 7) return false;
  __cpuid_count(1, 0, a, b, c, d);
  if (!(c & (1u << 27)) || !(c & (1u << 28)) || (_xgetbv(0) & 6) != 6) return false;
  __cpuid_count(7, 0, a, b, c, d);
  return b & (1u << 5);
#endif
}

uint64_t HashMemory(const uint8_t* data, size_t size) {
  static const bool avx2 = ProcessorHasAvx2();
  return avx2 ? HashMemoryAvx2(data, size) : HashMemorySse2(data, size);
}
}  // namespace

uint64_t TextureMemoryHash(const uint8_t* data, size_t size, int path) {
  if (path == 0) return HashMemorySse2(data, size);
  if (path == 1) return ProcessorHasAvx2() ? HashMemoryAvx2(data, size) : HashMemorySse2(data, size);
  return HashMemory(data, size);
}

const TextureFormatInfo* GuestTextureFormat(uint32_t xenos_format) {
  // As the reference maps them (VulkanTextureCache::kBestHostFormats), for the formats a host image holds unchanged.
  static const TextureFormatInfo k8 = {VK_FORMAT_R8_UNORM, 1, 1, kRRRR, TextureFormatInfo::kNone, VK_FORMAT_R8_SNORM};
  static const TextureFormatInfo k8_8 = {VK_FORMAT_R8G8_UNORM, 2, 1, kRGGG, TextureFormatInfo::kNone, VK_FORMAT_R8G8_SNORM};
  static const TextureFormatInfo k8_8_8_8 = {VK_FORMAT_R8G8B8A8_UNORM, 4, 1, kRGBA, TextureFormatInfo::kNone,
                                             VK_FORMAT_R8G8B8A8_SNORM};
  static const TextureFormatInfo k5_6_5 = {VK_FORMAT_R5G6B5_UNORM_PACK16, 2, 1, kRGBB, TextureFormatInfo::kSwapRedBlue565};
  static const TextureFormatInfo k2_10_10_10 = {VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, 1, kRGBA};
  // 1:5:5:5 (red in the low bits, alpha the top bit) as A1R5G5B5 with red and blue exchanged; 4:4:4:4 (red in the
  // low nibble) as B4G4R4A4 read through a swizzle (red in its alpha nibble, green in its red, blue in its green,
  // alpha in its blue), the same bits.
  static const TextureFormatInfo k1_5_5_5 = {VK_FORMAT_A1R5G5B5_UNORM_PACK16, 2, 1, kRGBA, TextureFormatInfo::kSwapRedBlue1555};
  static const TextureFormatInfo k4_4_4_4 = {VK_FORMAT_B4G4R4A4_UNORM_PACK16, 2, 1, Swizzle(3, 0, 1, 2)};
  // 10:11:11 (red 11 bits, green 11, blue 10, from the low bits) and 11:11:10 (10, 11, 11) as 16-bit normalized
  // RGBA, as the reference converts them.
  // As the reference converts them: 6:5:5 (x 5 bits, y 5, z 6 from the low bits) into 5:6:5 with a red, blue,
  // green swizzle; DXT3A (a DXT3 alpha block) to 8-bit texels; CTX1 (two 8:8 end points and 2-bit indices) to 8:8
  // texels; the EXPAND formats' bits as half floats.
  static const TextureFormatInfo k6_5_5 = {VK_FORMAT_R5G6B5_UNORM_PACK16, 2, 1, Swizzle(0, 2, 1, 1), TextureFormatInfo::kRotate655};
  static const TextureFormatInfo kDxt3a = {VK_FORMAT_R8_UNORM, 8, 4, kRRRR, TextureFormatInfo::kDecodeDxt3a};
  static const TextureFormatInfo kDxt3aAs1111 = {VK_FORMAT_R8G8B8A8_UNORM, 8, 4, kRGBA,
                                                 TextureFormatInfo::kDecodeDxt3aAs1111};
  static const TextureFormatInfo kCtx1 = {VK_FORMAT_R8G8_UNORM, 8, 4, kRGGG, TextureFormatInfo::kDecodeCtx1};
  // 4:2:2 YUV, two texels a 32-bit block sharing their chroma: Cr_Y1_Cb_Y0 (bytes Y0, Cb, Y1, Cr, as Vulkan's
  // G8B8G8R8_422) and Y1_Cr_Y0_Cb (Cb, Y0, Cr, Y1, as B8G8R8G8_422), decoded to RGBA8 texels (Cr, Y, Cb, 1), as the
  // reference does where the 4:2:2 formats cannot be sampled.
  static const TextureFormatInfo kGbgr = {VK_FORMAT_R8G8B8A8_UNORM, 4, 2, kRGBB, TextureFormatInfo::kDecodeGbgr,
                                          VK_FORMAT_UNDEFINED, 1};
  static const TextureFormatInfo kBgrg = {VK_FORMAT_R8G8B8A8_UNORM, 4, 2, kRGBB, TextureFormatInfo::kDecodeBgrg,
                                          VK_FORMAT_UNDEFINED, 1};
  static const TextureFormatInfo k10_11_11 = {VK_FORMAT_R16G16B16A16_UNORM, 4, 1, kRGBA, TextureFormatInfo::kUnpack10_11_11};
  static const TextureFormatInfo k11_11_10 = {VK_FORMAT_R16G16B16A16_UNORM, 4, 1, kRGBA, TextureFormatInfo::kUnpack11_11_10};
  // 16-bit normalized components (textures read them as 0...1 or -1...1, unlike render targets' -32...32).
  static const TextureFormatInfo k16 = {VK_FORMAT_R16_UNORM, 2, 1, kRRRR, TextureFormatInfo::kNone, VK_FORMAT_R16_SNORM};
  static const TextureFormatInfo k16_16 = {VK_FORMAT_R16G16_UNORM, 4, 1, kRGGG, TextureFormatInfo::kNone,
                                           VK_FORMAT_R16G16_SNORM};
  static const TextureFormatInfo k16_16_16_16 = {VK_FORMAT_R16G16B16A16_UNORM, 8, 1, kRGBA, TextureFormatInfo::kNone,
                                                 VK_FORMAT_R16G16B16A16_SNORM};
  // DXN: two DXT5 alpha blocks (red, green), as BC5; DXT5A: one, as BC4.
  static const TextureFormatInfo kDxn = {VK_FORMAT_BC5_UNORM_BLOCK, 16, 4, kRGGG, TextureFormatInfo::kNone,
                                         VK_FORMAT_BC5_SNORM_BLOCK};
  static const TextureFormatInfo kDxt5a = {VK_FORMAT_BC4_UNORM_BLOCK, 8, 4, kRRRR, TextureFormatInfo::kNone,
                                           VK_FORMAT_BC4_SNORM_BLOCK};
  static const TextureFormatInfo kDxt1 = {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8, 4, kRGBA};
  static const TextureFormatInfo kDxt3 = {VK_FORMAT_BC2_UNORM_BLOCK, 16, 4, kRGBA};
  static const TextureFormatInfo kDxt5 = {VK_FORMAT_BC3_UNORM_BLOCK, 16, 4, kRGBA};
  static const TextureFormatInfo k16Float = {VK_FORMAT_R16_SFLOAT, 2, 1, kRRRR, TextureFormatInfo::kNone, VK_FORMAT_R16_SFLOAT};
  static const TextureFormatInfo k16_16Float = {VK_FORMAT_R16G16_SFLOAT, 4, 1, kRGGG, TextureFormatInfo::kNone,
                                                VK_FORMAT_R16G16_SFLOAT};
  static const TextureFormatInfo k16_16_16_16Float = {VK_FORMAT_R16G16B16A16_SFLOAT, 8, 1, kRGBA, TextureFormatInfo::kNone,
                                                      VK_FORMAT_R16G16B16A16_SFLOAT};
  static const TextureFormatInfo k32Float = {VK_FORMAT_R32_SFLOAT, 4, 1, kRRRR, TextureFormatInfo::kNone, VK_FORMAT_R32_SFLOAT};
  static const TextureFormatInfo k32_32Float = {VK_FORMAT_R32G32_SFLOAT, 8, 1, kRGGG, TextureFormatInfo::kNone,
                                                VK_FORMAT_R32G32_SFLOAT};
  static const TextureFormatInfo k32_32_32_32Float = {VK_FORMAT_R32G32B32A32_SFLOAT, 16, 1, kRGBA, TextureFormatInfo::kNone,
                                                      VK_FORMAT_R32G32B32A32_SFLOAT};
  // Depth as the resolves write it (depth << 8 | stencil): sampled as float depth (VK_FORMAT_R32_SFLOAT, RRRR).
  static const TextureFormatInfo k24_8 = {VK_FORMAT_R32_SFLOAT, 4, 1, kRRRR, TextureFormatInfo::kDepthUnorm24};
  static const TextureFormatInfo k24_8Float = {VK_FORMAT_R32_SFLOAT, 4, 1, kRRRR, TextureFormatInfo::kDepthFloat24};
  switch (xenos_format) {
    // The _A and _AS_16_16_16_16 forms read the same bits (the latter only ask for more filtering precision), as
    // the reference maps them.
    case 2: case 8: return &k8;  // k_8, k_8_A
    case 3: return &k1_5_5_5;
    case 5: return &k6_5_5;
    case 10: return &k8_8;
    case 4: return &k5_6_5;
    case 6: case 50: return &k8_8_8_8;  // k_8_8_8_8, _AS_16_16_16_16
    case 7: case 54: return &k2_10_10_10;  // and k_2_10_10_10_AS_16_16_16_16 (only its filtering differs)
    case 15: return &k4_4_4_4;
    case 16: case 55: return &k10_11_11;  // and _AS_16_16_16_16
    case 17: case 56: return &k11_11_10;
    case 18: case 51: return &kDxt1;
    case 19: case 52: return &kDxt3;
    case 20: case 53: return &kDxt5;
    case 24: return &k16;
    case 25: return &k16_16;
    case 26: return &k16_16_16_16;
    case 27: return &k16Float;            // k_16_EXPAND
    case 28: return &k16_16Float;         // k_16_16_EXPAND
    case 29: return &k16_16_16_16Float;   // k_16_16_16_16_EXPAND
    case 58: return &kDxt3a;
    case 61: return &kDxt3aAs1111;  // k_DXT3A_AS_1_1_1_1
    case 11: return &kGbgr;  // k_Cr_Y1_Cb_Y0_REP
    case 12: return &kBgrg;  // k_Y1_Cr_Y0_Cb_REP
    case 60: return &kCtx1;
    case 49: return &kDxn;
    case 59: return &kDxt5a;
    case 22: return &k24_8;
    case 23: return &k24_8Float;
    case 30: return &k16Float;
    case 31: return &k16_16Float;
    case 32: return &k16_16_16_16Float;
    case 36: return &k32Float;
    case 37: return &k32_32Float;
    case 38: return &k32_32_32_32Float;
    default: return nullptr;
  }
}

float Float20e4ToFloat(uint32_t f24) {
  const uint32_t mantissa = f24 & 0xFFFFF, exponent = (f24 >> 20) & 0xF;
  return exponent ? std::bit_cast<float>((exponent + 112) << 23 | mantissa << 3) : float(mantissa) * 0x1p-34f;
}

float Float7e3ToFloat(uint32_t f10) {
  const uint32_t mantissa = f10 & 0x7F, exponent = (f10 >> 7) & 7;
  return exponent ? std::bit_cast<float>((exponent + 124) << 23 | mantissa << 16) : float(mantissa) * 0x1p-9f;
}

uint32_t FloatTo20e4(float value) {
  uint32_t f32 = std::bit_cast<uint32_t>(value);
  if (int32_t(f32) <= 0 || f32 > 0x7F800000u) return 0;  // negative, zero, NaN
  f32 = std::min(f32, 0x3FFFFFF8u);  // the largest float24 (just under 2)
  if (f32 < 0x38800000u) {
    // Below 2^-14: a denormal float24.
    const uint32_t shift = std::min(113u - (f32 >> 23), 24u);
    f32 = (0x800000u | (f32 & 0x7FFFFFu)) >> shift;
  } else {
    f32 += 0xC8000000u;  // the exponent bias from 127 to 15
  }
  f32 += 3 + ((f32 >> 3) & 1);  // to nearest even at the 3 bits dropped
  return (f32 >> 3) & 0xFFFFFF;
}

int32_t TiledOffset2D(int32_t x, int32_t y, uint32_t pitch, uint32_t bytes_per_block_log2) {
  // As the reference computes it (texture_util::GetTiledOffset2D, after XGRAPHICS' tiling).
  pitch = (pitch + 31) & ~31u;
  const int32_t macro = ((x >> 5) + (y >> 5) * int32_t(pitch >> 5)) << (bytes_per_block_log2 + 7);
  const int32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bytes_per_block_log2;
  const int32_t offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) +
         (offset & 0x3F);
}

int32_t TiledOffset3D(int32_t x, int32_t y, int32_t z, uint32_t pitch, uint32_t height, uint32_t bytes_per_block_log2) {
  // As the reference computes it (texture_util::GetTiledOffset3D, from XGRAPHICS::TileVolume).
  pitch = (pitch + 31) & ~31u;
  height = (height + 31) & ~31u;
  const int32_t macro_outer = ((y >> 4) + (z >> 2) * int32_t(height >> 4)) * int32_t(pitch >> 5);
  const int32_t macro = ((((x >> 5) + macro_outer) << (bytes_per_block_log2 + 6)) & 0xFFFFFFF) << 1;
  const int32_t micro = (((x & 7) + ((y & 6) << 2)) << (bytes_per_block_log2 + 6)) >> 6;
  const int32_t offset_outer = ((y >> 3) + (z >> 2)) & 1;
  const int32_t offset1 = offset_outer + ((((x >> 3) + (offset_outer << 1)) & 3) << 1);
  const int32_t offset2 = ((macro + (micro & ~15)) << 1) + (micro & 15) + ((z & 3) << (bytes_per_block_log2 + 6)) + ((y & 1) << 4);
  int32_t address = (offset1 & 1) << 3;
  address += (offset2 >> 6) & 7;
  address <<= 3;
  address += offset1 & ~1;
  address <<= 2;
  address += offset2 & ~511;
  address <<= 3;
  address += offset2 & 63;
  return address;
}

TextureFetch TextureFetch::Parse(const uint32_t d[6]) {
  TextureFetch f;
  f.type = d[0] & 3;
  f.signs = (d[0] >> 2) & 0xFF;
  f.clamp_x = (d[0] >> 10) & 7;
  f.clamp_y = (d[0] >> 13) & 7;
  f.clamp_z = (d[0] >> 16) & 7;
  f.pitch = ((d[0] >> 22) & 0x1FF) * 32;  // texels
  f.tiled = d[0] >> 31;
  f.format = d[1] & 0x3F;
  f.endian = (d[1] >> 6) & 3;
  f.base = d[1] & 0xFFFFF000;
  f.dimension = (d[5] >> 9) & 3;
  if (f.dimension == 2) {  // 3D
    f.width = (d[2] & 0x7FF) + 1, f.height = ((d[2] >> 11) & 0x7FF) + 1, f.depth = (d[2] >> 22) + 1;
  } else if (f.dimension == 0) {  // 1D
    f.width = (d[2] & 0xFFFFFF) + 1, f.height = 1, f.depth = 1;
  } else {
    // Layers only when word 1 says the texture is stacked (bit 10): the stack depth of a plain 2D texture is ignored,
    // as the reference does.
    f.width = (d[2] & 0x1FFF) + 1, f.height = ((d[2] >> 13) & 0x1FFF) + 1;
    f.depth = f.dimension == 1 && !((d[1] >> 10) & 1) ? 1 : (d[2] >> 26) + 1;
  }
  if (f.dimension == 3) f.depth = 6;  // cube: six faces, laid out as stacked slices
  f.swizzle = (d[3] >> 1) & 0xFFF;
  f.mag_filter = (d[3] >> 19) & 3;
  f.min_filter = (d[3] >> 21) & 3;
  f.mip_filter = (d[3] >> 23) & 3;
  f.aniso = (d[3] >> 25) & 7;
  f.border_color = d[5] & 3;
  f.packed_mips = (d[5] >> 11) & 1;
  f.mip_min = (d[4] >> 2) & 0xF;
  f.mip_max = (d[4] >> 6) & 0xF;
  f.mip_address = d[5] & 0xFFFFF000;
  return f;
}

namespace {

uint32_t Log2Ceil(uint32_t v) { return v <= 1 ? 0 : 32 - uint32_t(std::countl_zero(v - 1)); }
uint32_t Log2Floor(uint32_t v) { return 31 - uint32_t(std::countl_zero(v | 1)); }

// The first level stored in the packed mip tail: the one whose shorter side is 16 texels or less.
uint32_t PackedMipLevel(uint32_t width, uint32_t height) {
  const uint32_t log2_size = Log2Ceil(std::min(width, height));
  return log2_size > 4 ? log2_size - 4 : 0;
}

// Where a packed level lies in the mip tail's 32x32 tile, in blocks (texture_util::GetPackedMipOffset): the levels
// under 4 texels along the packing axis of a 3D texture deeper than it is wide go along z, 4 slices a level.
void PackedMipOffset(uint32_t width, uint32_t height, uint32_t depth, bool volume, uint32_t block_size, uint32_t block_rows,
                     uint32_t level, uint32_t& x, uint32_t& y, uint32_t& z) {
  const uint32_t log2_width = Log2Ceil(width), log2_height = Log2Ceil(height);
  const uint32_t log2_size = std::min(log2_width, log2_height);
  const uint32_t tail_base = log2_size > 4 ? log2_size - 4 : 0, packed = level - tail_base;
  z = 0;
  if (packed < 3) {
    x = log2_width > log2_height ? 0 : 16u >> packed;
    y = log2_width > log2_height ? 16u >> packed : 0;
  } else {
    if (log2_width > log2_height) {
      x = (1u << (log2_width - tail_base)) >> (packed - 2), y = 0;
    } else {
      x = 0, y = (1u << (log2_height - tail_base)) >> (packed - 2);
    }
    if (volume && x + y < 4) {
      const uint32_t log2_depth = Log2Ceil(depth);
      z = log2_depth > 1 + packed ? (log2_depth - packed) * 4 : 4;
    }
  }
  x /= block_size, y /= block_rows;
}

using Placement = LevelPlacement;

Placement Place(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level) {
  const uint32_t bs = info.block_size, bsh = info.block_rows(), bpb = info.block_bytes;
  const uint32_t packed_level = t.packed_mips ? PackedMipLevel(t.width, t.height) : UINT32_MAX;
  const bool volume = t.dimension == 2;
  auto layout = [&](Placement& p, uint32_t stored, bool base) {
    const uint32_t row_texels = base ? std::max(t.pitch, t.width) : std::max((1u << Log2Ceil(t.width)) >> stored, 1u);
    const uint32_t rows = base ? t.height : std::max((1u << Log2Ceil(t.height)) >> stored, 1u);
    p.pitch_blocks = (row_texels + bs - 1) / bs;
    p.row_pitch = t.tiled ? ((p.pitch_blocks + 31) & ~31u) * bpb : (p.pitch_blocks * bpb + 255) & ~255u;
    const uint32_t stride_rows = ((rows + bsh - 1) / bsh + 31) & ~31u;
    p.z_rows = stride_rows;
    p.slice_stride = (((p.pitch_blocks + 31) & ~31u) * bpb * stride_rows + 4095) & ~4095u;
    if (!t.tiled) p.slice_stride = std::max(p.slice_stride, (p.row_pitch * stride_rows + 4095) & ~4095u);
    // A 1D level is one row: its rows are not aligned to a tile's 32.
    if (t.dimension == 0) p.z_rows = (rows + bsh - 1) / bsh, p.slice_stride = (p.row_pitch * p.z_rows + 4095) & ~4095u;
    p.level_bytes = p.slice_stride * t.slices();
    // A 3D texture's z slices are packed at the row pitch times the tile-aligned rows (the whole volume, its depth
    // aligned to 4, is what aligns to 4 KB); stacked layers and cube faces each align.
    if (volume) {
      p.slice_stride = (t.tiled ? ((p.pitch_blocks + 31) & ~31u) * bpb : p.row_pitch) * stride_rows;
      p.level_bytes = (p.slice_stride * ((t.depth + 3) & ~3u) + 4095) & ~4095u;
    }
  };
  Placement p;
  if (level == 0) {
    p.address = t.base;
    layout(p, 0, true);
    if (packed_level == 0) PackedMipOffset(t.width, t.height, t.depth, volume, bs, bsh, 0, p.x, p.y, p.z);
  } else {
    p.address = t.mip_address;
    const uint32_t stored = std::min(level, packed_level);
    for (uint32_t i = 1; i < stored; ++i) {
      Placement before;
      layout(before, i, false);
      p.address += before.level_bytes;
    }
    layout(p, stored, false);
    if (level >= packed_level) PackedMipOffset(t.width, t.height, t.depth, volume, bs, bsh, level, p.x, p.y, p.z);
  }
  // A 3D level spans its z slices from its first (tiled: in groups of 4); other textures, every slice at its stride.
  const uint32_t z_end = p.z + t.level_slices(level);
  p.extent_bytes = volume ? p.slice_stride * (t.tiled ? (z_end + 3) & ~3u : z_end) : p.slice_stride * t.slices();
  return p;
}

}  // namespace

void TextureFetch::Levels(uint32_t& first, uint32_t& last) const {
  const uint32_t size_levels = Log2Floor(std::max({width, height, dimension == 2 ? depth : 1u}));
  first = 0, last = 0;
  if (mip_address) {
    first = std::min(mip_min, size_levels);
    last = std::max(std::min(mip_max, size_levels), first);
  }
  if (last && !base) first = std::max(first, 1u);
}

size_t LevelBytes(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level) {
  const uint32_t bs = info.block_size, bsh = info.block_rows();
  const uint32_t bw = (std::max(t.width >> level, 1u) + bs - 1) / bs, bh = (std::max(t.height >> level, 1u) + bsh - 1) / bsh;
  return size_t(bw) * bh * info.block_bytes * t.level_slices(level);
}

LevelPlacement PlaceLevel(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level) { return Place(t, info, level); }

size_t TextureCache::LevelBlockBytes(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level) {
  return LevelBytes(t, info, level);
}

bool TextureCache::LoadLevel(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level,
                             std::vector<uint8_t>& blocks, std::string& error) const {
  blocks.resize(LevelBlockBytes(t, info, level));  // every block is written (zero past guest memory)
  if (!LoadLevelRaw(t, info, level, blocks.data(), error)) return false;
  return ConvertLevel(t, info, level, blocks);
}

// The level's blocks in host byte order into `out` (LevelBlockBytes of them), each written once and none read back:
// `out` may be write-combined memory (a staging buffer).
bool LoadGuestLevel(const uint8_t* physical, uint32_t mirror_bytes, const TextureFetch& t, const TextureFormatInfo& info_ref,
                    uint32_t level, uint8_t* out, std::string& error) {
  const TextureFormatInfo* info = &info_ref;
  const Placement p = Place(t, *info, level);
  const uint32_t bs = info->block_size, bsh = info->block_rows(), bpb = info->block_bytes;
  const uint32_t bpb_log2 = uint32_t(std::countr_zero(bpb));
  const uint32_t bw = (std::max(t.width >> level, 1u) + bs - 1) / bs, bh = (std::max(t.height >> level, 1u) + bsh - 1) / bsh;
  const uint32_t slices = t.level_slices(level);
  const size_t slice_bytes = size_t(bw) * bh * bpb;
  uint8_t* const blocks = out;
  if (!p.address) return error = "texture level " + std::to_string(level) + " without an address", false;
  // Block by block: the 32-bit words holding it, endian-swapped as the GPU reads memory.
  auto read = [&](uint32_t address, uint8_t* out) {
    if (bpb >= 4) {
      if (uint64_t(address) + bpb > mirror_bytes) return void(std::memset(out, 0, bpb));
      std::memcpy(out, physical + address, bpb);
      for (uint32_t i = 0; i < bpb; i += 4) {
        uint32_t v;
        std::memcpy(&v, out + i, 4);
        v = Swap(v, t.endian);
        std::memcpy(out + i, &v, 4);
      }
    } else {
      const uint32_t word_address = address & ~3u;
      if (uint64_t(word_address) + 4 > mirror_bytes) return void(std::memset(out, 0, bpb));
      uint32_t v;
      std::memcpy(&v, physical + word_address, 4);
      v = Swap(v, t.endian);
      std::memcpy(out, reinterpret_cast<const uint8_t*>(&v) + (address & 3), bpb);
    }
  };
  const bool grouped = t.dimension != 2 && t.tiled && t.endian <= 3;
  if (grouped) {
    // Tiled 2D levels: the blocks of a tiled row are contiguous in groups from a block x aligned to their count (as for
    // resolves written back): 16 bytes of 4, 8 or 16-byte blocks, 8 blocks of 2 or 1 byte (16 or 8 bytes; the 8th
    // bit of x and the row's go elsewhere). One tiled offset and one byte shuffle a group (the words swapped as the
    // GPU reads memory: what read() does word by word).
    const uint32_t group = bpb >= 4 ? 16 / bpb : 8, group_bytes = group * bpb;
    const __m128i mask = _mm_load_si128(reinterpret_cast<const __m128i*>(kWordShuffles[t.endian]));
    static const TilePattern kPatterns[5] = {TilePattern(0), TilePattern(1), TilePattern(2), TilePattern(3), TilePattern(4)};
    const TilePattern& tile_pattern = kPatterns[std::min(bpb_log2, 4u)];
    for (uint32_t s = 0; s < slices; ++s) {
      for (uint32_t y = 0; y < bh; ++y) {
        uint8_t* row = &blocks[s * slice_bytes + size_t(y) * bw * bpb];
        const uint32_t slice_address = p.address + s * p.slice_stride;
        for (uint32_t x = UntileRow(physical, mirror_bytes, slice_address, y + p.y, p.x, bw, p.pitch_blocks, bpb_log2,
                                    tile_pattern, mask, row);
             x < bw;) {
          const uint32_t tx = x + p.x;
          const uint32_t address = p.address + s * p.slice_stride +
                                   uint32_t(TiledOffset2D(int32_t(tx), int32_t(y + p.y), p.pitch_blocks, bpb_log2));
          if (tx % group == 0 && x + group <= bw && uint64_t(address) + 16 <= mirror_bytes) {
            const __m128i v = ShuffleBytes(_mm_loadu_si128(reinterpret_cast<const __m128i*>(physical + address)), mask);
            if (group_bytes == 16) {
              _mm_storeu_si128(reinterpret_cast<__m128i*>(row + size_t(x) * bpb), v);
            } else {
              _mm_storel_epi64(reinterpret_cast<__m128i*>(row + size_t(x) * bpb), v);
            }
            x += group;
            continue;
          }
          read(address, row + size_t(x) * bpb);
          ++x;
        }
      }
    }
  }
  // Linear levels: a row's blocks are contiguous (at the row pitch, from the level's x): 16 bytes at a time, one
  // byte shuffle each (the words swapped as read() swaps them, from a word-aligned row), the row's last bytes block by
  // block.
  const bool rows = !t.tiled && t.endian <= 3;
  if (rows) {
    const __m128i mask = _mm_load_si128(reinterpret_cast<const __m128i*>(kWordShuffles[t.endian]));
    const uint32_t row_bytes = bw * bpb;
    for (uint32_t s = 0; s < slices; ++s) {
      for (uint32_t y = 0; y < bh; ++y) {
        uint8_t* row = &blocks[s * slice_bytes + size_t(y) * row_bytes];
        const uint32_t start = p.address + (s + p.z) * p.slice_stride + (y + p.y) * p.row_pitch + p.x * bpb;
        const uint32_t i0 = (start & 3) == 0 ? SwapRow(physical, mirror_bytes, start, row_bytes, mask, row) : 0;
        uint32_t i = i0;
        for (; i < row_bytes; i += bpb) read(start + i, row + i);
      }
    }
  }
  for (uint32_t s = 0; s < slices && !grouped && !rows; ++s) {
    for (uint32_t y = 0; y < bh; ++y) {
      for (uint32_t x = 0; x < bw; ++x) {
        uint32_t offset;
        if (t.dimension == 2 && t.tiled) {
          offset = uint32_t(TiledOffset3D(int32_t(x + p.x), int32_t(y + p.y), int32_t(s + p.z), p.pitch_blocks, p.z_rows,
                                          bpb_log2));
        } else {
          offset = s * p.slice_stride + (t.tiled ? uint32_t(TiledOffset2D(int32_t(x + p.x), int32_t(y + p.y), p.pitch_blocks, bpb_log2))
                                                 : (y + p.y) * p.row_pitch + (x + p.x) * bpb);
        }
        read(p.address + offset, &blocks[s * slice_bytes + (size_t(y) * bw + x) * bpb]);
      }
    }
  }
  return true;
}

bool TextureCache::LoadLevelRaw(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level, uint8_t* out,
                                std::string& error) const {
  return LoadGuestLevel(physical_, mirror_bytes_, t, info, level, out, error);
}

namespace {
// Host bytes [0, bytes) at guest address `address`, those in [begin, end) only: host byte A of a 32-bit word lies at the
// guest byte its shuffle names.
void StoreBytes(const uint8_t* in, uint32_t bytes, uint32_t address, const uint8_t* shuffle, uint8_t* out, uint32_t begin,
                uint32_t end) {
  for (uint32_t i = 0; i < bytes; ++i) {
    const uint32_t a = address + i, guest = (a & ~3u) + shuffle[a & 3];
    if (guest >= begin && guest < end) out[guest - begin] = in[i];
  }
}

// A group of blocks (16 bytes, or 8) from host into guest order.
ANY360_SSSE3 inline void StoreGroup(const uint8_t* in, bool wide, uint8_t* guest, __m128i mask) {
  if (wide) {
    _mm_storeu_si128(reinterpret_cast<__m128i*>(guest), _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(in)), mask));
  } else {
    _mm_storel_epi64(reinterpret_cast<__m128i*>(guest), _mm_shuffle_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(in)), mask));
  }
}

// A 32x32-block tile wholly in the level: its rows' groups, `tile` where the tile's address 0 lands.
template <bool kWide, uint32_t kGroups>
ANY360_SSSE3 void StoreTile(const uint8_t* in, size_t row_bytes, uint8_t* tile, const TilePattern& tp, __m128i mask) {
  constexpr uint32_t kGroupBytes = kWide ? 16 : 8;
  for (uint32_t y = 0; y < 32; ++y, in += row_bytes) {
#pragma clang loop unroll(full)
    for (uint32_t k = 0; k < kGroups; ++k) StoreGroup(in + k * kGroupBytes, kWide, tile + tp.offsets[y][k], mask);
  }
}

ANY360_SSSE3 uint32_t StoreRow(const uint8_t* in, uint32_t row_bytes, uint8_t* out, __m128i mask) {
  uint32_t i = 0;
  for (; i + 16 <= row_bytes; i += 16) StoreGroup(in + i, true, out + i, mask);
  return i;
}
}  // namespace

ANY360_SSSE3 void StoreGuestLevel(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level, const uint8_t* blocks,
                     uint8_t* out, uint32_t begin, uint32_t end) {
  const Placement p = Place(t, info, level);
  const uint32_t bs = info.block_size, bsh = info.block_rows(), bpb = info.block_bytes;
  const uint32_t bpb_log2 = uint32_t(std::countr_zero(bpb));
  const uint32_t bw = (std::max(t.width >> level, 1u) + bs - 1) / bs, bh = (std::max(t.height >> level, 1u) + bsh - 1) / bsh;
  const uint32_t row_bytes = bw * bpb;
  if (begin >= end || p.address >= end || uint64_t(p.address) + p.extent_bytes <= begin) return;
  const uint8_t* const shuffle = kWordShuffles[t.endian & 3];
  const __m128i mask = _mm_load_si128(reinterpret_cast<const __m128i*>(shuffle));
  if (!t.tiled) {
    for (uint32_t y = 0; y < bh; ++y) {
      const uint32_t start = p.address + (y + p.y) * p.row_pitch + p.x * bpb;
      if ((start & ~3u) >= end) break;
      if (uint64_t(start) + row_bytes + 3 < begin) continue;
      const uint8_t* row = blocks + size_t(y) * row_bytes;
      const bool inside = start >= begin && start + row_bytes <= end && (start & 3) == 0;
      const uint32_t done = inside ? StoreRow(row, row_bytes, out + (start - begin), mask) : 0;
      StoreBytes(row + done, row_bytes - done, start + done, shuffle, out, begin, end);
    }
    return;
  }
  // Tile after tile. A tile of 4-byte blocks or more spans its own 4 KB pages; of smaller blocks, a part of one page.
  static const TilePattern kPatterns[5] = {TilePattern(0), TilePattern(1), TilePattern(2), TilePattern(3), TilePattern(4)};
  const TilePattern& tp = kPatterns[bpb_log2];
  const uint32_t group = tp.group, group_bytes = group * bpb;
  const uint32_t pitch_tiles = ((p.pitch_blocks + 31) & ~31u) >> 5, tile_bytes = 1024u << bpb_log2;
  for (uint32_t my = p.y >> 5; my <= (p.y + bh - 1) >> 5; ++my) {
    for (uint32_t mx = p.x >> 5; mx <= (p.x + bw - 1) >> 5; ++mx) {
      const uint32_t low = p.address + (((my * pitch_tiles + mx) * tile_bytes) & ~4095u);
      const uint32_t high = low + std::max(tile_bytes, 4096u);
      if (low >= end || high <= begin) continue;
      const bool inside = low >= begin && high <= end;
      const uint32_t x0 = std::max(mx << 5, p.x), x1 = std::min((mx + 1) << 5, p.x + bw);
      const uint32_t y0 = std::max(my << 5, p.y), y1 = std::min((my + 1) << 5, p.y + bh);
      const uint32_t tile = p.address + uint32_t(TiledOffset2D(int32_t(mx << 5), int32_t(my << 5), p.pitch_blocks, bpb_log2));
      if (inside && x1 - x0 == 32 && y1 - y0 == 32) {
        const uint8_t* in = blocks + size_t(y0 - p.y) * row_bytes + size_t(x0 - p.x) * bpb;
        uint8_t* to = out + (tile - begin);
        switch (bpb_log2) {
          case 0: StoreTile<false, 4>(in, row_bytes, to, tp, mask); break;
          case 1: StoreTile<true, 4>(in, row_bytes, to, tp, mask); break;
          case 2: StoreTile<true, 8>(in, row_bytes, to, tp, mask); break;
          case 3: StoreTile<true, 16>(in, row_bytes, to, tp, mask); break;
          default: StoreTile<true, 32>(in, row_bytes, to, tp, mask); break;
        }
        continue;
      }
      for (uint32_t y = y0; y < y1; ++y) {
        const uint8_t* row = blocks + size_t(y - p.y) * row_bytes;
        for (uint32_t x = x0; x < x1;) {
          const uint8_t* in = row + size_t(x - p.x) * bpb;
          if (inside && x % group == 0 && x + group <= x1) {
            StoreGroup(in, group_bytes == 16, out + (tile + tp.offsets[y & 31][(x & 31) / group] - begin), mask);
            x += group;
            continue;
          }
          const uint32_t address = p.address + uint32_t(TiledOffset2D(int32_t(x), int32_t(y), p.pitch_blocks, bpb_log2));
          StoreBytes(in, bpb, address, shuffle, out, begin, end);
          ++x;
        }
      }
    }
  }
}

// The format's conversion of a loaded level's blocks (in cached memory: read and written in place, or resized).
bool TextureCache::ConvertLevel(const TextureFetch& t, const TextureFormatInfo& info_ref, uint32_t level,
                                std::vector<uint8_t>& blocks) const {
  const TextureFormatInfo* info = &info_ref;
  const uint32_t bs = info->block_size, bsh = info->block_rows(), bpb = info->block_bytes;
  const uint32_t bw = (std::max(t.width >> level, 1u) + bs - 1) / bs, bh = (std::max(t.height >> level, 1u) + bsh - 1) / bsh;
  const uint32_t slices = t.level_slices(level);
  const size_t slice_bytes = size_t(bw) * bh * bpb;
  if (info->convert == TextureFormatInfo::kSwapRedBlue565) {
    Convert16(
        blocks,
        [](__m128i v) {
          return _mm_or_si128(_mm_and_si128(v, _mm_set1_epi16(0x07E0)), _mm_or_si128(_mm_slli_epi16(v, 11), _mm_srli_epi16(v, 11)));
        },
        [](uint16_t v) { return uint16_t((v & 0x07E0) | (v & 0x1F) << 11 | v >> 11); });
  } else if (info->convert == TextureFormatInfo::kUnpack10_11_11 || info->convert == TextureFormatInfo::kUnpack11_11_10) {
    // Each component scaled to 16 bits, alpha one; the texels grow from 4 bytes to 8.
    const bool red11 = info->convert == TextureFormatInfo::kUnpack10_11_11;
    const uint32_t widths[3] = {red11 ? 11u : 10u, 11, red11 ? 10u : 11u};
    std::vector<uint8_t> packed;
    packed.swap(blocks);
    blocks.resize(packed.size() * 2);
    for (size_t i = 0; i + 4 <= packed.size(); i += 4) {
      uint32_t v;
      std::memcpy(&v, &packed[i], 4);
      uint16_t out[4] = {0, 0, 0, 0xFFFF};
      for (uint32_t c = 0, shift = 0; c < 3; shift += widths[c++]) {
        const uint32_t max = (1u << widths[c]) - 1;
        out[c] = uint16_t((((v >> shift) & max) * 65535u + max / 2) / max);
      }
      std::memcpy(&blocks[2 * i], out, 8);
    }
  } else if (info->convert == TextureFormatInfo::kRotate655) {
    Convert16(
        blocks, [](__m128i v) { return _mm_or_si128(_mm_slli_epi16(v, 11), _mm_srli_epi16(v, 5)); },
        [](uint16_t v) { return uint16_t((v << 11 & 0xF800) | (v >> 5 & 0x07FF)); });
  } else if (info->convert == TextureFormatInfo::kDecodeDxt3a || info->convert == TextureFormatInfo::kDecodeCtx1 ||
             info->convert == TextureFormatInfo::kDecodeDxt3aAs1111) {
    // Blocks to texels, rows of the level's width, as the reference decodes them.
    const bool ctx1 = info->convert == TextureFormatInfo::kDecodeCtx1;
    const bool bits = info->convert == TextureFormatInfo::kDecodeDxt3aAs1111;
    const uint32_t texel_bytes = ctx1 ? 2 : bits ? 4 : 1;
    const uint32_t w = std::max(t.width >> level, 1u), h = std::max(t.height >> level, 1u);
    std::vector<uint8_t> packed;
    packed.swap(blocks);
    blocks.assign(size_t(w) * h * texel_bytes * slices, 0);
    for (uint32_t s = 0; s < slices; ++s) {
      for (uint32_t by = 0; by < bh; ++by) {
        for (uint32_t bx = 0; bx < bw; ++bx) {
          const uint8_t* block = &packed[s * slice_bytes + (size_t(by) * bw + bx) * 8];
          uint8_t* out = &blocks[size_t(s) * w * h * texel_bytes];
          if (ctx1) {
            // g0, r0, g1, r1, then 2 bits a texel; the middle colours a third and two thirds of the way.
            const uint8_t g0 = block[0], r0 = block[1], g1 = block[2], r1 = block[3];
            uint32_t indices;
            std::memcpy(&indices, block + 4, 4);
            const uint8_t cr[4] = {r0, r1, uint8_t(2.f / 3.f * r0 + 1.f / 3.f * r1), uint8_t(1.f / 3.f * r0 + 2.f / 3.f * r1)};
            const uint8_t cg[4] = {g0, g1, uint8_t(2.f / 3.f * g0 + 1.f / 3.f * g1), uint8_t(1.f / 3.f * g0 + 2.f / 3.f * g1)};
            for (uint32_t oy = 0; oy < 4 && by * 4 + oy < h; ++oy) {
              for (uint32_t ox = 0; ox < 4 && bx * 4 + ox < w; ++ox) {
                const uint32_t index = (indices >> (2 * (ox + 4 * oy))) & 3;
                uint8_t* texel = out + (size_t(by * 4 + oy) * w + bx * 4 + ox) * 2;
                texel[0] = cr[index], texel[1] = cg[index];
              }
            }
          } else {
            uint64_t alpha;
            std::memcpy(&alpha, block, 8);
            for (uint32_t oy = 0; oy < 4 && by * 4 + oy < h; ++oy) {
              for (uint32_t ox = 0; ox < 4 && bx * 4 + ox < w; ++ox) {
                const uint32_t value = uint32_t(alpha >> (4 * (ox + 4 * oy))) & 0xF;
                const size_t at = size_t(by * 4 + oy) * w + bx * 4 + ox;
                if (bits) {
                  uint8_t* texel = out + at * 4;
                  texel[0] = (value & 8) ? 0xFF : 0, texel[1] = (value & 4) ? 0xFF : 0;
                  texel[2] = (value & 2) ? 0xFF : 0, texel[3] = (value & 1) ? 0xFF : 0;
                } else {
                  out[at] = uint8_t(value * 17);
                }
              }
            }
          }
        }
      }
    }
  } else if (info->convert == TextureFormatInfo::kDecodeGbgr || info->convert == TextureFormatInfo::kDecodeBgrg) {
    // Each block's two texels: the luma of its own, the block's chroma.
    const bool gbgr = info->convert == TextureFormatInfo::kDecodeGbgr;
    const uint32_t w = std::max(t.width >> level, 1u), h = std::max(t.height >> level, 1u);
    std::vector<uint8_t> packed;
    packed.swap(blocks);
    blocks.assign(size_t(w) * h * 4 * slices, 0);
    for (uint32_t s = 0; s < slices; ++s) {
      for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
          const uint8_t* b = &packed[s * slice_bytes + (size_t(y) * bw + x / 2) * 4];
          const uint8_t luma = gbgr ? b[(x & 1) * 2] : b[1 + (x & 1) * 2];
          uint8_t* out = &blocks[((size_t(s) * h + y) * w + x) * 4];
          out[0] = gbgr ? b[3] : b[2], out[1] = luma, out[2] = gbgr ? b[1] : b[0], out[3] = 0xFF;
        }
      }
    }
  } else if (info->convert == TextureFormatInfo::kSwapRedBlue1555) {
    Convert16(
        blocks,
        [](__m128i v) {
          const __m128i five = _mm_set1_epi16(0x1F);
          return _mm_or_si128(_mm_and_si128(v, _mm_set1_epi16(int16_t(0x83E0))),
                              _mm_or_si128(_mm_slli_epi16(_mm_and_si128(v, five), 10), _mm_and_si128(_mm_srli_epi16(v, 10), five)));
        },
        [](uint16_t v) { return uint16_t((v & 0x83E0) | (v & 0x1F) << 10 | (v >> 10 & 0x1F)); });
  } else if (info->convert != TextureFormatInfo::kNone) {
    size_t i = 0;
    if (info->convert == TextureFormatInfo::kDepthUnorm24) {
      // 4 texels a step: the 24-bit integer exact in a float, divided as the scalar form does (IEEE single).
      const __m128 max = _mm_set1_ps(float(0xFFFFFF));
      for (; i + 16 <= blocks.size(); i += 16) {
        __m128i* p = reinterpret_cast<__m128i*>(&blocks[i]);
        const __m128 depth = _mm_div_ps(_mm_cvtepi32_ps(_mm_srli_epi32(_mm_loadu_si128(p), 8)), max);
        _mm_storeu_si128(p, _mm_castps_si128(depth));
      }
    }
    for (; i + 4 <= blocks.size(); i += 4) {
      uint32_t v;
      std::memcpy(&v, &blocks[i], 4);
      const float depth = info->convert == TextureFormatInfo::kDepthFloat24 ? Float20e4ToFloat(v >> 8)
                                                                           : float(v >> 8) / float(0xFFFFFF);
      std::memcpy(&blocks[i], &depth, 4);
    }
  }
  return true;
}

bool TextureCache::LoadBlocks(const uint32_t fetch[6], std::vector<uint8_t>& blocks, std::string& error) const {
  const TextureFetch t = TextureFetch::Parse(fetch);
  const TextureFormatInfo* info = GuestTextureFormat(t.format);
  if (!info || (t.dimension != 1 && t.dimension != 3)) return error = "texture format or dimension not handled yet", false;
  return LoadLevel(t, *info, 0, blocks, error);
}

bool TextureCache::LoadLevelBlocks(const uint32_t fetch[6], uint32_t level, std::vector<uint8_t>& blocks,
                                   std::string& error) const {
  const TextureFetch t = TextureFetch::Parse(fetch);
  const TextureFormatInfo* info = GuestTextureFormat(t.format);
  if (!info) return error = "texture format not handled yet", false;
  return LoadLevel(t, *info, level, blocks, error);
}

bool TextureCache::LoadLevelInto(const uint32_t fetch[6], uint32_t level, uint8_t* out, size_t bytes,
                                 std::string& error) const {
  const TextureFetch t = TextureFetch::Parse(fetch);
  const TextureFormatInfo* info = GuestTextureFormat(t.format);
  if (!info || info->convert != TextureFormatInfo::kNone) return error = "a converted format", false;
  if (bytes != LevelBlockBytes(t, *info, level)) return error = "size", false;
  return LoadLevelRaw(t, *info, level, out, error);
}

bool TextureCache::ReadRGBA8(const uint32_t fetch[6], uint32_t& width, uint32_t& height, std::vector<uint32_t>& pixels,
                             std::string& error) const {
  const TextureFetch t = TextureFetch::Parse(fetch);
  if (t.type != 2 || t.format != 6) return error = "front buffer not a k_8_8_8_8 texture (not yet)", false;
  std::vector<uint8_t> blocks;
  if (!LoadBlocks(fetch, blocks, error)) return false;
  width = t.width, height = t.height;
  pixels.resize(size_t(width) * height);
  // The guest swizzle over the texel's components (codes 4 and 5: zero and one; 6 and 7 read as 4 and 5).
  for (size_t i = 0; i < pixels.size(); ++i) {
    const uint8_t* c = &blocks[i * 4];
    uint32_t out = 0;
    for (uint32_t k = 0; k < 4; ++k) {
      const uint32_t code = (t.swizzle >> (3 * k)) & 7;
      const uint32_t value = code < 4 ? c[code] : (code & 1) ? 0xFF : 0;
      out |= value << (8 * k);
    }
    pixels[i] = out;
  }
  return true;
}

namespace {
// BC blocks decoded on the CPU, for diagnostics: a BC1 colour block (4 colours, or 3 and black when c0 <= c1 and not
// `opaque`), a BC4 channel block.
void DecodeBc1(const uint8_t* b, bool opaque, uint32_t out[16]) {
  uint16_t c0, c1;
  std::memcpy(&c0, b, 2);
  std::memcpy(&c1, b + 2, 2);
  auto rgb = [](uint16_t c, uint32_t i) {
    const uint32_t v[3] = {uint32_t(c >> 11) & 31, uint32_t(c >> 5) & 63, uint32_t(c) & 31};
    return i == 1 ? (v[1] * 255 + 31) / 63 : (v[i] * 255 + 15) / 31;
  };
  uint32_t colors[4][3];
  for (uint32_t i = 0; i < 3; ++i) {
    const uint32_t a = rgb(c0, i), z = rgb(c1, i);
    colors[0][i] = a, colors[1][i] = z;
    if (opaque || c0 > c1) {
      colors[2][i] = (2 * a + z) / 3, colors[3][i] = (a + 2 * z) / 3;
    } else {
      colors[2][i] = (a + z) / 2, colors[3][i] = 0;
    }
  }
  uint32_t indices;
  std::memcpy(&indices, b + 4, 4);
  for (uint32_t t = 0; t < 16; ++t) {
    const uint32_t* c = colors[(indices >> (2 * t)) & 3];
    out[t] = c[0] | c[1] << 8 | c[2] << 16 | 0xFF000000u;
  }
}
void DecodeBc4(const uint8_t* b, uint8_t out[16]) {
  const uint32_t a0 = b[0], a1 = b[1];
  uint32_t values[8] = {a0, a1};
  for (uint32_t i = 2; i < 8; ++i) {
    values[i] = a0 > a1 ? ((8 - i) * a0 + (i - 1) * a1) / 7 : i < 6 ? ((6 - i) * a0 + (i - 1) * a1) / 5 : i == 6 ? 0 : 255;
  }
  uint64_t bits = 0;
  for (uint32_t i = 0; i < 6; ++i) bits |= uint64_t(b[2 + i]) << (8 * i);
  for (uint32_t t = 0; t < 16; ++t) out[t] = uint8_t(values[(bits >> (3 * t)) & 7]);
}
}  // namespace

bool TextureCache::DecodeRGBA8(const uint32_t fetch[6], uint32_t level, uint32_t& width, uint32_t& height,
                               std::vector<uint32_t>& pixels, std::string& error) const {
  const TextureFetch t = TextureFetch::Parse(fetch);
  const TextureFormatInfo* info = GuestTextureFormat(t.format);
  if (t.type != 2 || !info) return error = "not a texture this module reads", false;
  std::vector<uint8_t> blocks;
  if (!LoadLevel(t, *info, level, blocks, error)) return false;
  width = std::max(t.width >> level, 1u), height = std::max(t.height >> level, 1u);
  // Every slice (cube face, stacked layer, 3D z slice), one under the other.
  const uint32_t slices = t.level_slices(level), slice_height = height, slice_block_rows = (height + 3) / 4;
  height *= slices;
  pixels.assign(size_t(width) * height, 0xFF000000u);
  const VkFormat f = info->format;
  const uint32_t bw = (width + 3) / 4;
  auto put = [&](uint32_t s, uint32_t bx, uint32_t by, const uint32_t texels[16]) {
    for (uint32_t y = 0; y < 4 && by * 4 + y < slice_height; ++y) {
      for (uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x) {
        pixels[(size_t(s) * slice_height + by * 4 + y) * width + bx * 4 + x] = texels[4 * y + x];
      }
    }
  };
  if (f == VK_FORMAT_R8G8B8A8_UNORM && info->block_bytes == 4) {
    for (size_t i = 0; i < pixels.size() && 4 * i + 4 <= blocks.size(); ++i) std::memcpy(&pixels[i], &blocks[i * 4], 4);
  } else if (f == VK_FORMAT_R5G6B5_UNORM_PACK16) {
    // As the host image holds it (red in the high bits, after the load's conversion).
    for (size_t i = 0; i < pixels.size() && 2 * i + 2 <= blocks.size(); ++i) {
      uint16_t v;
      std::memcpy(&v, &blocks[i * 2], 2);
      const uint32_t r = (v >> 11) * 255 / 31, g = ((v >> 5) & 63) * 255 / 63, b = (v & 31) * 255 / 31;
      pixels[i] = r | g << 8 | b << 16 | 0xFF000000u;
    }
  } else if (f == VK_FORMAT_R16G16_UNORM) {
    for (size_t i = 0; i < pixels.size() && 4 * i + 4 <= blocks.size(); ++i) {
      uint16_t v[2];
      std::memcpy(v, &blocks[i * 4], 4);
      pixels[i] = uint32_t(v[0] >> 8) | uint32_t(v[1] >> 8) << 8 | 0xFF000000u;
    }
  } else if (f == VK_FORMAT_BC1_RGBA_UNORM_BLOCK || f == VK_FORMAT_BC2_UNORM_BLOCK || f == VK_FORMAT_BC3_UNORM_BLOCK ||
             f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC5_UNORM_BLOCK) {
    for (uint32_t s = 0; s < slices; ++s)
    for (uint32_t by = 0; by < slice_block_rows; ++by) {
      for (uint32_t bx = 0; bx < bw; ++bx) {
        const uint8_t* b = &blocks[((size_t(s) * slice_block_rows + by) * bw + bx) * info->block_bytes];
        uint32_t texels[16];
        if (f == VK_FORMAT_BC1_RGBA_UNORM_BLOCK) {
          DecodeBc1(b, false, texels);
        } else if (f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC5_UNORM_BLOCK) {
          uint8_t r[16], g[16] = {};
          DecodeBc4(b, r);
          if (f == VK_FORMAT_BC5_UNORM_BLOCK) DecodeBc4(b + 8, g);
          for (uint32_t i = 0; i < 16; ++i) texels[i] = r[i] | uint32_t(g[i]) << 8 | 0xFF000000u;
        } else {
          DecodeBc1(b + 8, true, texels);
          uint8_t a[16];
          if (f == VK_FORMAT_BC3_UNORM_BLOCK) {
            DecodeBc4(b, a);
          } else {
            for (uint32_t i = 0; i < 16; ++i) a[i] = uint8_t(((b[i / 2] >> (4 * (i & 1))) & 15) * 17);
          }
          for (uint32_t i = 0; i < 16; ++i) texels[i] = (texels[i] & 0xFFFFFF) | uint32_t(a[i]) << 24;
        }
        put(s, bx, by, texels);
      }
    }
  } else {
    return error = "format " + std::to_string(t.format) + " not decoded for diagnostics", false;
  }
  return true;
}

TextureCache::TextureCache(Device& device, const uint8_t* physical, uint32_t mirror_bytes)
    : device_(device), physical_(physical), mirror_bytes_(mirror_bytes) {
  const char* off = std::getenv("ANY360_NO_FUSED_DEPTH");
  fused_off_ = off && *off == '1';
  if (const char* lookup = std::getenv("ANY360_TEXTURE_INDEX")) {
    if (std::strcmp(lookup, "linear") == 0) span_lookup_ = SpanLookup::kLinear;
    if (std::strcmp(lookup, "check") == 0) span_lookup_ = SpanLookup::kCheck;
  }
}

TextureCache::~TextureCache() {
  if (span_lookup_ == SpanLookup::kCheck) {
    std::fprintf(stderr, "texture index check: %llu lookups, %llu mismatches\n", (unsigned long long)index_checks_,
                 (unsigned long long)index_mismatches_);
  }
  const Functions& f = device_.fn();
  VkDevice d = device_.device();
  if (!d) return;
  {
    std::lock_guard queue_lock(device_.queue_mutex());
    f.vkDeviceWaitIdle(d);
  }
  for (Buffer& staging : pending_staging_) DestroyBuffer(device_, staging);
  pending_staging_.clear();
  for (Buffer& staging : free_staging_) DestroyBuffer(device_, staging);
  free_staging_.clear();
  for (auto& [key, t] : textures_) {
    if (!t) continue;
    for (auto& [swizzle, view] : t->views) f.vkDestroyImageView(d, view, nullptr);
    DestroyImage(device_, t->image);
  }
  for (auto& [key, sampler] : samplers_) f.vkDestroySampler(d, sampler, nullptr);
  for (Image& image : empty_) DestroyImage(device_, image);
}

VkImageView TextureCache::Empty(ViewType type, std::string& error) {
  Image& image = empty_[int(type)];
  if (image.view) return image.view;
  const Functions& f = device_.fn();
  const uint32_t layers = type == ViewType::kCube ? 6 : 1;
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ci.flags = type == ViewType::kCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
  ci.imageType = type == ViewType::k3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
  ci.format = VK_FORMAT_R8G8B8A8_UNORM;
  ci.extent = {1, 1, 1};
  ci.mipLevels = 1;
  ci.arrayLayers = layers;
  ci.samples = VK_SAMPLE_COUNT_1_BIT;
  ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (f.vkCreateImage(device_.device(), &ci, nullptr, &image.image) != VK_SUCCESS) return error = "empty texture", VK_NULL_HANDLE;
  VkMemoryRequirements req;
  f.vkGetImageMemoryRequirements(device_.device(), image.image, &req);
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = device_.MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  const Device::BindingLabel label(device_, "empty texture type %u", unsigned(type));
  if (alloc.memoryTypeIndex == UINT32_MAX || f.vkAllocateMemory(device_.device(), &alloc, nullptr, &image.memory) != VK_SUCCESS) {
    return error = "empty texture memory", VK_NULL_HANDLE;
  }
  f.vkBindImageMemory(device_.device(), image.image, image.memory, 0);
  image.format = ci.format;
  image.width = image.height = 1;
  const bool ok = device_.Submit([&](VkCommandBuffer cb) {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    f.vkCmdPipelineBarrier2(cb, &dependency);
    const VkClearColorValue black{};
    f.vkCmdClearColorImage(cb, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &barrier.subresourceRange);
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    f.vkCmdPipelineBarrier2(cb, &dependency);
  });
  if (!ok) return error = "empty texture upload", VK_NULL_HANDLE;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = image.image;
  vi.viewType = type == ViewType::kCube ? VK_IMAGE_VIEW_TYPE_CUBE
                : type == ViewType::k3D ? VK_IMAGE_VIEW_TYPE_3D
                                        : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  vi.format = image.format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
  if (f.vkCreateImageView(device_.device(), &vi, nullptr, &image.view) != VK_SUCCESS) {
    image.view = VK_NULL_HANDLE;
    return error = "empty texture view", VK_NULL_HANDLE;
  }
  return image.view;
}

void TextureCache::Evict(uint64_t frames, std::vector<Image>& images, std::vector<VkImageView>& views) {
  bool any = false;
  for (auto it = textures_.begin(); it != textures_.end();) {
    if (!it->second) {  // a texture being created: nothing to evict yet
      ++it;
      continue;
    }
    Texture& t = *it->second;
    if (epoch_ - t.used <= frames) {
      ++it;
      continue;
    }
    for (auto& [swizzle, view] : t.views) views.push_back(view);
    images.push_back(t.image);
    span_index_.Remove(&t);
    patch_jobs_.erase(it->first);  // a patched image still being composed for it: dropped
    patch_memory_hashes_.erase(it->first);
    it = textures_.erase(it);
    any = true;
  }
  if (any) {
    fast_.clear();
    last_used_ = nullptr;
    ++version_;
  }
}

VkImageView TextureCache::View(const uint32_t fetch[6], ViewType type, std::string& error, bool is_signed) {
  last_view_scaled_ = false;
  last_view_direct_ = false;
  last_view_patched_ = false;
  last_used_ = nullptr;
  if (const uint64_t g = patches_->generation(); g != patches_seen_) {
    // Patches set or removed: views remembered by fetch constant are checked again.
    patches_seen_ = g;
    fast_.clear();
    ++version_;
  }
  if (patch_job_done_->load(std::memory_order_acquire) && patch_job_done_->exchange(false)) {
    // A patched image composed: the views remembered show the one before it; asked again, they upload it.
    fast_.clear();
    ++version_;
  }
  if (any_changed_.load(std::memory_order_acquire) || CpuWritesDue()) TakeChanges();
  const std::array<uint32_t, 8> fast_key = {fetch[0], fetch[1], fetch[2], fetch[3], fetch[4], fetch[5], uint32_t(type),
                                            uint32_t(is_signed)};
  if (const auto it = fast_.find(fast_key);
      it != fast_.end() && (watch_ || it->second.epoch == epoch_) && it->second.version == version_) {
    const FastView* hit = &it->second;
    last_view_scaled_ = hit->scaled;
    last_view_patched_ = hit->patched;
    last_used_ = hit->used;
    *last_used_ = epoch_;
    return hit->view;
  }
  return ViewMiss(fetch, type, error, is_signed, fast_key);
}

// View's work when the fetch constant's view is not remembered (or no longer valid): out of line, so the remembered
// case (most draws) runs a short function.
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#endif
bool TextureCache::Sampleable(VkFormat format) {
  for (const auto& [known, usable] : sampleable_) {
    if (known == format) return usable;
  }
  VkFormatProperties props{};
  device_.fn().vkGetPhysicalDeviceFormatProperties(device_.physical(), format, &props);
  constexpr VkFormatFeatureFlags kNeeded = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
  const bool usable = (props.optimalTilingFeatures & kNeeded) == kNeeded;
  sampleable_.emplace_back(format, usable);
  return usable;
}

namespace {
uint32_t SourceRows(const TextureCache::GpuSource& s) { return s.height / std::max(s.scale, 1u); }
uint64_t SourceRowBytes(const TextureCache::GpuSource& s) {
  return uint64_t((s.pitch + 31) & ~31u) * ResolveTexelBytes(s.format);
}
// The end of the guest memory `rows` rows of a source at `base` take: whole 32-row tiles, in whole 4 KB (the tiled
// layout interleaves the 32x32 tiles of texels under 4 bytes within 4 KB).
uint64_t SourceEnd(uint32_t base, const TextureCache::GpuSource& s, uint32_t rows) {
  return uint64_t(base) + ((SourceRowBytes(s) * ((uint64_t(rows) + 31) & ~31ull) + 4095) & ~4095ull);
}
uint64_t SourceEnd(uint32_t base, const TextureCache::GpuSource& s) { return SourceEnd(base, s, SourceRows(s)); }
}  // namespace

VkImageView TextureCache::ViewMiss(const uint32_t fetch[6], ViewType type, std::string& error, bool is_signed,
                                   const std::array<uint32_t, 8>& fast_key) {
  const TextureFetch t = TextureFetch::Parse(fetch);
  // Not a texture (a slot the title left unset): an empty texture, as the reference binds a null one, rather than
  // the draw dropped.
  if (t.type != 2) return Empty(type, error);
  // The data dimension (fetch constant word 5): 0 1D, 1 2D or stacked, 2 3D, 3 cube.
  const ViewType matching = t.dimension == 3 ? ViewType::kCube : t.dimension == 2 ? ViewType::k3D : ViewType::k2DArray;
  if (type != matching) return Empty(type, error);
  // A 1D texture: a 2D image one row high (the shaders sample it as a 2D array).
  if (t.dimension == 0 && t.width > device_.properties().limits.maxImageDimension2D) {
    return error = "1D texture of " + std::to_string(t.width) + " texels wider than the device's 2D images (not yet)",
           VK_NULL_HANDLE;
  }
  const bool cube = t.dimension == 3, volume = t.dimension == 2;
  // The layers of the host image (stacked slices, cube faces) and its depth (a 3D texture's z slices).
  const uint32_t layers = volume ? 1 : t.depth, image_depth = volume ? t.depth : 1;
  const TextureFormatInfo* info = GuestTextureFormat(t.format);
  if (!info) return error = "texture format " + std::to_string(t.format) + " not handled yet", VK_NULL_HANDLE;
  if (is_signed && info->signed_format == VK_FORMAT_UNDEFINED) {
    return error = "signed texture format " + std::to_string(t.format) + " (not yet)", VK_NULL_HANDLE;
  }
  if (!Sampleable(info->format) || (is_signed && !Sampleable(info->signed_format))) {
    return error = "texture format " + std::to_string(t.format) + ": host format " +
                   std::to_string(uint32_t(is_signed ? info->signed_format : info->format)) +
                   " not sampleable on this device",
           VK_NULL_HANDLE;
  }
  // Signed views of the same bits need a mutable-format image.
  const bool mutable_format = info->signed_format != VK_FORMAT_UNDEFINED && info->signed_format != info->format;

  // The levels, and a hash of the guest memory each spans (a level's slices at its stride, the packed tail's tile).
  uint32_t first_level, last_level;
  t.Levels(first_level, last_level);
  uint32_t span_begin = UINT32_MAX, span_end = 0;
  // The memory the levels read, in disjoint ranges: the base level and the mip levels apart (the memory between them
  // is not the texture's: a resolve there is no write into it).
  std::array<std::pair<uint32_t, uint32_t>, 16> range_list;
  uint32_t range_count = 0;
  for (uint32_t level = first_level; level <= last_level; ++level) {
    const Placement p = Place(t, *info, level);
    const uint64_t bytes = p.extent_bytes;
    if (!p.address || p.address + bytes > mirror_bytes_) return error = "texture outside the mirrored memory", VK_NULL_HANDLE;
    span_begin = std::min(span_begin, p.address);
    span_end = std::max(span_end, uint32_t(p.address + bytes));
    const uint32_t begin = p.address, end = uint32_t(p.address + bytes);
    bool merged = false;
    for (uint32_t i = 0; i < range_count && !merged; ++i) {
      auto& r = range_list[i];
      if (begin <= r.second && r.first <= end) {
        r.first = std::min(r.first, begin), r.second = std::max(r.second, end);
        merged = true;
      }
    }
    if (!merged && range_count < range_list.size()) range_list[range_count++] = {begin, end};
  }
  const std::span<const std::pair<uint32_t, uint32_t>> ranges(range_list.data(), range_count);
  const uint32_t levels = last_level + 1;

  // A patched texture (texture_patches.h): its own host image, the guest's content enlarged with the regions over it.
  if (!patches_->empty() && t.dimension == 1 && t.depth == 1) {
    if (const auto patch = patches_->Find(t.base); patch && patch->width == t.width && patch->height == t.height) {
      return PatchedView(fetch, t, *info, *patch, fast_key, is_signed, error);
    }
  }

  // A resolve's destination left on the GPU, read as it is: copied from there (no memory read, no hash).
  // Each slice of a 2D or stacked texture (one level) that a resolve wrote there: all of them, or none.
  std::vector<const GpuSource*> sources;
  // Banded: one slice made of resolves one under the other (a title resolving a frame drawn in tiles band by band to
  // consecutive memory, Mirror's Edge's depth in two predicated tiles), the guest row each band starts at.
  std::vector<uint32_t> band_rows, band_slices;
  // Composed bands: each one's first row in its source and its rows (empty: from its source's top, all its rows).
  std::vector<uint32_t> band_source_rows, band_heights;
  // Each slice's first row in its source (0 but in a source holding the slices above it too).
  std::vector<uint32_t> source_rows;
  // Partial: one slice whose source holds fewer rows than the texture (the last resolve there covered less of it:
  // Mirror's Edge resolves shadow maps of 64 to 864 rows to one address and samples an 864x864 texture over it).
  // Memory below those rows holds what earlier resolves left there; the texture keeps its own rows below, which
  // hold the same (no read of guest memory, which a live title may be writing back meanwhile).
  bool partial = false;
  // Made of a depth source's words (SetDepthWords), not copied from its image.
  bool depth_words = false;
  uint64_t source_generation = 0;
  // k_1_5_5_5: a resolve's R16_UINT image holds the A1R5G5B5 words this texture's image holds (copied, not viewed).
  if (t.tiled && t.dimension == 1 && first_level == 0 && last_level == 0 &&
      (info->convert == TextureFormatInfo::kNone || info->convert == TextureFormatInfo::kDepthUnorm24 ||
       info->convert == TextureFormatInfo::kDepthFloat24 || info->convert == TextureFormatInfo::kSwapRedBlue1555)) {
    const bool depth_texture = info->convert == TextureFormatInfo::kDepthUnorm24 ||
                               info->convert == TextureFormatInfo::kDepthFloat24;
    const uint32_t slice_stride = Place(t, *info, 0).slice_stride;
    // A source at `address` holding this texture's bytes in its layout (and its rows down to `rows`).
    auto fits = [&](const GpuSource& c, uint32_t rows, bool overlaid = false) {
      const bool same_bytes =
          info->convert == TextureFormatInfo::kSwapRedBlue1555
              ? c.format == VK_FORMAT_R16_UINT
              : c.format == info->format || (c.format == VK_FORMAT_B8G8R8A8_UNORM && info->format == VK_FORMAT_R8G8B8A8_UNORM) ||
          (c.format == VK_FORMAT_R16G16_SNORM && info->format == VK_FORMAT_R16G16_UNORM) ||
          (c.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 && info->format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
      return same_bytes && (overlaid || !c.overlaid) && c.depth == depth_texture && c.pitch == t.pitch && c.endian == t.endian &&
             (sources.empty() || c.scale == sources[0]->scale) && t.width * c.scale <= c.width &&
             rows * c.scale <= ((c.height / c.scale + 31) & ~31u) * c.scale;
    };
    auto usable = [&](uint32_t address, uint32_t rows) -> const GpuSource* {
      const auto it = gpu_sources_.find(address);
      return it != gpu_sources_.end() && fits(it->second, rows) ? &it->second : nullptr;
    };
    // Or a source whose rows reach over `address`, a whole number of 32-row tiles below its base (a stacked texture's
    // next slice resolved right below the first: the two joined into one image, `top` the slice's first row there):
    // the newest of the sources over `address` (one at `address` itself included), when it is such a one.
    auto within = [&](uint32_t address, uint32_t rows, uint32_t& top) -> const GpuSource* {
      if (info->block_size != 1) return nullptr;
      const uint64_t row_bytes = uint64_t((t.pitch + 31) & ~31u) * info->block_bytes;
      auto it = gpu_sources_.upper_bound(address);
      const GpuSource* newest = nullptr;
      uint32_t newest_base = 0;
      uint64_t latest_order = 0;  // the last set of the sources over `address`
      for (uint32_t looked = 0; it != gpu_sources_.begin() && looked < 16; ++looked) {
        --it;
        const GpuSource& c = it->second;
        if (address >= SourceEnd(it->first, c)) continue;
        latest_order = std::max(latest_order, c.order);
        if (!newest || c.generation > newest->generation) newest = &c, newest_base = it->first;
      }
      if (!newest || newest_base == address) return nullptr;
      const uint64_t delta = uint64_t(address) - newest_base;
      if (delta % (row_bytes * 32)) return nullptr;
      top = uint32_t(delta / row_bytes);
      // Overlaid (a newer resolve wrote over its first rows), it still holds this texture's when they lie below the
      // newer ones: the last set of the sources over the texture's first row, the newer ones end above it (a source
      // starting below would have trimmed it above its own base). Far Cry 3 resolves 640x352 to 14260000, joined at
      // row 160 of an image at 141FC000 whose first 160 rows the next 352-row resolve to 14184000 wrote over: the
      // texture at 14260000 read memory instead, which held another resolve (noise over the lit scene's bottom rows).
      if (newest->overlaid && newest->order == latest_order) {
        return fits(*newest, top + rows, /*overlaid=*/true) ? newest : nullptr;
      }
      return usable(newest_base, top + rows);
    };
    for (uint32_t slice = 0; slice < t.depth; ++slice) {
      const uint32_t address = (t.base & 0x1FFFFFFF) + slice * slice_stride;
      uint32_t top = 0;
      const GpuSource* s = usable(address, t.height);
      if (!s) s = within(address, t.height, top);
      if (!s) {
        sources.clear();
        source_rows.clear();
        break;
      }
      sources.push_back(s);
      source_rows.push_back(top);
      source_generation = source_generation * 0x9E3779B97F4A7C15ull + s->generation;
    }
    // Each slice over resolves one under the other: each band's rows a whole number of 32-row tiles (where the tiled
    // layout's rows are consecutive in memory) but the last. A frame drawn in tiles band by band and resolved to
    // consecutive memory (Mirror's Edge's depth in two predicated tiles); a stacked texture's slices each so
    // (Split/Second's 2x MSAA depth, its two samples resolved to two slices in three bands each).
    if (sources.empty() && info->block_size == 1) {
      const uint64_t row_bytes = uint64_t((t.pitch + 31) & ~31u) * info->block_bytes;
      bool whole = true;
      for (uint32_t slice = 0; slice < t.depth && whole; ++slice) {
        const uint64_t slice_base = uint64_t(t.base & 0x1FFFFFFF) + uint64_t(slice) * slice_stride;
        uint32_t row = 0;
        while (row < t.height) {
          const uint64_t address = slice_base + row * row_bytes;
          if (address > 0x1FFFFFFF) break;
          const auto it = gpu_sources_.find(uint32_t(address));
          if (it == gpu_sources_.end()) break;
          const uint32_t rows = it->second.height / it->second.scale;
          const GpuSource* s = rows ? usable(uint32_t(address), std::min(rows, t.height - row)) : nullptr;
          if (!s || (rows % 32 && row + rows < t.height)) break;
          sources.push_back(s);
          band_rows.push_back(row);
          band_slices.push_back(slice);
          source_generation = source_generation * 0x9E3779B97F4A7C15ull + s->generation;
          row += rows;
        }
        whole = row >= t.height;
      }
      if (!whole || sources.size() < 2 * size_t(t.depth)) {
        sources.clear();
        band_rows.clear();
        band_slices.clear();
        source_generation = 0;
      }
    }
    // Composed: one slice whose rows the newest resolve over each of them wrote, each source starting a whole number of
    // 32-row tiles above, in or below the texture's first row (a frame resolved in predicated tiles whose bands
    // overlap and land in any order, a band starting above the texture's base).
    if (sources.empty() && t.depth == 1 && info->block_size == 1 && t.height) {
      const uint64_t row_bytes = uint64_t((t.pitch + 31) & ~31u) * info->block_bytes;
      const int64_t begin = int64_t(t.base & 0x1FFFFFFF);
      const int64_t end = begin + int64_t(row_bytes) * ((t.height + 31) & ~31u);
      struct Piece {
        const GpuSource* source;
        int64_t first_row;
      };
      std::vector<Piece> pieces;
      auto it = gpu_sources_.lower_bound(uint32_t(std::min<int64_t>(end, 0x20000000)));
      for (uint32_t looked = 0; it != gpu_sources_.begin() && looked < 32; ++looked) {
        --it;
        const GpuSource& c = it->second;
        const uint32_t c_rows = c.height / std::max(c.scale, 1u);
        const int64_t delta = int64_t(it->first) - begin;
        if (!c_rows || delta % int64_t(row_bytes * 32)) continue;
        const int64_t first_row = delta / int64_t(row_bytes);
        if (first_row + int64_t(c_rows) <= 0 || first_row >= int64_t(t.height)) continue;
        if (!fits(c, uint32_t(std::min<int64_t>(c_rows, int64_t(t.height) - first_row)), true)) continue;
        if (!pieces.empty() && c.scale != pieces[0].source->scale) continue;
        pieces.push_back({&c, first_row});
      }
      std::sort(pieces.begin(), pieces.end(),
                [](const Piece& a, const Piece& b) { return a.source->order < b.source->order; });
      std::vector<int32_t> owner(t.height, -1);
      for (size_t i = 0; i < pieces.size(); ++i) {
        const int64_t from = std::max<int64_t>(pieces[i].first_row, 0);
        const int64_t to = std::min<int64_t>(pieces[i].first_row + pieces[i].source->height / pieces[i].source->scale,
                                             t.height);
        for (int64_t row = from; row < to; ++row) owner[row] = int32_t(i);
      }
      if (pieces.size() > 1 && std::find(owner.begin(), owner.end(), -1) == owner.end()) {
        for (uint32_t row = 0; row < t.height;) {
          uint32_t next = row;
          while (next < t.height && owner[next] == owner[row]) ++next;
          const Piece& piece = pieces[owner[row]];
          sources.push_back(piece.source);
          band_rows.push_back(row);
          band_slices.push_back(0);
          band_source_rows.push_back(uint32_t(int64_t(row) - piece.first_row));
          band_heights.push_back(next - row);
          source_generation = source_generation * 0x9E3779B97F4A7C15ull + piece.source->generation;
          row = next;
        }
      }
    }
    if (sources.empty() && t.depth == 1) {
      const uint32_t address = t.base & 0x1FFFFFFF;
      const auto it = gpu_sources_.find(address);
      const uint32_t rows = it == gpu_sources_.end() ? 0 : it->second.height / it->second.scale;
      if (rows && rows < t.height) {
        // Only over a texture that already holds its rows below (read from memory or copied before): a new one would
        // have nothing there to keep, and is read from memory instead.
        const GpuSource* s = usable(address, rows);
        const auto kept = s ? textures_.find({fetch[0] & 0xFFC00003, fetch[1], fetch[2], fetch[5] & 0xFFFFFE00,
                                              (fetch[4] & 0x3FC) | (s->scale > 1 ? 1u : 0u)})
                            : textures_.end();
        if (kept != textures_.end() && kept->second && (kept->second->gpu_generation || kept->second->content_hash)) {
          sources.push_back(s);
          source_generation = s->generation;
          partial = true;
        }
      }
    }
    // A k_8_8_8_8 texture over a depth resolve (the same base, pitch and byte order, within its rows): the resolve's
    // depth words as a write-back leaves them in memory, made on the GPU (SetDepthWords). Far Cry 3 samples its depth
    // so beside the k_24_8 texture over it; read from memory, it was written back and uploaded every frame.
    if (sources.empty() && t.depth == 1 && depth_words_record_ && info->format == VK_FORMAT_R8G8B8A8_UNORM &&
        info->convert == TextureFormatInfo::kNone && !is_signed) {
      const auto it = gpu_sources_.find(t.base & 0x1FFFFFFF);
      if (it != gpu_sources_.end()) {
        const GpuSource& c = it->second;
        if (c.depth && c.scale == 1 && !c.overlaid && c.pitch == t.pitch && c.endian == t.endian && t.width <= c.width &&
            t.height <= ((c.height + 31) & ~31u) && depth_words_prepare_(c, t.width, std::min(t.height, c.height))) {
          sources.push_back(&c);
          source_generation = c.generation;
          depth_words = true;
        }
      }
    }
  }
  const bool source = !sources.empty();
  // Texels a guest texel along each axis: a scaled source's (its texture is a slot of its own, never one read from
  // memory at the guest resolution).
  const uint32_t scale = source ? sources[0]->scale : 1;
  if (source && sources.size() == 1 && source_view_ && sources[0]->width == t.width * scale &&
      sources[0]->height == t.height * scale && (!is_signed || info->signed_format == info->format)) {
    // One slice of the source's exact size: sampled in place. The bytes as a copy would carry them: the same format,
    // or a red/blue swapped one (a resolve with the swap) whose view swaps red and blue back.
    const GpuSource& s = *sources[0];
    const bool swap_red_blue = (s.format == VK_FORMAT_B8G8R8A8_UNORM && info->format == VK_FORMAT_R8G8B8A8_UNORM) ||
                               (s.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 &&
                                info->format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    if (s.format == info->format || swap_red_blue) {
      VkComponentSwizzle c[4];
      for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t guest = (t.swizzle >> (3 * i)) & 7;
        uint32_t host = guest >= 4 ? (guest & 5) : (info->swizzle >> (3 * guest)) & 7;
        if (swap_red_blue && (host == 0 || host == 2)) host ^= 2;
        c[i] = Component(host);
      }
      if (VkImageView view = source_view_(s, s.format, {c[0], c[1], c[2], c[3]})) {
        last_view_scaled_ = scale > 1;
        last_view_direct_ = true;
        ++direct_views_;
        return view;  // not kept in fast_: valid for the draws recorded next only
      }
    }
  }
  const std::array<uint32_t, 5> key = {fetch[0] & 0xFFC00003, fetch[1], fetch[2], fetch[5] & 0xFFFFFE00,
                                       (fetch[4] & 0x3FC) | (scale > 1 ? 1u : 0u)};
  const auto slot_entry = textures_.try_emplace(key).first;
  auto& slot = slot_entry->second;
  // For diagnostics: a GPU source within this texture's memory it could not use, and why.
  if (!source && Diagnosing()) NoteSourceMiss(t, *info, first_level, last_level, ranges.data(), ranges.size());
  // The content is hashed again only when memory may have changed since it last was (MemoryChanged, NewFrame).
  uint64_t hash = slot ? slot->content_hash : 0;
  // Memory only: the key holds what lays the data out, and sampling fields (clamp, filters) the title changes
  // between uses of one texture must not make it look new.
  // Watched memory: hashed again only once a write was reported (validated reset to 0); otherwise once a frame.
  const bool stale = !slot || (watch_ ? slot->validated == 0 : slot->validated != epoch_) || slot->gpu_generation;
  if (!source && stale) {
    if (before_read_) {
      for (const auto& [begin, end] : ranges) before_read_(begin, end);
    }
    if (watch_) watch_(span_begin, span_end);  // armed before reading: a write from now on is reported
    hash = 0xCBF29CE484222325ull;
    const auto hash_start = std::chrono::steady_clock::now();
    for (uint32_t level = first_level; level <= last_level; ++level) {
      const Placement p = Place(t, *info, level);
      hash = hash * 0x100000001B3ull ^ HashMemory(physical_ + p.address, p.extent_bytes);
    }
    ns_hash_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - hash_start).count());
  }
  const Functions& f = device_.fn();
  const bool had_content = slot && (slot->gpu_generation || slot->content_hash);
  if (!slot) {
    const auto create_start = std::chrono::steady_clock::now();
    slot = std::make_unique<Texture>();
    VkImageCreateInfo info_ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info_ci.flags = (cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0) | (mutable_format ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0);
    info_ci.imageType = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info_ci.format = info->format;
    info_ci.extent = {t.width * scale, t.height * scale, image_depth};
    info_ci.mipLevels = levels;
    info_ci.arrayLayers = layers;  // stacked textures: one layer a slice; cubes: a face
    info_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    info_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    info_ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    // R32F: a depth resolve may store into it in place of a copy (FusedDepthTarget).
    if (info->format == VK_FORMAT_R32_SFLOAT && !volume && !cube) info_ci.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (f.vkCreateImage(device_.device(), &info_ci, nullptr, &slot->image.image) != VK_SUCCESS) {
      return error = "texture image", VK_NULL_HANDLE;
    }
    VkMemoryRequirements req;
    f.vkGetImageMemoryRequirements(device_.device(), slot->image.image, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = device_.MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    const Device::BindingLabel label(device_, "texture %ux%ux%u format %u levels %u at guest 0x%08X", info_ci.extent.width,
                                     info_ci.extent.height, info_ci.extent.depth, unsigned(info_ci.format), levels, t.base);
    if (alloc.memoryTypeIndex == UINT32_MAX || f.vkAllocateMemory(device_.device(), &alloc, nullptr, &slot->image.memory) != VK_SUCCESS) {
      return error = "texture memory", VK_NULL_HANDLE;
    }
    f.vkBindImageMemory(device_.device(), slot->image.image, slot->image.memory, 0);
    ++images_created_;
    ns_create_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - create_start).count());
    slot->image.format = info->format;
    slot->image.width = t.width * scale;
    slot->image.height = t.height * scale;
    slot->image.usage = info_ci.usage;
    slot->image.layers = layers;
  }

  slot->validated = epoch_;
  SetSpan(slot_entry->first, *slot, span_begin, span_end);
  if (source) {
    if (slot->gpu_generation != source_generation) {
      Image& image = slot->image;
      if (Diagnosing()) {
        // For diagnostics: why this copy was not a view of the source's image.
        const GpuSource& s = *sources[0];
        char why[240];
        const char* kind = sources.size() > 1 ? (band_rows.empty() ? "stacked" : "banded") : partial ? "partial"
                           : (source_rows.size() == 1 && source_rows[0]) ? "below another"
                           : !source_view_ ? "no view callback"
                           : (s.width != t.width * scale || s.height != t.height * scale) ? "size"
                           : (is_signed && info->signed_format != info->format) ? "signed"
                           : s.format != info->format ? "format" : "view refused";
        std::snprintf(why, sizeof(why), "%s: fmt %u (vk %u) %ux%u depth %u from %s source vk %u %ux%u scale %u, %zu sources",
                      kind, t.format, uint32_t(info->format), t.width, t.height, t.depth, s.depth ? "depth" : "colour",
                      uint32_t(s.format), s.width, s.height, s.scale, sources.size());
        auto& entry = source_copies_[why];
        ++entry.first;
        entry.second += uint64_t(t.width) * t.height * t.depth * scale * scale;
        // Which of the sources changed since this texture's last copy (the others' rows copied again as they were).
        uint32_t changed = 0;
        const bool same_sources = slot->source_generations.size() == sources.size();
        for (size_t i = 0; i < sources.size(); ++i) {
          changed += !same_sources || slot->source_generations[i] != sources[i]->generation;
        }
        char changes[120];
        std::snprintf(changes, sizeof(changes), "%s: %u of %zu sources changed%s", kind, changed, sources.size(),
                      same_sources ? "" : " (first copy or other sources)");
        ++source_copies_[changes].first;
        slot->source_generations.clear();
        for (const GpuSource* s : sources) slot->source_generations.push_back(s->generation);
      }
      if (source_for_copy_) {
        for (const GpuSource* s : sources) source_for_copy_(*s);
      }
      uint32_t copy_height = t.height * scale;  // the rows every slice's source holds (banded: the bands do)
      if (band_rows.empty()) {
        for (size_t i = 0; i < sources.size(); ++i) {
          const uint32_t top = i < source_rows.size() ? source_rows[i] * scale : 0;
          copy_height = std::min(copy_height, sources[i]->height > top ? sources[i]->height - top : 0);
        }
      } else {
        for (size_t i = 0; i < sources.size() && band_heights.empty(); ++i) {
          if (i + 1 == sources.size() || band_slices[i + 1] != band_slices[i]) {
            copy_height = std::min(copy_height, band_rows[i] * scale + sources[i]->height);
          }
        }
      }
      // Depth resolves over several sources each stored into this image as they were resolved (FusedDepthTarget),
      // every row covered: it holds what the copy would write.
      const bool fusable = !fused_off_ && sources[0]->depth && scale == 1 && sources.size() > 1 &&
                           copy_height == t.height * scale && (image.usage & VK_IMAGE_USAGE_STORAGE_BIT);
      // Each source's place in the image: the row its top lands on, the layer (a source two places read: none).
      std::map<uint32_t, Texture::FusedMark> placed;
      bool twice = false;
      for (size_t i = 0; i < sources.size() && fusable; ++i) {
        Texture::FusedMark mark{sources[i]->written, 0, 0};
        if (band_rows.empty()) {
          mark.layer = uint32_t(i);
          mark.y = -int32_t(i < source_rows.size() ? source_rows[i] : 0);
        } else {
          mark.layer = band_slices[i];
          mark.y = int32_t(band_rows[i]) - int32_t(band_heights.empty() ? 0 : band_source_rows[i]);
        }
        const auto [it, added] = placed.try_emplace(sources[i]->base, mark);
        if (!added && (it->second.y != mark.y || it->second.layer != mark.layer)) twice = true;
      }
      bool fused = fusable && !twice && had_content;
      const char* unfused = !fusable ? nullptr : twice ? "a source at two places" : !had_content ? "first sampling" : nullptr;
      uint64_t oldest = ~0ull;
      for (const auto& [base, mark] : placed) {
        const auto written = slot->fused_written.find(base);
        if (written != slot->fused_written.end()) oldest = std::min(oldest, written->second.seq);
      }
      for (const auto& [base, mark] : placed) {
        if (!fused) break;
        const auto written = slot->fused_written.find(base);
        fused = written != slot->fused_written.end() && written->second.generation == mark.generation &&
                written->second.y == mark.y && written->second.layer == mark.layer;
        if (!fused) {
          unfused = written == slot->fused_written.end()                      ? "a source not held"
                    : written->second.y != mark.y || written->second.layer != mark.layer ? "a source moved"
                    : written->second.generation < mark.generation           ? "a source written past the texture"
                                                                              : "a source older than the texture";
        }
      }
      // Another source's texels taken after the oldest of these (the image read in another arrangement of resolves
      // between): they may lie over these.
      for (const auto& [base, mark] : slot->fused_written) {
        if (!fused) break;
        if (!placed.count(base) && mark.seq > oldest) fused = false, unfused = "another source written over them";
      }
      if (unfused && Diagnosing()) {
        char why[160];
        std::snprintf(why, sizeof(why), "fused depth copy made: %s (%ux%u depth %u, %zu sources)", unfused, t.width,
                      t.height, t.depth, sources.size());
        ++source_copies_[why].first;
      }
      auto copy = [&](VkCommandBuffer cb) {
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        // A partial source over a texture that held content: its rows below kept (no discard, no clear).
        const bool keep_below = partial && had_content;
        barrier.oldLayout = keep_below ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        f.vkCmdPipelineBarrier2(cb, &dependency);
        if (copy_height < t.height * scale && !keep_below) {
          // Rows below the source (within its last tile): zeros, then the copy over the rest.
          const VkClearColorValue zero{};
          f.vkCmdClearColorImage(cb, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &barrier.subresourceRange);
          VkMemoryBarrier2 cleared{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
          cleared.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
          cleared.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
          cleared.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
          cleared.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
          VkDependencyInfo after_clear{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
          after_clear.memoryBarrierCount = 1;
          after_clear.pMemoryBarriers = &cleared;
          f.vkCmdPipelineBarrier2(cb, &after_clear);
        }
        if (depth_words) depth_words_record_(cb, *sources[0], image.image, t.width, copy_height);
        // The destination's bytes as they are (a B8G8R8A8 or A2R10G10B10 source is a resolve with the red/blue swap).
        for (uint32_t slice = 0; slice < uint32_t(sources.size()) && !depth_words; ++slice) {
          VkImageCopy region{};
          region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
          region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, band_rows.empty() ? slice : band_slices[slice], 1};
          region.extent = {t.width * scale, copy_height, 1};
          if (band_rows.empty() && slice < source_rows.size()) region.srcOffset = {0, int32_t(source_rows[slice] * scale), 0};
          if (!band_rows.empty()) {
            // Band `slice`: its source's rows from the top, at its rows of the texture.
            const uint32_t top = band_rows[slice] * scale;
            region.dstOffset = {0, int32_t(top), 0};
            region.extent.height = std::min(sources[slice]->height, t.height * scale - top);
            if (!band_heights.empty()) {
              region.srcOffset = {0, int32_t(band_source_rows[slice] * scale), 0};
              region.extent.height = band_heights[slice] * scale;
            }
          }
          f.vkCmdCopyImage(cb, sources[slice]->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        }
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        f.vkCmdPipelineBarrier2(cb, &dependency);
      };
      if (fused) {
        ++fused_skips_;
      } else if (recorder_) {
        copy(recorder_());
      } else if (!device_.Submit(copy)) {
        return error = "texture copy from a resolve", VK_NULL_HANDLE;
      }
      // The image now holds each source's texels at their generation. Depth sources: each one's resolves store
      // into it from now on (one at a single row and layer here; a source two slices read is left copying).
      const uint64_t seq = ++slot->fused_seq;
      for (const auto& [base, mark] : placed) {
        std::vector<Fused>& entries = fused_[base];
        std::erase_if(entries, [&](const Fused& e) { return e.key == key; });
        if (twice) continue;
        Texture::FusedMark& held = slot->fused_written[base] = mark;
        held.seq = seq;
        const GpuSource* s = nullptr;
        for (const GpuSource* c : sources) s = c->base == base ? c : s;
        if (entries.size() >= kFusedTargets) entries.erase(entries.begin());  // the longest learned gives way
        entries.push_back(Fused{key, mark.y, mark.layer, s->pitch, mark.generation, s->image});
      }
      slot->gpu_generation = source_generation;
      slot->content_hash = 0;  // read from memory again once the source is gone
      ++gpu_copies_;
      depth_word_copies_ += depth_words;
    }
  } else if (slot->content_hash != hash) {
    slot->gpu_generation = 0;
    slot->fused_written.clear();
    // Every level's blocks, one after the other (levels below the first are never sampled: left as they are), at
    // offsets aligned for any texel size. A format with no conversion is untiled straight into the staging memory
    // (written once, never read back: it may be write-combined); the others are loaded and converted in cached memory,
    // then copied there.
    const auto load_start = std::chrono::steady_clock::now();
    std::vector<VkBufferImageCopy>& regions = upload_regions_;
    regions.clear();
    size_t upload_bytes = 0;
    for (uint32_t level = first_level; level <= last_level; ++level) {
      VkBufferImageCopy region{};
      region.bufferOffset = upload_bytes;
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, layers};
      region.imageExtent = {std::max(t.width >> level, 1u), std::max(t.height >> level, 1u), std::max(image_depth >> level, 1u)};
      regions.push_back(region);
      upload_bytes += LevelBlockBytes(t, *info, level);
      upload_bytes = (upload_bytes + 15) & ~size_t(15);
    }
    // Straight into staging only where every store is a whole 16 or 8-byte group in row order (tiled 2D and linear
    // levels): a tiled 3D level is read block by block, and stores of a block at a time into write-combined memory
    // cost more than the copy they save.
    const bool direct = info->convert == TextureFormatInfo::kNone && t.endian <= 3 && !(volume && t.tiled);
    Buffer staging;
    uint64_t staging_ns = 0;
    if (direct) {
      const auto staging_start = std::chrono::steady_clock::now();
      if (!AcquireStaging(upload_bytes, staging)) return error = "texture staging", VK_NULL_HANDLE;
      staging_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - staging_start).count());
      for (const VkBufferImageCopy& region : regions) {
        if (!LoadLevelRaw(t, *info, region.imageSubresource.mipLevel, static_cast<uint8_t*>(staging.mapped) + region.bufferOffset,
                          error)) {
          std::vector<Buffer> unused{staging};
          RecycleStaging(unused);
          return VK_NULL_HANDLE;
        }
      }
    } else {
      // A conversion may grow the texels (10:11:11 to 16-bit RGBA, the decoded formats): the offsets follow the sizes.
      std::vector<uint8_t>& blocks = upload_blocks_;
      size_t at = 0;
      blocks.clear();
      for (VkBufferImageCopy& region : regions) {
        std::vector<uint8_t>& level_blocks = regions.size() == 1 ? blocks : upload_level_;  // one level: in place
        if (!LoadLevel(t, *info, region.imageSubresource.mipLevel, level_blocks, error)) return VK_NULL_HANDLE;
        region.bufferOffset = at;
        if (&level_blocks != &blocks) {
          blocks.resize(at);
          blocks.insert(blocks.end(), level_blocks.begin(), level_blocks.end());
        }
        at = (blocks.size() + 15) & ~size_t(15);
        blocks.resize(at);
      }
      upload_bytes = blocks.size();
    }
    CountSwapped(g_swapped.textures, upload_bytes);
    const uint64_t load_ns =
        uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - load_start).count()) -
        staging_ns;
    ns_load_ += load_ns;
    if (Diagnosing()) {
      UploadStats& u = upload_log_[{t.base & 0x1FFFFFFF, t.format, t.width, t.height,
                                    (t.tiled ? 1u : 0u) | (t.endian & 3) << 1 | (t.dimension & 3) << 3}];
      ++u.count, u.ns += load_ns, u.ns_max = std::max(u.ns_max, load_ns);
    }
    if (direct) {
      ns_upload_copy_ += staging_ns;
    } else {
      const auto staging_start = std::chrono::steady_clock::now();
      if (!AcquireStaging(upload_bytes, staging)) {
        return error = "texture staging", VK_NULL_HANDLE;
      }
      std::memcpy(staging.mapped, upload_blocks_.data(), upload_bytes);
      ns_upload_copy_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - staging_start).count());
    }
    Image& image = slot->image;
    auto record = [&](VkCommandBuffer cb) {
      VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
      barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      barrier.image = image.image;
      barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.imageMemoryBarrierCount = 1;
      dependency.pImageMemoryBarriers = &barrier;
      f.vkCmdPipelineBarrier2(cb, &dependency);
      f.vkCmdCopyBufferToImage(cb, staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(regions.size()),
                               regions.data());
      barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
      barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      f.vkCmdPipelineBarrier2(cb, &dependency);
    };
    if (recorder_) {
      record(recorder_());
      pending_staging_.push_back(staging);  // freed when the batch has run
    } else {
      const bool ok = device_.Submit(record);
      std::vector<Buffer> done{staging};
      RecycleStaging(done);
      if (!ok) return error = "texture upload", VK_NULL_HANDLE;
    }
    slot->content_hash = hash;
    ++uploads_;
  }

  // The view: the guest swizzle over the format's own (codes 6 and 7 read as 0 and 1, as the reference does).
  uint32_t host_swizzle = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t guest = (t.swizzle >> (3 * i)) & 7;
    host_swizzle |= (guest >= 4 ? (guest & 5) : (info->swizzle >> (3 * guest)) & 7) << (3 * i);
  }
  VkImageView& view = slot->views[host_swizzle | (is_signed ? 1u << 16 : 0u)];
  if (!view) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = slot->image.image;
    vi.viewType = cube     ? VK_IMAGE_VIEW_TYPE_CUBE
                  : volume ? VK_IMAGE_VIEW_TYPE_3D
                           : VK_IMAGE_VIEW_TYPE_2D_ARRAY;  // 2D textures are declared arrayed
    vi.format = is_signed ? info->signed_format : info->format;
    vi.components = {Component(host_swizzle & 7), Component((host_swizzle >> 3) & 7), Component((host_swizzle >> 6) & 7),
                     Component((host_swizzle >> 9) & 7)};
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
    if (f.vkCreateImageView(device_.device(), &vi, nullptr, &view) != VK_SUCCESS) {
      view = VK_NULL_HANDLE;
      return error = "texture view", VK_NULL_HANDLE;
    }
  }
  if (fast_.size() > 65536) fast_.clear();
  fast_[fast_key] = {view, epoch_, version_, scale > 1, false, &slot->used};
  last_view_scaled_ = scale > 1;
  slot->used = epoch_;
  last_used_ = &slot->used;
  return view;
}

VkImageView TextureCache::PatchedView(const uint32_t fetch[6], const TextureFetch& t, const TextureFormatInfo& info,
                                      const TexturePatch& patch, const std::array<uint32_t, 8>& fast_key, bool is_signed,
                                      std::string& error) {
  if (is_signed) return error = "a patched texture read signed (not handled)", VK_NULL_HANDLE;
  // A slot of its own (layout bit 1), apart from the same texture unpatched.
  const std::array<uint32_t, 5> key = {fetch[0] & 0xFFC00003, fetch[1], fetch[2], fetch[5] & 0xFFFFFE00,
                                       (fetch[4] & 0x3FC) | 2u};
  const auto slot_entry = textures_.try_emplace(key).first;
  auto& slot = slot_entry->second;
  const Placement p = Place(t, info, 0);
  if (!p.address || uint64_t(p.address) + p.slice_stride > mirror_bytes_) return error = "texture outside the mirrored memory", VK_NULL_HANDLE;
  const uint32_t span_begin = p.address, span_end = p.address + p.slice_stride;
  // The guest's base level and the patch's version: either changing makes a new host image. The memory is hashed again
  // only when it may have changed; the patch's version counts at every view (a new patch over the same memory).
  uint64_t& memory_hash = patch_memory_hashes_[key];
  const bool stale = !slot || (watch_ ? slot->validated == 0 : slot->validated != epoch_);
  if (stale) {
    if (before_read_) before_read_(span_begin, span_end);
    if (watch_) watch_(span_begin, span_end);
    memory_hash = HashMemory(physical_ + span_begin, p.slice_stride);
  }
  const uint64_t hash = memory_hash * 0x100000001B3ull ^ (patch.version + 1);
  const Functions& f = device_.fn();
  const uint32_t s = patch.scale, width = t.width * s, height = t.height * s;
  uint32_t levels = 1;
  for (uint32_t m = std::max(width, height); m > 1; m >>= 1) ++levels;
  if (!slot) {
    slot = std::make_unique<Texture>();
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {width, height, 1};
    ci.mipLevels = levels;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (f.vkCreateImage(device_.device(), &ci, nullptr, &slot->image.image) != VK_SUCCESS) {
      slot.reset();
      return error = "patched texture image", VK_NULL_HANDLE;
    }
    VkMemoryRequirements req;
    f.vkGetImageMemoryRequirements(device_.device(), slot->image.image, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = device_.MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    const Device::BindingLabel label(device_, "patched texture %ux%u levels %u at guest 0x%08X", width, height, levels, t.base);
    if (alloc.memoryTypeIndex == UINT32_MAX || f.vkAllocateMemory(device_.device(), &alloc, nullptr, &slot->image.memory) != VK_SUCCESS) {
      f.vkDestroyImage(device_.device(), slot->image.image, nullptr);
      slot.reset();
      return error = "patched texture memory", VK_NULL_HANDLE;
    }
    f.vkBindImageMemory(device_.device(), slot->image.image, slot->image.memory, 0);
    ++images_created_;
    slot->image.format = VK_FORMAT_R8G8B8A8_UNORM;
    slot->image.width = width;
    slot->image.height = height;
  }
  slot->validated = epoch_;
  SetSpan(slot_entry->first, *slot, span_begin, span_end);
  // The host image is composed on a thread of its own (enlarging, the regions, the mips: milliseconds a page), so the
  // draws never wait for it: until it is ready, the previous image stays (and the views are not remembered, so the
  // next draws ask again). Only a page never shown before waits for its first image.
  std::shared_ptr<PatchJob>& job = patch_jobs_[key];
  if (slot->content_hash != hash && (!job || job->hash != hash)) {
    const auto decode_start = std::chrono::steady_clock::now();
    auto next = std::make_shared<PatchJob>();
    next->hash = hash;
    next->ready = next->promise.get_future();
    sys::RgbaImage guest;
    if (!DecodeRGBA8(fetch, 0, guest.width, guest.height, guest.pixels, error)) return VK_NULL_HANDLE;
    ns_load_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - decode_start).count());
    // Detached: a job replaced before it is done finishes alone (its result dropped), nothing waits for it.
    std::thread([next, signal = patch_job_done_, guest = std::move(guest), patch = TexturePatch(patch), levels]() {
      sys::RgbaImage composed;
      ComposePatched(guest, patch, composed);
      std::vector<sys::RgbaImage> mips;
      BuildMips(composed, mips);
      size_t bytes = 0;
      for (uint32_t level = 0; level < levels; ++level) bytes += (level ? mips[level - 1] : composed).pixels.size() * 4;
      next->blocks.reserve(bytes);
      for (uint32_t level = 0; level < levels; ++level) {
        const sys::RgbaImage& img = level ? mips[level - 1] : composed;
        VkBufferImageCopy region{};
        region.bufferOffset = next->blocks.size();
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        region.imageExtent = {img.width, img.height, 1};
        next->regions.push_back(region);
        const uint8_t* bytes_of = reinterpret_cast<const uint8_t*>(img.pixels.data());
        next->blocks.insert(next->blocks.end(), bytes_of, bytes_of + img.pixels.size() * 4);
      }
      next->promise.set_value();
      signal->store(true, std::memory_order_release);
    }).detach();
    job = std::move(next);
    fast_.clear();  // views of this texture remembered: asked again until the image is there
    ++version_;
  }
  const bool shown_before = slot->content_hash != 0;
  bool pending = false;
  if (slot->content_hash != hash && job && job->hash == hash) {
    pending = shown_before && job->ready.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
  }
  if (slot->content_hash != hash && job && job->hash == hash && !pending) {
    const auto wait_start = std::chrono::steady_clock::now();
    job->ready.wait();
    ns_load_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - wait_start).count());
    const std::vector<uint8_t>& blocks = job->blocks;
    const std::vector<VkBufferImageCopy>& regions = job->regions;
    Buffer staging;
    if (!AcquireStaging(blocks.size(), staging)) return error = "texture staging", VK_NULL_HANDLE;
    std::memcpy(staging.mapped, blocks.data(), blocks.size());
    Image& image = slot->image;
    auto record = [&](VkCommandBuffer cb) {
      VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
      barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      barrier.image = image.image;
      barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.imageMemoryBarrierCount = 1;
      dependency.pImageMemoryBarriers = &barrier;
      f.vkCmdPipelineBarrier2(cb, &dependency);
      f.vkCmdCopyBufferToImage(cb, staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(regions.size()),
                               regions.data());
      barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
      barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      f.vkCmdPipelineBarrier2(cb, &dependency);
    };
    if (recorder_) {
      record(recorder_());
      pending_staging_.push_back(staging);
    } else {
      const bool ok = device_.Submit(record);
      std::vector<Buffer> done{staging};
      RecycleStaging(done);
      if (!ok) return error = "patched texture upload", VK_NULL_HANDLE;
    }
    slot->content_hash = hash;
    ++uploads_;
    ++patched_uploads_;
    job.reset();
  }
  // The view: the guest swizzle over the format's own, as for any texture (the decoded texels are in the format's
  // component order).
  uint32_t host_swizzle = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t guest = (t.swizzle >> (3 * i)) & 7;
    host_swizzle |= (guest >= 4 ? (guest & 5) : (info.swizzle >> (3 * guest)) & 7) << (3 * i);
  }
  VkImageView& view = slot->views[host_swizzle];
  if (!view) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = slot->image.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.components = {Component(host_swizzle & 7), Component((host_swizzle >> 3) & 7), Component((host_swizzle >> 6) & 7),
                     Component((host_swizzle >> 9) & 7)};
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    if (f.vkCreateImageView(device_.device(), &vi, nullptr, &view) != VK_SUCCESS) {
      view = VK_NULL_HANDLE;
      return error = "patched texture view", VK_NULL_HANDLE;
    }
  }
  if (!pending) {
    if (fast_.size() > 65536) fast_.clear();
    fast_[fast_key] = {view, epoch_, version_, false, true, &slot->used};
  }
  // Not flagged resolution-scaled: the shaders see the guest's size (normalized coordinates sample the larger image
  // the same), whatever the renderer's scale and the patch's.
  last_view_scaled_ = false;
  last_view_patched_ = true;
  slot->used = epoch_;
  last_used_ = &slot->used;
  return view;
}

VkSampler TextureCache::Sampler(const uint32_t fetch[6], uint32_t mag, uint32_t min, uint32_t mip, uint32_t aniso) {
  const TextureFetch t = TextureFetch::Parse(fetch);
  if (mag == 3) mag = t.mag_filter;
  if (min == 3) min = t.min_filter;
  if (mip == 3) mip = t.mip_filter;
  if (aniso == 7) aniso = t.aniso;
  uint32_t first_level, last_level;
  t.Levels(first_level, last_level);
  // A patched texture (texture_patches.h) has a host image larger than the guest's, with its own mips: sampled with
  // them (unless the base map alone is asked), so a glyph drawn smaller than its host size does not alias.
  const bool patched = !patches_->empty() && t.dimension == 1 && mip != 2 && patches_->Find(t.base);
  const std::array<uint32_t, 10> key = {mag, min, mip, aniso, t.clamp_x, t.clamp_y, t.clamp_z, t.border_color, first_level,
                                        last_level | (patched ? 0x100u : 0u)};
  VkSampler& sampler = samplers_[key];
  if (sampler) return sampler;
  VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  si.magFilter = mag == 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
  si.minFilter = min == 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
  si.mipmapMode = mip == 1 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
  si.addressModeU = AddressMode(t.clamp_x);
  si.addressModeV = AddressMode(t.clamp_y);
  si.addressModeW = AddressMode(t.clamp_z);
  if (aniso >= 2 && aniso <= 5) {
    si.anisotropyEnable = VK_TRUE;
    si.maxAnisotropy = std::min(float(1u << (aniso - 1)), device_.properties().limits.maxSamplerAnisotropy);
  }
  // The fetch constant's level range; the base map filter (2) samples its first level only.
  si.minLod = float(first_level);
  si.maxLod = mip == 2 ? float(first_level) : patched ? VK_LOD_CLAMP_NONE : float(last_level);
  if (patched) si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  si.borderColor = t.border_color == 0   ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK
                   : t.border_color == 1 ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                                         : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
  if (device_.fn().vkCreateSampler(device_.device(), &si, nullptr, &sampler) != VK_SUCCESS) sampler = VK_NULL_HANDLE;
  return sampler;
}

void TextureCache::SetSpan(const std::array<uint32_t, 5>& key, Texture& texture, uint32_t begin, uint32_t end) {
  texture.begin = begin, texture.end = end;
  texture.key = &key;
  span_index_.Set(&texture, begin, end);
}

template <typename F>
bool TextureCache::ForEachOver(uint64_t begin, uint64_t end, F&& visit) const {
  if (span_lookup_ == SpanLookup::kIndex) return span_index_.Visit(begin, end, visit);
  if (span_lookup_ == SpanLookup::kCheck) {
    check_walk_.clear(), check_index_.clear();
    for (const auto& [key, t] : textures_) {
      if (t && t->begin < end && begin < t->end) check_walk_.push_back(t.get());
    }
    span_index_.Visit(begin, end, [&](Texture* t) { return check_index_.push_back(t), false; });
    std::sort(check_walk_.begin(), check_walk_.end());
    std::sort(check_index_.begin(), check_index_.end());
    ++index_checks_;
    if (check_walk_ != check_index_ && ++index_mismatches_ <= 16) {
      std::fprintf(stderr, "texture index check: [0x%llX, 0x%llX): the walk found %zu textures, the index %zu\n",
                   (unsigned long long)begin, (unsigned long long)end, check_walk_.size(), check_index_.size());
    }
  }
  for (const auto& [key, t] : textures_) {
    // (A texture being created right now has no entry yet, or an empty one: View reads memory after this.)
    if (t && t->begin < end && begin < t->end && visit(t.get())) return true;
  }
  return false;
}

// Whether a cached texture spans guest memory in [begin, end): only then may views cached by fetch constant be stale
// (a resolve every few draws otherwise sent every texture of the frame through the slow path again).
bool TextureCache::CachedOver(uint64_t begin, uint64_t end) const {
  return ForEachOver(begin, end, [](Texture*) { return true; });
}

bool TextureCache::CompressedOver(uint32_t begin, uint32_t end, uint32_t& base, uint32_t& format, uint64_t& age) const {
  // The most recently used one (the first in key order among equals).
  const std::array<uint32_t, 5>* found = nullptr;
  ForEachOver(begin, end, [&](Texture* t) {
    const uint32_t f = (*t->key)[1] & 0x3F;
    const bool compressed = f == 4 || (f >= 18 && f <= 20) || f == 49 || (f >= 51 && f <= 53) || (f >= 58 && f <= 60);
    const uint64_t t_age = epoch_ - t->used;
    if (compressed && (!found || t_age < age || (t_age == age && *t->key < *found))) {
      base = (*t->key)[1] & 0xFFFFF000, format = f, age = t_age;
      found = t->key;
    }
    return false;
  });
  return found != nullptr;
}

void TextureCache::FusedDepthTargets(uint32_t base, uint32_t pitch, VkImage image, std::vector<FusedTarget>& targets) {
  targets.clear();
  const auto it = fused_.find(base);
  if (it == fused_.end()) return;
  for (size_t i = 0; i < it->second.size();) {
    FusedTarget target;
    if (FusedDepthTarget(base, pitch, image, it->second[i], target)) {
      targets.push_back(target);
      ++i;
    } else {
      it->second.erase(it->second.begin() + i);  // copies again until it is learned anew
    }
  }
  if (it->second.empty()) fused_.erase(it);
}

bool TextureCache::FusedDepthTarget(uint32_t base, uint32_t pitch, VkImage image, Fused& entry, FusedTarget& target) {
  const auto slot = textures_.find(entry.key);
  const auto source = gpu_sources_.find(base);
  // Only into a texture holding resolves (gpu_generation: not one loaded from memory since), each of the source's
  // writes stored there as well (FusedDepthWritten). The resolve's own image the one the texture took: its source may
  // be gone meanwhile (a taller source above it, resolved again, covered it), each write into the image still stored.
  const bool own = image == entry.image &&
                   (source == gpu_sources_.end() || (source->second.image == entry.image && source->second.written == entry.generation));
  if (entry.pitch != pitch || slot == textures_.end() || !slot->second || !slot->second->image.image ||
      !slot->second->gpu_generation || !own ||
      !(slot->second->image.usage & VK_IMAGE_USAGE_STORAGE_BIT) || slot->second->image.format != VK_FORMAT_R32_SFLOAT ||
      entry.layer >= slot->second->image.layers) {
    if (Diagnosing()) {
      const char* why = entry.pitch != pitch ? "pitch" : slot == textures_.end() || !slot->second ? "texture gone"
                        : !slot->second->gpu_generation ? "texture from memory" : image != entry.image ? "resolve image changed"
                        : source->second.image != entry.image ? "source image changed"
                        : source->second.written != entry.generation ? "source written elsewhere" : "texture image";
      ++source_copies_[std::string("fused depth target refused: ") + why].first;
    }
    return false;  // the texture is gone (evicted) or another one now
  }
  Texture& texture = *slot->second;
  // A storage view of the layer, kept with the texture's other views (bit 20: not a swizzle's).
  VkImageView& view = texture.views[(1u << 20) | entry.layer];
  if (!view) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = texture.image.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R32_SFLOAT;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, entry.layer, 1};
    if (device_.fn().vkCreateImageView(device_.device(), &vi, nullptr, &view) != VK_SUCCESS) {
      texture.views.erase((1u << 20) | entry.layer);
      return false;
    }
  }
  target.image = texture.image.image;
  target.view = view;
  target.layer = entry.layer;
  target.x = 0, target.y = entry.y;
  target.width = texture.image.width, target.height = texture.image.height;
  return true;
}

void TextureCache::FusedDepthWritten(uint32_t base, uint64_t generation, int32_t x0, int32_t y0, uint32_t width,
                                     uint32_t height, uint32_t source_width, uint32_t source_height, VkImage image) {
  const auto it = fused_.find(base);
  if (it == fused_.end()) return;
  // FusedDepthTargets stored into the textures that took this image (as FusedDepthTarget: the source at `base` may
  // be gone, joined into a taller one above it).
  std::erase_if(it->second, [&](Fused& entry) {
    const auto slot = textures_.find(entry.key);
    if (slot == textures_.end() || !slot->second || image != entry.image) {
      return true;
    }
    FusedWritten(entry, *slot->second, base, generation, x0, y0, width, height, source_width, source_height);
    return false;
  });
  if (it->second.empty()) fused_.erase(it);
}

void TextureCache::FusedWritten(Fused& entry, Texture& texture, uint32_t base, uint64_t generation, int32_t x0,
                                int32_t y0, uint32_t width, uint32_t height, uint32_t source_width,
                                uint32_t source_height) {
  const uint64_t seq = ++texture.fused_seq;
  // All of the source stored (as much of it as the texture holds): the texture holds it now. Part of it: only if the
  // texture held the rest, its last generation at this place, no other source's texels taken since.
  const bool whole = x0 <= 0 && y0 <= 0 && uint64_t(x0) + width >= std::min(source_width, texture.image.width) &&
                     int64_t(y0) + height >= source_height;
  const auto mark = texture.fused_written.find(base);
  bool held = mark != texture.fused_written.end() && mark->second.generation == entry.generation &&
              mark->second.y == entry.y && mark->second.layer == entry.layer;
  for (const auto& [other, other_mark] : texture.fused_written) {
    if (held && other != base && other_mark.seq > mark->second.seq) held = false;
  }
  if (whole || held) {
    texture.fused_written[base] = Texture::FusedMark{generation, entry.y, entry.layer, seq};
  } else if (mark != texture.fused_written.end()) {
    texture.fused_written.erase(mark);
  }
  entry.generation = generation;
}

void TextureCache::NoteSourceDrop(uint32_t base, const GpuSource& s, const char* cause, bool memory_holds_it) {
  if (!Diagnosing()) return;
  source_drops_[source_drops_next_++ % kSourceDrops] =
      SourceDrop{base, uint32_t(std::min<uint64_t>(SourceEnd(base, s), 0x20000000)), epoch_, cause, memory_holds_it};
}

void TextureCache::NoteSourceMiss(const TextureFetch& t, const TextureFormatInfo& info, uint32_t first_level,
                                  uint32_t last_level, const std::pair<uint32_t, uint32_t>* ranges, size_t range_count) {
  const uint32_t base = t.base & 0x1FFFFFFF;
  // The sources over the texture's memory (the first is the one reported), and the drops there lately.
  const GpuSource* sources[4] = {};
  uint32_t source_bases[4] = {};
  size_t found = 0;
  for (size_t r = 0; r < range_count && found < 4; ++r) {
    // One starting below the range whose rows reach into it (a containing resolve), then those starting within it.
    auto it = gpu_sources_.lower_bound(ranges[r].first);
    if (it != gpu_sources_.begin()) {
      const auto below = std::prev(it);
      if (SourceEnd(below->first, below->second) > ranges[r].first) {
        sources[found] = &below->second, source_bases[found++] = below->first;
      }
    }
    for (; it != gpu_sources_.end() && it->first < ranges[r].second && found < 4; ++it) {
      sources[found] = &it->second, source_bases[found++] = it->first;
    }
  }
  const SourceDrop* drops[4] = {};
  size_t dropped = 0;
  for (size_t i = 0; i < kSourceDrops && dropped < 4; ++i) {
    const SourceDrop& d = source_drops_[(source_drops_next_ + kSourceDrops - 1 - i) % kSourceDrops];  // newest first
    if (!d.cause || d.memory_holds_it || epoch_ - d.frame > 4) continue;
    for (size_t r = 0; r < range_count; ++r) {
      if (d.begin < ranges[r].second && ranges[r].first < d.end) {
        drops[dropped++] = &d;
        break;
      }
    }
  }
  if (!found && !dropped) return;

  // Why the first source over it was not used: the first condition a source must meet (TextureCache::View) it fails.
  char why[160];
  const GpuSource* s = found ? sources[0] : nullptr;
  if (!s) {
    std::snprintf(why, sizeof(why), "no source: %s %llu frame(s) before", drops[0]->cause,
                  (unsigned long long)(epoch_ - drops[0]->frame));
  } else {
    const bool depth_texture =
        info.convert == TextureFormatInfo::kDepthUnorm24 || info.convert == TextureFormatInfo::kDepthFloat24;
    const bool same_bytes =
        s->format == info.format || (s->format == VK_FORMAT_B8G8R8A8_UNORM && info.format == VK_FORMAT_R8G8B8A8_UNORM) ||
        (s->format == VK_FORMAT_R16G16_SNORM && info.format == VK_FORMAT_R16G16_UNORM) ||
        (s->format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 && info.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    const uint64_t row_bytes = uint64_t((t.pitch + 31) & ~31u) * info.block_bytes;
    const int64_t delta = int64_t(source_bases[0]) - int64_t(base);
    const uint32_t source_rows = s->height / std::max(s->scale, 1u);
    if (!same_bytes) {
      std::snprintf(why, sizeof(why), "host format %u, the texture's %u", uint32_t(s->format), uint32_t(info.format));
    } else if (s->depth != depth_texture) {
      std::snprintf(why, sizeof(why), "a %s source for a %s texture", s->depth ? "depth" : "colour",
                    depth_texture ? "depth" : "colour");
    } else if (s->pitch != t.pitch) {
      std::snprintf(why, sizeof(why), "pitch %u, the texture's %u", s->pitch, t.pitch);
    } else if (s->endian != t.endian) {
      std::snprintf(why, sizeof(why), "endian %u, the texture's %u", s->endian, t.endian);
    } else if (t.width * s->scale > s->width) {
      std::snprintf(why, sizeof(why), "%u texels wide, the texture %u", s->width / std::max(s->scale, 1u), t.width);
    } else if (row_bytes && delta % int64_t(row_bytes * 32)) {
      std::snprintf(why, sizeof(why), "starting %lld bytes in, not at a 32-row tile of the texture", (long long)delta);
    } else if (s->overlaid) {
      std::snprintf(why, sizeof(why), "overlaid (a newer resolve wrote over its first rows)");
    } else {
      const int64_t first_row = row_bytes ? delta / int64_t(row_bytes) : 0;
      if (first_row <= 0 && first_row + source_rows >= t.height) {
        std::snprintf(why, sizeof(why), "it holds all the base level's rows (levels %u-%u, or a layout no path takes)",
                      first_level, last_level);
      } else {
        std::snprintf(why, sizeof(why), "it holds rows %lld-%lld of the texture's %u, no source the rest",
                      (long long)first_row, (long long)(first_row + source_rows), t.height);
      }
    }
  }
  char key[400];
  if (s) {
    std::snprintf(key, sizeof(key),
                  "fmt %u %ux%u depth %u dim %u tiled %u levels %u-%u pitch %u/%u at %08X, source %08X (%+lld) %s "
                  "host %u %ux%u scale %u: %s",
                  t.format, t.width, t.height, t.depth, t.dimension, t.tiled, first_level, last_level, t.pitch, s->pitch,
                  base, source_bases[0], (long long)(int64_t(source_bases[0]) - int64_t(base)),
                  s->depth ? "depth" : "colour", uint32_t(s->format), s->width / std::max(s->scale, 1u),
                  s->height / std::max(s->scale, 1u), s->scale, why);
  } else {
    std::snprintf(key, sizeof(key), "fmt %u %ux%u depth %u dim %u tiled %u levels %u-%u pitch %u at %08X: %s", t.format,
                  t.width, t.height, t.depth, t.dimension, t.tiled, first_level, last_level, t.pitch, base, why);
  }
  auto it = source_misses_.find(key);
  if (it == source_misses_.end()) {
    if (source_misses_.size() >= kSourceMissesMax) {
      ++source_misses_over_;
      return;
    }
    it = source_misses_.emplace(key, SourceMiss{}).first;
    it->second.first_frame = epoch_;
    std::string detail;
    char item[160];
    for (size_t i = 0; i < found; ++i) {
      const GpuSource& c = *sources[i];
      std::snprintf(item, sizeof(item), "%s%08X %s host %u %ux%u pitch %u written %u rows set %llu frame(s) ago%s",
                    i ? ", " : "sources ", source_bases[i], c.depth ? "depth" : "colour", uint32_t(c.format),
                    c.width / std::max(c.scale, 1u), c.height / std::max(c.scale, 1u), c.pitch, c.written_rows,
                    (unsigned long long)(epoch_ - c.epoch), c.overlaid ? " overlaid" : "");
      detail += item;
    }
    for (size_t i = 0; i < dropped; ++i) {
      std::snprintf(item, sizeof(item), "%s%08X-%08X %s %llu frame(s) ago", i ? ", " : (found ? "; dropped " : "dropped "),
                    drops[i]->begin, drops[i]->end, drops[i]->cause, (unsigned long long)(epoch_ - drops[i]->frame));
      detail += item;
    }
    it->second.detail = std::move(detail);
  }
  SourceMiss& miss = it->second;
  ++miss.count;
  miss.last_frame = epoch_;
  if (s) {
    const uint64_t age = epoch_ - s->epoch, resolves = source_order_ - s->order;
    miss.min_age = std::min(miss.min_age, age), miss.max_age = std::max(miss.max_age, age);
    miss.min_resolves = std::min(miss.min_resolves, resolves), miss.max_resolves = std::max(miss.max_resolves, resolves);
  }
  const uint32_t state = source_state_ ? source_state_(s ? source_bases[0] : drops[0]->begin) : 0;
  ++miss.states[std::min<uint32_t>(state, 4)];
}

std::string TextureCache::FormatSourceMiss(const std::string& why, const SourceMiss& miss) {
  char head[200];
  std::snprintf(head, sizeof(head), " x%u, frames %llu-%llu", miss.count, (unsigned long long)miss.first_frame,
                (unsigned long long)miss.last_frame);
  std::string line = why + head;
  if (miss.max_age || miss.min_age != UINT64_MAX) {
    std::snprintf(head, sizeof(head), ", source set %llu-%llu frame(s) and %llu-%llu resolve(s) before",
                  (unsigned long long)miss.min_age, (unsigned long long)miss.max_age,
                  (unsigned long long)miss.min_resolves, (unsigned long long)miss.max_resolves);
    line += head;
  }
  line += ", memory:";
  for (size_t i = 0; i < miss.states.size(); ++i) {
    if (miss.states[i]) line += std::string(" ") + kSourceStates[i] + " x" + std::to_string(miss.states[i]);
  }
  if (!miss.detail.empty()) line += " (" + miss.detail + ")";
  return line;
}

void TextureCache::SetGpuSource(const GpuSource& source) {
  // CPU writes made visible before this resolve are applied first: applied later, they would drop it.
  if (any_changed_.load(std::memory_order_acquire) || CpuWritesDue()) TakeChanges();
  // A source below which this one lands keeps only its rows above it: memory past them is this resolve's now (a
  // title resolving a frame in bands, after a resolve of the whole height to the first band's address: that one's
  // image still held the lower rows, sampled instead of the new band's).
  for (auto it = gpu_sources_.begin(); it != gpu_sources_.end() && it->first < source.base;) {
    GpuSource& older = it->second;
    const uint64_t row_bytes = SourceRowBytes(older);
    const uint64_t rows = SourceRows(older);
    if (row_bytes && source.base < older.base + rows * row_bytes) {
      const uint32_t kept = uint32_t((source.base - older.base) / row_bytes) & ~31u;
      if (!kept) {
        NoteSourceDrop(it->first, older, "trimmed away by a resolve at its first row");
        it = gpu_sources_.erase(it);
        continue;
      }
      older.height = kept * older.scale;
      older.generation = ++trimmed_generation_;
      ++version_;
    }
    ++it;
  }
  // Sources starting within the rows this one covers: memory this resolve wrote over (a resolve joined below an
  // earlier one, over what other resolves left there before).
  {
    // The rows it wrote, not its image's: an image kept for the destination may hold more rows than this resolve
    // wrote (an earlier, taller one), and the memory below them is not this resolve's (Crackdown's half-res depth
    // resolved right below a 248-row colour resolve kept in a 720-row image: its source dropped, read from memory).
    const uint32_t rows = source.written_rows ? source.written_rows : SourceRows(source);
    const uint64_t covered = SourceEnd(source.base, source, rows);
    // One reaching below this one's last row keeps its rows there (a band of a frame resolved in overlapping tiles),
    // overlaid: composed under newer ones only.
    const uint64_t rows_end = uint64_t(source.base) + SourceRowBytes(source) * rows;
    for (auto it = gpu_sources_.upper_bound(source.base); it != gpu_sources_.end() && it->first < covered;) {
      GpuSource& older = it->second;
      const uint64_t older_end = uint64_t(it->first) + SourceRowBytes(older) * SourceRows(older);
      ++version_;
      if (older_end > rows_end && older.pitch == source.pitch &&
          ResolveTexelBytes(older.format) == ResolveTexelBytes(source.format)) {
        older.overlaid = true;
        ++it;
        continue;
      }
      NoteSourceDrop(it->first, older, "covered by a newer resolve");
      it = gpu_sources_.erase(it);
    }
  }
  GpuSource& set = gpu_sources_[source.base] = source;
  set.written = source.generation;
  set.order = ++source_order_;
  set.epoch = epoch_;
  // The rows it covers, at most 8 bytes a texel (the format is the texture's to say).
  const uint64_t end = uint64_t(source.base) + uint64_t(source.pitch) * ((source.height + 31) & ~31u) * 8;
  if (CachedOver(source.base, end)) ++version_;
}

std::vector<TextureCache::GpuSource> TextureCache::SaveGpuSources(uint64_t& order, uint64_t& trimmed) const {
  std::vector<GpuSource> sources;
  sources.reserve(gpu_sources_.size());
  for (const auto& [base, source] : gpu_sources_) {
    sources.push_back(source);
    sources.back().epoch = epoch_ - std::min(epoch_, source.epoch);
  }
  order = source_order_;
  trimmed = trimmed_generation_;
  return sources;
}

void TextureCache::RestoreGpuSources(const std::vector<GpuSource>& sources, uint64_t order, uint64_t trimmed) {
  const uint64_t visible = cpu_visible_;
  cpu_visible_ = UINT64_MAX;
  TakeChanges();
  cpu_visible_ = visible == UINT64_MAX ? visible : std::max(visible, cpu_applied_);
  for (const GpuSource& s : sources) {
    GpuSource& set = gpu_sources_[s.base] = s;
    set.epoch = epoch_ - std::min(epoch_, s.epoch);
  }
  source_order_ = std::max(source_order_, order);
  trimmed_generation_ = std::max(trimmed_generation_, trimmed);
  ++version_;
  fast_.clear();
}

void TextureCache::DropGpuSources(uint32_t begin, uint32_t end, const char* cause, bool memory_holds_it) {
  if (CachedOver(begin, end)) ++version_;
  for (auto it = gpu_sources_.begin(); it != gpu_sources_.end();) {
    if (it->first >= begin && it->first < end) {
      NoteSourceDrop(it->first, it->second, cause, memory_holds_it);
      it = gpu_sources_.erase(it);
    } else {
      ++it;
    }
  }
}

void TextureCache::DropGpuSourcesWritten(const std::vector<std::pair<uint32_t, uint32_t>>& writes) {
  if (writes.empty() || gpu_sources_.empty()) return;
  for (auto it = gpu_sources_.begin(); it != gpu_sources_.end();) {
    const GpuSource& s = it->second;
    // The rows it covers, whole 32-row tiles (a tiled surface's rows are laid out a tile at a time).
    const uint64_t end = SourceEnd(it->first, s);
    bool written = false;
    for (const auto& [b, e] : writes) {
      if (b >= end || it->first >= e) continue;
      written = true;
      // The textures over the rows written hold the resolve's data there, not the title's: none keeps its rows
      // as current (ViewMiss's partial copy keeps a texture's rows below a source), all read memory next.
      const uint32_t from = std::max<uint32_t>(b, it->first), to = uint32_t(std::min<uint64_t>(e, end));
      ForEachOver(from, to, [](Texture* texture) {
        texture->gpu_generation = 0;
        texture->content_hash = 0;
        texture->validated = 0;
        return false;
      });
    }
    if (!written) {
      ++it;
      continue;
    }
    ++version_;
    ++cpu_dropped_sources_;
    NoteSourceDrop(it->first, it->second, "dropped by a CPU write");
    it = gpu_sources_.erase(it);
  }
}

bool TextureCache::AcquireStaging(VkDeviceSize size, Buffer& out) {
  {
    // The smallest free one that fits.
    std::lock_guard<std::mutex> lock(staging_mutex_);
    size_t best = free_staging_.size();
    for (size_t i = 0; i < free_staging_.size(); ++i) {
      if (free_staging_[i].size >= size && (best == free_staging_.size() || free_staging_[i].size < free_staging_[best].size)) best = i;
    }
    if (best != free_staging_.size()) {
      out = free_staging_[best];
      free_staging_[best] = free_staging_.back();
      free_staging_.pop_back();
      free_staging_bytes_ -= out.size;
      return true;
    }
  }
  // None: a new one, rounded up to a power of two (64 KB at least) so it serves other sizes later.
  const auto start = std::chrono::steady_clock::now();
  const VkDeviceSize bytes =
      std::max<VkDeviceSize>(VkDeviceSize(1) << (64 - std::countl_zero(uint64_t(size - 1) | 0xFFFF)), size);
  const bool made = CreateBuffer(device_, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, out);
  ++staging_created_, staging_created_bytes_ += bytes;
  ns_staging_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  return made;
}

void TextureCache::RecycleStaging(std::vector<Buffer>& buffers) {
  constexpr VkDeviceSize kMaxFreeBytes = 64ull << 20;
  std::lock_guard<std::mutex> lock(staging_mutex_);
  for (Buffer& b : buffers) {
    if (free_staging_bytes_ + b.size > kMaxFreeBytes) {
      DestroyBuffer(device_, b);
    } else {
      free_staging_bytes_ += b.size;
      free_staging_.push_back(b);
    }
  }
  buffers.clear();
}

void TextureCache::TakeStaging(std::vector<Buffer>& out) {
  out.insert(out.end(), pending_staging_.begin(), pending_staging_.end());
  pending_staging_.clear();
}

void TextureCache::QueueMemoryChanged(uint32_t begin, uint32_t end) {
  std::lock_guard lock(changed_mutex_);
  changed_.emplace_back(begin, end);
  any_changed_.store(true, std::memory_order_release);
}

void TextureCache::QueueCpuWrite(uint32_t begin, uint32_t end) {
  std::lock_guard lock(changed_mutex_);
  cpu_writes_.emplace_back(begin, end);
  cpu_reported_.fetch_add(1, std::memory_order_release);
}

void TextureCache::TakeChanges() {
  {
    std::lock_guard lock(changed_mutex_);
    changed_taken_.swap(changed_);
    any_changed_.store(false, std::memory_order_relaxed);
    const uint64_t due = std::min<uint64_t>(cpu_writes_.size(), cpu_visible_ - cpu_applied_);
    changed_taken_.insert(changed_taken_.end(), cpu_writes_.begin(), cpu_writes_.begin() + ptrdiff_t(due));
    cpu_taken_.assign(cpu_writes_.begin(), cpu_writes_.begin() + ptrdiff_t(due));
    cpu_writes_.erase(cpu_writes_.begin(), cpu_writes_.begin() + ptrdiff_t(due));
    cpu_applied_ += due;
  }
  DropGpuSourcesWritten(cpu_taken_);  // the title's writes over resolves: memory holds its data there now
  cpu_taken_.clear();
  MemoryChanged(changed_taken_);  // a watched write is reported a page at a time: many ranges
  changed_taken_.clear();
}

void TextureCache::MemoryChanged(uint32_t begin, uint32_t end) {
  bool changed = false;
  ForEachOver(begin, end, [&](Texture* texture) { return texture->validated = 0, changed = true, false; });
  if (changed) ++version_;  // the views cached by fetch constant are checked again
}

void TextureCache::MemoryChanged(std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  if (ranges.empty()) return;
  bool reversed = false;
  for (const auto& [b, e] : ranges) reversed |= b > e;
  std::sort(ranges.begin(), ranges.end());
  size_t merged = 0;
  for (size_t i = 1; i < ranges.size(); ++i) {
    if (ranges[i].first <= ranges[merged].second) {
      ranges[merged].second = std::max(ranges[merged].second, ranges[i].second);
    } else {
      ranges[++merged] = ranges[i];
    }
  }
  ranges.resize(merged + 1);
  bool changed = false;
  if (!reversed && span_lookup_ == SpanLookup::kIndex && ranges.size() * kRangesPerTextureLookup <= textures_.size()) {
    for (const auto& [b, e] : ranges) {
      span_index_.Visit(b, e, [&](Texture* texture) { return texture->validated = 0, changed = true, false; });
    }
    if (changed) ++version_;
    return;
  }
  // The first range ending after the texture's start (the merged ranges' ends are sorted too).
  const auto over = [&](const Texture& texture) {
    const auto it = std::upper_bound(ranges.begin(), ranges.end(), texture.begin,
                                     [](uint32_t at, const std::pair<uint32_t, uint32_t>& r) { return at < r.second; });
    return it != ranges.end() && it->first < texture.end;
  };
  if (span_lookup_ == SpanLookup::kCheck && !reversed) {
    check_walk_.clear(), check_index_.clear();
    for (const auto& [key, texture] : textures_) {
      if (texture && over(*texture)) check_walk_.push_back(texture.get());
    }
    for (const auto& [b, e] : ranges) {
      span_index_.Visit(b, e, [&](Texture* texture) { return check_index_.push_back(texture), false; });
    }
    std::sort(check_walk_.begin(), check_walk_.end());
    std::sort(check_index_.begin(), check_index_.end());
    check_index_.erase(std::unique(check_index_.begin(), check_index_.end()), check_index_.end());
    ++index_checks_;
    if (check_walk_ != check_index_ && ++index_mismatches_ <= 16) {
      std::fprintf(stderr, "texture index check: %zu ranges from [0x%X, 0x%X): the walk found %zu textures, the index %zu\n",
                   ranges.size(), ranges.front().first, ranges.back().second, check_walk_.size(), check_index_.size());
    }
  }
  for (auto& [key, texture] : textures_) {
    if (texture && over(*texture)) texture->validated = 0, changed = true;
  }
  if (changed) ++version_;
}

}  // namespace any360::gfx::vk
