// any360::xdk: D3DDevice_CreateTexture's own work, native: the texture's sizes and its 52-byte header as
// XGSetTextureHeaderEx and its helpers compute them for CreateTexture's call (every title's runtime: the levels count,
// the sizes of the base level and of the mip chain, the format's bits a texel from the build's table, the level bytes
// of d3d.h). The memory itself comes from the title's allocator (any360/host/xdk_natives.h calls it): here are the
// sizes it is asked for, its attributes, and what goes into the header it returns. The rule this follows:
// docs/NATIVE_FUNCTIONS.md; the titles' builds: docs/perf/archive/2026-12-22-d3d-texture-variants/NOTES.md.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

#include "crt.h"
#include "d3d.h"

namespace any360::xdk {

// CreateTexture's arguments: r3 width, r4 height, r5 depth, r6 levels (0: the full chain), r7 usage, r8 format (a
// GPU texture format with its flags: bits 0-5 the GPU format, bit 8 a fixed pitch), r10 the type (3 a 2D texture, 17
// a volume, 18 a cube, 19 an array, 20 a line texture).
struct D3dTextureRequest {
  uint32_t width = 0, height = 0, depth = 0, levels = 0, usage = 0, format = 0, type = 0;
};

// What CreateTexture's header function computes: the dimension (0 line, 1 2D or array, 2 volume, 3 cube), the levels
// (as asked, else counted), whether the mips are packed (more than one level, not a line texture), the first level's
// width as aligned (its pitch in texels), the bytes of the base level and of the mips after it (0: no mip memory).
struct D3dTextureLayout {
  uint32_t kind = 0, levels = 0, packed = 0, pitch = 0, base_bytes = 0, mip_bytes = 0;
};

// The header's size and the attributes CreateTexture passes its allocator: the header's, then the texture memory's
// (0xAC800000, or 0xBC800000 without usage bit 2), and the tags its failure paths free them with.
inline constexpr uint32_t kD3dTextureHeaderBytes = 52;
inline constexpr uint32_t kD3dTextureHeaderAttributes = 0x64800000u;
inline constexpr uint32_t kD3dTextureHeaderFreeTag = 0x24800000u, kD3dTextureMemoryFreeTag = 0xB1800000u;
inline uint32_t D3dTextureMemoryAttributes(uint32_t usage) { return ((((~usage) >> 2) & 1u) | 2u) << 28 | 0x8C800000u; }

namespace detail {
// slw 1,n on the low byte of n (32 and more: 0).
inline uint32_t PowerOfTwo(uint32_t n) { return n & 32 ? 0 : 1u << (n & 31); }
// 32 - cntlzw(x - 1): the power of two at or above x, as an exponent (x 0: 32).
inline uint32_t CeilLog2(uint32_t x) { return 32 - uint32_t(std::countl_zero(x - 1u)); }
// (v + unit - 1) & ~(unit - 1), as the runtime aligns (a unit that is no power of two included).
inline uint32_t AlignAndc(uint32_t v, uint32_t unit) { return (v + unit - 1u) & ~(unit - 1u); }
inline uint32_t Page(uint32_t v) { return (v + 4095u) & ~4095u; }

// A level's bytes (d3d.h's D3dTextureLevelBytes on values; its width, height and depth aligned in place): 32 bits,
// what the runtime keeps of its product. Its callers here (the base level, each mip) take a line texture (kind 0) in the
// kByKind runtimes only: D3dTextureLayoutOf declines it in the others (`line_as_2d`; tools/d3d_textures.py refuses a
// build where the two do not go together), and the other dimensions' levels are the same in both forms.
template <D3dLevelRows kRows = D3dLevelRows::kByKind>
inline uint32_t TextureLevelBytes(uint32_t& w, uint32_t& h, uint32_t& d, uint32_t bits, uint32_t format, uint32_t kind,
                                  uint32_t fixed_pitch) {
  uint32_t bw, bh;
  D3dFormatBlock(format, bw, bh);
  uint32_t pitch = 32;
  if (!fixed_pitch) {
    if (const uint32_t fit = 256 / ((bw * bh * bits) >> 3); fit >= 32) pitch = fit;
  }
  w = AlignAndc(w, bw * pitch);
  h = AlignAndc(h, bh * LevelRowBlocks<kRows>(kind));
  d = AlignAndc(d, kind == 2 ? 4u : 1u);
  const uint32_t slice = ((w * bits) >> 3) * h;
  return kind == 2 ? Page(d * slice) : Page(slice) * d;
}
}  // namespace detail

// The texel bits of GPU format f: the byte at table + 1 + 2f (the runtime's table in the title's image).
// CreateTexture's layout (its header function's type switch, levels count and size function, with the arguments
// CreateTexture passes: no border, no pitch of its own, packed mips allowed). Declined (false): a type the function
// leaves an unset stack word for (not 3, 17, 18, 19, 20), more than 32 levels, a line texture in the builds that lay
// it out as a 2D one (`line_as_2d`: Test Drive Unlimited's, its mips packed and its rows aligned on 32), a table that is not plain memory, a
// format of 0 bits or whose block holds less than a byte (one build divides by it and traps).
inline bool D3dTextureLayoutOf(const Memory& m, uint32_t table, const D3dTextureRequest& r, D3dTextureLayout& out,
                               bool line_as_2d = false) {
  using namespace detail;
  uint32_t kind;
  switch (r.type) {
    case 3:
    case 19: kind = 1; break;
    case 17: kind = 2; break;
    case 18: kind = 3; break;
    case 20: kind = 0; break;
    default: return false;
  }
  if (r.levels > 32 || (line_as_2d && r.type == 20) || !IsPlainMemory(table, 128)) return false;
  const uint32_t format = r.format & 63, fixed_pitch = (r.format >> 8) & 1;
  const uint32_t bits = m.Host(table)[1 + 2 * format];
  uint32_t bw, bh;
  D3dFormatBlock(format, bw, bh);
  if (!((bw * bh * bits) >> 3)) return false;
  uint32_t levels = r.levels;
  if (!levels) {
    const uint32_t depth = r.type == 17 ? r.depth : 1;
    const uint32_t least = int32_t(depth) > 1 ? depth : 1;
    const uint32_t biggest = std::max(r.width, std::max(r.height, least));
    levels = 32 - uint32_t(std::countl_zero(biggest));
  }
  const uint32_t packed = r.type != 20 && levels > 1;
  // The size function (the original's r22 the dimension, r14 an array or cube counted slice by slice).
  const uint32_t width = r.width, height = r.height, depth = r.depth;
  const bool array = kind == 1 && depth > 1;
  const bool slices = array || kind == 3;
  uint32_t slice_depth = slices ? 1 : depth;
  uint32_t lw = CeilLog2(width), lh = CeilLog2(height);
  uint32_t w = PowerOfTwo(lw), h = PowerOfTwo(lh), d = PowerOfTwo(kind == 2 ? CeilLog2(slice_depth) : 0);
  if (!(packed && (w <= 16 || h <= 16))) w = width, h = height, d = slice_depth;
  TextureLevelBytes(w, h, d, bits, format, kind, fixed_pitch);
  const uint32_t pitch = w, row = (pitch * bits) >> 3;
  uint32_t base, mips = 0;
  if (!fixed_pitch && !slices && kind == 1 && levels == 1 && !packed) {
    out = {kind, levels, packed, pitch, AlignAndc(height, bh) * row, 0};
    return true;
  }
  if (kind == 2) {
    base = Page(row * d * h);
  } else if (fixed_pitch || slices) {
    base = Page(row * h) * d;
  } else {
    base = row * d * h;
  }
  if (slices) base *= depth;
  if (levels != 1) {
    for (uint32_t n = levels - 1; n; --n) {
      if (packed && (lw <= 4 || lh <= 4)) break;
      if (lw) --lw;
      if (lh) --lh;
      if (slice_depth > 1) slice_depth >>= 1;
      uint32_t mw = PowerOfTwo(lw), mh = PowerOfTwo(lh), md = slice_depth;
      mips += TextureLevelBytes(mw, mh, md, bits, format, kind, fixed_pitch);
    }
    if (slices) mips *= AlignAndc(depth, array ? 4u : 1u);
  }
  out = {kind, levels, packed, pitch, base, mips};
  return true;
}

// The header CreateTexture's header function writes at `header` (52 bytes; +12 and +16 left as they are, the fetch
// constant's words at +28..+48 keeping the bits it does not set): +0 the common word (0x00100003; 0x00300003 with usage
// bit 2; bit 22 with usage bit 9), +4 the reference count 1, +8 the fence 0, +20 and +24 0xFFFF0000, then the fetch
// constant: the dimension, the sizes less one (their fields by dimension), the format's fields, the pitch, the levels,
// the packed-mips bit.
inline void D3dTextureHeaderFill(const Memory& m, uint32_t header, const D3dTextureRequest& r,
                                 const D3dTextureLayout& l) {
  using detail::At32;
  using detail::Set32;
  uint8_t* h = m.Host(header);
  const auto rotl = [](uint32_t v, int n) { return std::rotl(v, n); };
  const auto insert = [](uint32_t to, uint32_t from, uint32_t mask) { return (to & ~mask) | (from & mask); };
  const auto sra = [](uint32_t v, int n) { return uint32_t(int32_t(v) >> n); };
  uint32_t common = (r.usage & 4) ? 0x00300003u : 0x00100003u;
  if (r.usage & 0x200) common |= 0x00400000u;
  uint32_t w48 = (At32(h + 48) & ~0x600u) | (l.kind << 9);
  Set32(h + 20, 0xFFFF0000u);
  Set32(h + 0, common);
  Set32(h + 4, 1);
  Set32(h + 24, 0xFFFF0000u);
  Set32(h + 8, 0);
  Set32(h + 48, w48);
  const uint32_t w1 = r.width - 1, h1 = r.height - 1, d1 = r.depth - 1;
  switch (l.kind) {
    case 0: Set32(h + 36, (At32(h + 36) & 0xFF000000u) | (w1 & 0x00FFFFFFu)); break;
    case 1: Set32(h + 36, ((h1 << 13) & 0x03FFE000u) | ((d1 << 26) & 0xFC000000u) | (w1 & 0x1FFFu)); break;
    case 2: Set32(h + 36, ((h1 << 11) & 0x003FF800u) | ((d1 << 22) & 0xFFC00000u) | (w1 & 0x7FFu)); break;
    default: Set32(h + 36, (w1 & 0x1FFFu) | ((h1 << 13) & 0x03FFE000u) | ((d1 << 26) & 0xFC000000u)); break;
  }
  const uint32_t f = r.format;
  const uint32_t old28 = At32(h + 28), old32 = At32(h + 32), old40 = At32(h + 40), old44 = At32(h + 44);
  const uint32_t f13 = insert(sra(f, 13), rotl(sra(f, 15), 2), 0xCu) & 0xFu;
  const uint32_t pitch_word = insert(l.pitch, rotl(sra(f, 8), 14), 0xFFFFC000u);
  const uint32_t f27 = sra(f, 27) & 7u;
  const uint32_t f11 = insert(sra(f, 11), rotl(f13, 2), 0xFFFFFFFCu);
  const uint32_t word28 = insert(old28, rotl(pitch_word, 17), 0xFFC00000u);
  const uint32_t array = r.type == 19;
  const uint32_t f24 = insert(sra(f, 24), rotl(f27, 3), 0xFFFFFFF8u);
  const uint32_t f6 = insert(sra(f, 6), rotl(array, 4), 0x10u);
  const uint32_t f9 = insert(sra(f, 9), rotl(f11, 2), 0xFFFFFFFCu);
  const uint32_t f21 = insert(sra(f, 21), rotl(f24, 3), 0xFFFFFFF8u);
  const uint32_t f18 = insert(sra(f, 18), rotl(f21, 3), 0xFFFFFFF8u);
  const uint32_t f17 = insert(sra(f, 17), rotl(f18, 1), 0xFFFFFFFEu);
  uint32_t word32 = (old32 & 0xFFFFFFC0u) | (f & 0x3Fu);
  word32 = insert(word32, rotl(f6, 6), 0xC0u);
  word32 = insert(word32, rotl(f6, 6), 0x400u);
  Set32(h + 28, (rotl(f9, 2) & 0xFFFFFFFCu) | (word28 & 0xFFFFFC00u) | 2u);
  Set32(h + 44, insert(old44, rotl(l.levels - 1, 6), 0x3C0u));
  Set32(h + 32, word32);
  Set32(h + 48, insert(w48, rotl(l.packed, 11), 0x800u));
  Set32(h + 40, f17 | (old40 & 0x7FF80000u));
}

// CreateTexture's last step: the texture memory's addresses into the header (+32's top 20 bits the base level's,
// +48's the mips', 0 when there are none).
inline void D3dTextureHeaderAddresses(const Memory& m, uint32_t header, uint32_t base_memory, uint32_t mip_memory) {
  using detail::At32;
  using detail::Set32;
  uint8_t* h = m.Host(header);
  Set32(h + 32, (At32(h + 32) & 0xFFFu) | (base_memory & 0xFFFFF000u));
  Set32(h + 48, (mip_memory & 0xFFFFF000u) | (At32(h + 48) & 0xFFFu));
}

}  // namespace any360::xdk
