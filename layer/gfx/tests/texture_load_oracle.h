// Frozen copy of TextureCache::LoadLevel and its placement helpers as of Any360 0.1.625 (ede8ba5), the oracle the
// texture load tests compare the current code with, byte for byte. Do not edit: it is the reference behaviour.
#pragma once
#include <algorithm>
#include <bit>
#include <cstring>
#include <string>
#include <vector>
#include <immintrin.h>
#include "any360/gfx/vulkan/textures.h"
namespace oracle {
using namespace any360::gfx::vk;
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

// Where a level's texels are in guest memory (texture_util::GetGuestTextureLayout): the base level at the base
// address with the fetch constant's pitch; levels 1 and up one after the other at the mip address, each sized from
// the base rounded to powers of two; rows and columns aligned to 32 blocks, slices to 4 KB; the levels whose shorter
// side is 16 texels or less packed into the tail level's tile at their own offsets. A 3D texture's levels each hold
// the base's depth aligned to 4 in z slices (the level's own depth used, the rest unused), the whole aligned to 4 KB.
struct Placement {
  uint32_t address = 0, pitch_blocks = 0, row_pitch = 0, slice_stride = 0, x = 0, y = 0, z = 0;
  uint32_t z_rows = 0;      // a 3D level's block rows a z slice (tile-aligned): the 3D tiling's height
  uint32_t level_bytes = 0;  // the stored level, every slice: where the next one starts
  uint32_t extent_bytes = 0;  // what the level's data spans from its address
};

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
inline bool LoadLevel(const uint8_t* physical_, uint32_t mirror_bytes_, const TextureFetch& t, const TextureFormatInfo& info_ref, uint32_t level,
                      std::vector<uint8_t>& blocks, std::string& error) {
  const TextureFormatInfo* info = &info_ref;
  const Placement p = Place(t, *info, level);
  const uint32_t bs = info->block_size, bsh = info->block_rows(), bpb = info->block_bytes;
  const uint32_t bpb_log2 = uint32_t(std::countr_zero(bpb));
  const uint32_t bw = (std::max(t.width >> level, 1u) + bs - 1) / bs, bh = (std::max(t.height >> level, 1u) + bsh - 1) / bsh;
  const uint32_t slices = t.level_slices(level);
  const size_t slice_bytes = size_t(bw) * bh * bpb;
  blocks.resize(slice_bytes * slices);  // every block is written below (zero past guest memory)
  if (!p.address) return error = "texture level " + std::to_string(level) + " without an address", false;
  // Block by block: the 32-bit words holding it, endian-swapped as the GPU reads memory.
  auto read = [&](uint32_t address, uint8_t* out) {
    if (bpb >= 4) {
      if (uint64_t(address) + bpb > mirror_bytes_) return void(std::memset(out, 0, bpb));
      std::memcpy(out, physical_ + address, bpb);
      for (uint32_t i = 0; i < bpb; i += 4) {
        uint32_t v;
        std::memcpy(&v, out + i, 4);
        v = Swap(v, t.endian);
        std::memcpy(out + i, &v, 4);
      }
    } else {
      const uint32_t word_address = address & ~3u;
      if (uint64_t(word_address) + 4 > mirror_bytes_) return void(std::memset(out, 0, bpb));
      uint32_t v;
      std::memcpy(&v, physical_ + word_address, 4);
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
    for (uint32_t s = 0; s < slices; ++s) {
      for (uint32_t y = 0; y < bh; ++y) {
        uint8_t* row = &blocks[s * slice_bytes + size_t(y) * bw * bpb];
        for (uint32_t x = 0; x < bw;) {
          const uint32_t tx = x + p.x;
          const uint32_t address = p.address + s * p.slice_stride +
                                   uint32_t(TiledOffset2D(int32_t(tx), int32_t(y + p.y), p.pitch_blocks, bpb_log2));
          if (tx % group == 0 && x + group <= bw && uint64_t(address) + 16 <= mirror_bytes_) {
            const __m128i v = ShuffleBytes(_mm_loadu_si128(reinterpret_cast<const __m128i*>(physical_ + address)), mask);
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
        uint32_t i = 0;
        if ((start & 3) == 0) {
          for (; i + 16 <= row_bytes && uint64_t(start) + i + 16 <= mirror_bytes_; i += 16) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(physical_ + start + i));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(row + i), ShuffleBytes(v, mask));
          }
        }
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
  if (info->convert == TextureFormatInfo::kSwapRedBlue565) {
    for (size_t i = 0; i + 2 <= blocks.size(); i += 2) {
      uint16_t v;
      std::memcpy(&v, &blocks[i], 2);
      v = uint16_t((v & 0x07E0) | (v & 0x1F) << 11 | v >> 11);
      std::memcpy(&blocks[i], &v, 2);
    }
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
    for (size_t i = 0; i + 2 <= blocks.size(); i += 2) {
      uint16_t v;
      std::memcpy(&v, &blocks[i], 2);
      v = uint16_t((v << 11 & 0xF800) | (v >> 5 & 0x07FF));
      std::memcpy(&blocks[i], &v, 2);
    }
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
    for (size_t i = 0; i + 2 <= blocks.size(); i += 2) {
      uint16_t v;
      std::memcpy(&v, &blocks[i], 2);
      v = uint16_t((v & 0x83E0) | (v & 0x1F) << 10 | (v >> 10 & 0x1F));
      std::memcpy(&blocks[i], &v, 2);
    }
  } else if (info->convert != TextureFormatInfo::kNone) {
    for (size_t i = 0; i + 4 <= blocks.size(); i += 4) {
      uint32_t v;
      std::memcpy(&v, &blocks[i], 4);
      const float depth = info->convert == TextureFormatInfo::kDepthFloat24 ? Float20e4ToFloat(v >> 8)
                                                                           : float(v >> 8) / float(0xFFFFFF);
      std::memcpy(&blocks[i], &depth, 4);
    }
  }
  return true;
}
}  // namespace oracle
