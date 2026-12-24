#include "city.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include "any360/gfx/command_processor.h"
#include "any360/xdk/d3d_records.h"
#include "any360/gfx/vulkan/textures.h"
#include "ucode_encode.h"

namespace any360::bench {

namespace {

using gfx::pm4::Type0;
using gfx::pm4::Type3;
namespace pm4 = gfx::pm4;
namespace t = gfx::test;
namespace uc = rex::graphics::ucode;
using rex::graphics::xenos::VertexFormat;

constexpr uint32_t kIndexOffset = 1024;  // indices after the vertices in the geometry block
constexpr uint32_t kBoxFirst = 0, kGroundFirst = kBoxVertices, kBillboardFirst = kBoxVertices + kQuadVertices;
constexpr uint32_t kBoxIndexFirst = 0, kGroundIndexFirst = kBoxIndices, kBillboardIndexFirst = kBoxIndices + kQuadIndices;
constexpr uint32_t kMainColorTile = 0, kMainDepthTile = 720, kMinimapTile = 1440;
// EDRAM's tiles (2048): 80x16 samples of 32 bits. A frame in bands without MSAA leaves the tiles from kBandEnd on free.
constexpr uint32_t kTileWidth = 80, kTileRows = 16, kBandEnd = 1920;
constexpr float kSpacing = 10.0f;
// gpu: the box variants' streams in CityMemory::gpu_geometry (byte offsets): the strip indices (24 + 5 resets), each
// variant's vertex buffer (24 vertices, kGpuStride dwords each; the strip's has a 25th, its reset index) and the quad
// list's indices. The strip's reset index is a vertex above the box: strips not cut there would reach it, in sight.
constexpr uint32_t kGpuStripIndices = 0, kGpuStripCount = 6 * 4 + 5, kGpuQuadIndices = 0xE00, kGpuStripReset = kBoxVertices;
constexpr uint32_t kGpuVertices[kGpuBoxVariants] = {0x1000, 0x100, 0x400, 0x700, 0xA00};
constexpr uint32_t kGpuStride[kGpuBoxVariants] = {kVertexFloats, 4, 4, 3, 4};
constexpr uint32_t kTriangleList = 4, kTriangleStrip = 6, kQuadList = 13;
// gpu: the boxes' cull mode (PA_SU_SC_MODE_CNTL cull_back), and the red ground's polygon offset (slope scale, constant).
constexpr uint32_t kGpuCull = 1u << 1;
constexpr float kGpuOffsetScale = -2.0f, kGpuOffset = -64.0f;
// gpu: the texture probe's cells (City::CheckProbe): k_8, k_5_6_5, k_16_16, DXT2_3, DXN, a k_24_8_FLOAT depth resolve,
// the six faces of a cube and the four z slices of a 3D texture. The CPU writes seven textures (the five 2D ones,
// the cube, the 3D one) at their offsets in CityMemory::gpu_textures, each rewritten in turn by Stream; the depth
// resolve and the probe's resolve follow. In EDRAM, the probe's colour and the depth pass's surfaces lie past the
// minimap's.
enum : uint32_t { kProbe8, kProbe565, kProbe1616, kProbeDxt3, kProbeDxn, kProbeDepth, kProbeCube, kProbe3D = kProbeCube + 6 };
constexpr uint32_t kProbeTextures = 7, kProbeTextureCube = 5, kProbeTexture3D = 6, kProbeSlices = 4, kProbeFaceBytes = 0x4000;
constexpr uint32_t kProbeOffset[kProbeTextures] = {0x00000, 0x01000, 0x03000, 0x07000, 0x0B000, 0x13000, 0x2B000};
constexpr uint32_t kProbeBytes[kProbeTextures] = {0x1000, 0x2000, 0x4000, 0x4000, 0x4000, 0x18000, 0x10000};
constexpr uint32_t kProbeDepthOffset = 0x0F000, kProbeResolveOffset = 0x50000;
constexpr uint32_t kProbeColorTile = 1500, kProbeDepthPassDepthTile = 1600, kProbeDepthPassColorTile = 1610;
// In CityMemory::gpu_geometry: the probe's quad (4 vertices, v1 layout), its indices and its two resolve rectangles.
constexpr uint32_t kProbeQuadVertices = 0x1500, kProbeQuadIndices = 0x1580, kProbeRects = 0x1600;
constexpr uint32_t kProbeRewritePeriod = 10;  // Stream rewrites one probe texture every that many frames
// gpu: the render-target probe (RtPass), 64x64 surfaces at EDRAM tiles of their own (a 32 bpp one 4 tiles, a 64 bpp one
// 8), after the texture probe's (1500-1619): one draw a rectangle writes four targets (oC0-oC3) of four formats; the
// k_32_FLOAT one is read back through a texture fetch into a k_16_16_16_16_FLOAT target; a D24S8 surface is read as
// k_8_8_8_8 (its EDRAM words). Each resolved into the probe's memory, filled with the 0xEE marker by Build.
constexpr uint32_t kRtTile8888 = 1700, kRtTile1010102 = 1704, kRtTileHalf4 = 1708, kRtTileFloat = 1716, kRtTileFetch = 1720,
                   kRtTileDepth = 1728, kRtTileScratch = 1732;
constexpr uint32_t kRtOffset8888 = 0xA0000, kRtOffset1010102 = 0xA4000, kRtOffsetHalf4 = 0xA8000, kRtOffsetFloat = 0xB0000,
                   kRtOffsetFetch = 0xB4000, kRtOffsetDepth = 0xBC000;
void WriteProbeTexture(uint8_t* base, uint32_t texture, uint32_t version);
// hdr: the resolve rectangles (the HDR pass, then each bloom level) after the msaa bands'; the buildings' gain into
// the HDR target, its resolve's exponent bias, and the tonemap's exposure and bloom weights.
constexpr uint32_t kHdrRects = 0x200, kBloomDepthTile = 1600;
constexpr float kHdrGain = 3.0f, kExposure = 1.2f, kBloomWeights[kBloomLevels] = {0.3f, 0.2f, 0.15f, 0.1f};
constexpr int32_t kHdrBias = -2;

uint32_t Hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7FEB352Du;
  x ^= x >> 15;
  x *= 0x846CA68Bu;
  x ^= x >> 16;
  return x;
}
uint32_t Bits(float f) { return std::bit_cast<uint32_t>(f); }
uint32_t Be(uint32_t v) { return std::byteswap(v); }
void StoreBe32(uint8_t* p, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 4);
}
void StoreBe16(uint8_t* p, uint16_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 2);
}

struct Mat {
  float m[4][4] = {};
  static Mat Identity() {
    Mat r;
    for (int i = 0; i < 4; ++i) r.m[i][i] = 1;
    return r;
  }
  Mat operator*(const Mat& b) const {
    Mat r;
    for (int i = 0; i < 4; ++i) {
      for (int j = 0; j < 4; ++j) {
        float s = 0;
        for (int k = 0; k < 4; ++k) s += m[i][k] * b.m[k][j];
        r.m[i][j] = s;
      }
    }
    return r;
  }
  void Apply(const float p[4], float out[4]) const {
    for (int i = 0; i < 4; ++i) out[i] = m[i][0] * p[0] + m[i][1] * p[1] + m[i][2] * p[2] + m[i][3] * p[3];
  }
  void Store(uint32_t* words) const {
    for (int i = 0; i < 4; ++i) {
      for (int j = 0; j < 4; ++j) words[4 * i + j] = Be(Bits(m[i][j]));
    }
  }
};

Mat World(float x, float y, float z, float sx, float sy, float sz) {
  Mat r;
  r.m[0][0] = sx, r.m[1][1] = sy, r.m[2][2] = sz, r.m[3][3] = 1;
  r.m[0][3] = x, r.m[1][3] = y, r.m[2][3] = z;
  return r;
}

Mat LookAt(const float eye[3], const float at[3]) {
  float z[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
  auto normalize = [](float* v) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3; ++i) v[i] /= l;
  };
  normalize(z);
  const float up[3] = {0, 1, 0};
  float x[3] = {up[1] * z[2] - up[2] * z[1], up[2] * z[0] - up[0] * z[2], up[0] * z[1] - up[1] * z[0]};
  normalize(x);
  const float y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
  Mat r;
  const float* axes[3] = {x, y, z};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) r.m[i][j] = axes[i][j];
    r.m[i][3] = -(axes[i][0] * eye[0] + axes[i][1] * eye[1] + axes[i][2] * eye[2]);
  }
  r.m[3][3] = 1;
  return r;
}

Mat Perspective(float fov_y, float aspect, float near_z, float far_z) {
  const float f = 1.0f / std::tan(fov_y / 2), q = far_z / (far_z - near_z);
  Mat r;
  r.m[0][0] = f / aspect, r.m[1][1] = f, r.m[2][2] = q, r.m[2][3] = -q * near_z, r.m[3][2] = 1;
  return r;
}

// A big-endian PM4 stream over guest memory. `records`: the same commands written as Any360's native D3D records
// (any360/xdk/d3d_records.h), as the D3D natives write them: each packet, once complete, becomes its record
// (registers and constants a register record, draws, bins, events and shaders theirs); any other packet stays PM4.
struct Pm4 {
  uint8_t* p;
  uint32_t n = 0;
  bool records = false;
  // gpu: shaders loaded by address from this blob (guest memory: its host pointer and physical address), each
  // microcode written there at its first use in the frame (the same offsets every frame).
  uint8_t* blob = nullptr;
  uint32_t blob_address = 0, blob_used = 0;
  std::vector<std::pair<const uint32_t*, uint32_t>> blob_offsets;
  std::vector<uint32_t> pending;  // records: the words of the packet being written

  void Put(uint32_t v) {
    if (records) pending.push_back(v), Drain();
    else StoreBe32(p + 4 * n++, v);
  }
  void Put(std::initializer_list<uint32_t> words) {
    if (!records) {
      for (uint32_t w : words) StoreBe32(p + 4 * n++, w);
      return;
    }
    pending.insert(pending.end(), words.begin(), words.end());
    Drain();
  }
  void Raw(const uint32_t* big_endian, uint32_t count) {
    if (!records) {
      std::memcpy(p + 4 * n, big_endian, 4 * count);
      n += count;
      return;
    }
    for (uint32_t i = 0; i < count; ++i) pending.push_back(std::byteswap(big_endian[i]));
    Drain();
  }
  void Reg(uint32_t index, uint32_t value) { Put({Type0(index, 1), value}); }

  void Host(uint32_t v) {  // a record's word, in the host's order
    std::memcpy(p + 4 * n++, &v, 4);
  }
  void Record(xdk::record::Kind kind, uint32_t argument, bool predicated, const uint32_t* words, uint32_t count) {
    StoreBe32(p + 4 * n++, xdk::record::Header(1 + count, predicated));
    Host(xdk::record::KindWord(kind, argument));
    for (uint32_t i = 0; i < count; ++i) Host(words[i]);
  }
  // The complete packets at the head of `pending`, each written as its record (or as PM4).
  void Drain() {
    size_t at = 0;
    while (at < pending.size()) {
      const uint32_t header = pending[at], type = header >> 30;
      const uint32_t count = type == 0 || type == 3 ? ((header >> 16) & 0x3FFF) + 1 : 0;
      if (pending.size() - at < 1 + size_t(count)) break;
      const uint32_t* w = pending.data() + at + 1;
      const uint32_t opcode = (header >> 8) & 0x7F;
      const bool predicated = header & 1;
      if (type == 0 && !(header & 0x8000)) {
        Record(xdk::record::kRegisters, header & 0x7FFF, false, w, count);
      } else if (type == 3 && opcode == pm4::SET_CONSTANT && count >= 1) {
        static constexpr uint32_t kBase[] = {0x4000, 0x4800, 0x4900, 0x4908, 0x2000};  // ALU, fetch, bool, loop, registers
        const uint32_t kind = (w[0] >> 16) & 0xFF;
        if (kind < 5) Record(xdk::record::kRegisters, kBase[kind] + (w[0] & 0x7FF), predicated, w + 1, count - 1);
      } else if (type == 3 && opcode == pm4::DRAW_INDX && count >= 2) {
        const uint32_t source = (w[1] >> 6) & 3;  // the query dword dropped (PA_SC_VIZ_QUERY gives it)
        Record(xdk::record::kDraw, source, predicated, w + 1, source == 0 && count >= 4 ? 3 : 1);
      } else if (type == 3 && opcode == pm4::DRAW_INDX_2 && count >= 1) {
        Record(xdk::record::kDraw, (w[0] >> 6) & 3, predicated, w, 1);
      } else if (type == 3 && (opcode == pm4::SET_BIN_MASK || opcode == pm4::SET_BIN_SELECT) && count >= 2) {
        const uint32_t low = opcode == pm4::SET_BIN_MASK ? 0 : 2;
        Record(xdk::record::kBins, low + 1, predicated, w, 1);  // the high half first, as the packet has it
        Record(xdk::record::kBins, low, predicated, w + 1, 1);
      } else if (type == 3 && opcode == pm4::IM_LOAD_IMMEDIATE && count >= 2) {
        StoreBe32(p + 4 * n++, xdk::record::Header(1 + (count - 2), predicated));
        Host(xdk::record::KindWord(xdk::record::kShader, w[0]));
        for (uint32_t i = 2; i < count; ++i) StoreBe32(p + 4 * n++, w[i]);  // the microcode as in memory
      } else if (type == 3 && (opcode == pm4::EVENT_WRITE || opcode == pm4::EVENT_WRITE_SHD ||
                               opcode == pm4::EVENT_WRITE_EXT || opcode == pm4::EVENT_WRITE_ZPD)) {
        Record(xdk::record::kEvent, opcode, predicated, w, count);
      } else {
        for (uint32_t i = 0; i <= count; ++i) StoreBe32(p + 4 * n++, pending[at + i]);
      }
      at += 1 + count;
    }
    pending.erase(pending.begin(), pending.begin() + at);
  }
  // gpu: `words` at its place in the blob, written there once (the first frame) and kept.
  void Place(const std::vector<uint32_t>& words) {
    for (const auto& [key, at] : blob_offsets) {
      if (key == words.data()) return;
    }
    for (size_t i = 0; i < words.size(); ++i) {
      uint8_t* at = blob + blob_used + 4 * i;
      if ((uint32_t(at[0]) << 24 | uint32_t(at[1]) << 16 | uint32_t(at[2]) << 8 | at[3]) != words[i]) StoreBe32(at, words[i]);
    }
    blob_offsets.emplace_back(words.data(), blob_used);
    blob_used += (uint32_t(words.size()) * 4 + 31) & ~31u;
  }
  void Shader(uint32_t type, const std::vector<uint32_t>& words) {
    if (blob) {
      uint32_t offset = UINT32_MAX;
      for (const auto& [key, at] : blob_offsets) {
        if (key == words.data()) offset = at;
      }
      if (offset == UINT32_MAX) {
        offset = blob_used;
        for (size_t i = 0; i < words.size(); ++i) StoreBe32(blob + offset + 4 * i, words[i]);
        blob_used += (uint32_t(words.size()) * 4 + 31) & ~31u;
        blob_offsets.emplace_back(words.data(), offset);
      }
      Put({Type3(pm4::IM_LOAD, 2), (blob_address + offset) | type, uint32_t(words.size())});
      return;
    }
    Put({Type3(pm4::IM_LOAD_IMMEDIATE, 2 + uint32_t(words.size())), type, uint32_t(words.size())});
    for (uint32_t w : words) Put(w);
  }
};

uint32_t TextureFormat(TextureKind kind) { return kind == TextureKind::k8888 ? 6 : kind == TextureKind::kDxt1 ? 18 : 20; }
uint32_t TextureEndian(TextureKind kind) { return kind == TextureKind::k8888 ? 2 : 1; }

bool g_preconverted = false;

// `tiled` false: the texels read linearly (a texture the renderer reads from memory even over a resolve it keeps).
// `cpu`: one of the CPU-written textures (untiled with no swap when they are written preconverted).
void TextureFetch(Pm4& s, uint32_t base, TextureKind kind, uint32_t size, bool clamp, bool tiled = true, bool cpu = false) {
  const uint32_t wrap = clamp ? (2u << 10 | 2u << 13) : 0;
  const bool plain = cpu && g_preconverted;
  s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | wrap | (size / 32) << 22 | (tiled && !plain ? 1u << 31 : 0u),
         TextureFormat(kind) | (plain ? 0u : TextureEndian(kind)) << 6 | base, (size - 1) | (size - 1) << 13,
         0x688u << 1 | 1u << 19 | 1u << 21, 0, 1u << 9});
}

// A clamped, filtered, tiled texture of any format: `pitch` texels a row (a multiple of 32).
void TextureFetchAt(Pm4& s, uint32_t base, uint32_t format, uint32_t endian, uint32_t width, uint32_t height, uint32_t pitch) {
  s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | (pitch / 32) << 22 | 1u << 31,
         format | endian << 6 | base, (width - 1) | (height - 1) << 13, 0x688u << 1 | 1u << 19 | 1u << 21, 0, 1u << 9});
}

// A resolve of the colour surface to `dest` (RB_COPY_DEST_INFO `dest_info`: endian, format, exponent bias); `clear`:
// its colour (black, both words of a 64-bit target) and depth cleared after.
void ResolveTo(Pm4& s, uint32_t rect, uint32_t dest, uint32_t pitch, uint32_t height, uint32_t dest_info, bool clear) {
  s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
  s.Put({Type0(0x2318, 4), clear ? (1u << 8 | 1u << 9) : 0u, dest, pitch | height << 16, dest_info});
  s.Put({Type0(0x231D, 3), 0xFFFFFF00, 0, 0});  // RB_DEPTH_CLEAR, RB_COLOR_CLEAR, RB_COLOR_CLEAR_LO
  s.Reg(0x2208, 6);
  s.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 8});
  s.Reg(0x2208, 4);
}

// The pass's fixed state: surfaces, viewport, scissors, depth and blending.
void PassState(Pm4& s, uint32_t pitch, uint32_t height, uint32_t color_tile, uint32_t depth_tile, bool depth) {
  s.Put({Type0(0x2000, 3), pitch, color_tile, depth_tile});  // RB_SURFACE_INFO, RB_COLOR_INFO (k_8_8_8_8), RB_DEPTH_INFO (24_8)
  s.Reg(0x2208, 4);                                          // RB_MODECONTROL: colour and depth
  s.Put({Type0(0x2100, 4), 0xFFFFFF, 0, 0, 0});
  s.Reg(0x2206, 0x3F | 1u << 10);  // PA_CL_VTE_CNTL
  s.Put({Type0(0x210F, 6), Bits(pitch / 2.0f), Bits(pitch / 2.0f), Bits(-float(height) / 2.0f), Bits(height / 2.0f),
         Bits(1), Bits(0)});
  s.Put({Type0(0x200E, 2), 0, height << 16 | pitch});
  s.Put({Type0(0x2080, 3), 0, 0, height << 16 | pitch});
  // RB_DEPTHCONTROL (z test and write, less-equal), RB_BLENDCONTROL0 (one, zero).
  s.Put({Type0(0x2200, 2), depth ? (1u << 1 | 1u << 2 | 3u << 4) : 0u, 0x00010001});
  s.Put({Type0(0x2209, 3), 0x00010001, 0x00010001, 0x00010001});
  s.Reg(0x2104, 0xF);
  s.Reg(0x2205, 0);
}

// `samples`: RB_COPY_CONTROL's copy_sample_select (0: sample 0; 4: samples 0 and 1 averaged; 6: all four averaged).
void Resolve(Pm4& s, uint32_t rect, uint32_t dest, uint32_t pitch, uint32_t height, bool clear_depth, uint32_t clear_color,
             bool clear = true, uint32_t samples = 0) {
  s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
  s.Put({Type0(0x2318, 4), samples << 4 | (clear ? 1u << 8 : 0u) | (clear_depth ? 1u << 9 : 0u), dest, pitch | height << 16,
         2u | 6u << 7});
  s.Reg(0x231E, clear_color);
  s.Reg(0x231D, 0xFFFFFF00);
  s.Reg(0x2208, 6);
  s.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 8});
  s.Reg(0x2208, 4);
}

// `predicated`: the draw runs only in the bins SET_BIN_MASK and SET_BIN_SELECT share (predicated tiling). `gain`
// scales the tint (above 1 in an HDR target).
// gpu: a box drawn with its matrix loaded from guest memory (LOAD_ALU_CONSTANT) instead of written in the packet.
void DrawLoaded(Pm4& s, uint32_t matrix_address, uint32_t tint, uint32_t index_base, uint32_t count,
                uint32_t primitive = kTriangleList) {
  s.Put({Type3(pm4::LOAD_ALU_CONSTANT, 3), matrix_address, 0u << 16 | 0, kMatrixWords});
  s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits((tint & 0xFF) / 255.0f), Bits(((tint >> 8) & 0xFF) / 255.0f),
         Bits(((tint >> 16) & 0xFF) / 255.0f), Bits(1)});
  s.Put({Type3(pm4::DRAW_INDX, 4), 0, primitive | 0u << 6 | count << 16, index_base, count | 1u << 30});
}

void Draw(Pm4& s, const uint32_t* matrix, uint32_t tint, uint32_t index_base, uint32_t count, bool predicated = false,
          float gain = 1.0f, float alpha = 1.0f) {
  s.Put({Type3(pm4::SET_CONSTANT, 17), 0u << 16 | 0});
  s.Raw(matrix, kMatrixWords);
  s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits((tint & 0xFF) / 255.0f * gain),
         Bits(((tint >> 8) & 0xFF) / 255.0f * gain), Bits(((tint >> 16) & 0xFF) / 255.0f * gain), Bits(alpha)});
  s.Put({Type3(pm4::DRAW_INDX, 4, predicated), 0, 4u | 0u << 6 | count << 16, index_base, count | 1u << 30});
}

// The texel of a facade: a grid of windows, lit or dark by cell, on a wall colour.
uint32_t Facade(uint32_t x, uint32_t y, uint32_t seed) {
  const uint32_t cell = Hash((x / 32) * 977 + (y / 32) * 131 + seed);
  const bool frame = x % 32 < 6 || y % 32 < 8;
  const uint32_t wall = Hash(seed * 7 + 1);
  uint32_t r = 70 + (wall & 63), g = 70 + ((wall >> 8) & 63), b = 80 + ((wall >> 16) & 63);
  if (!frame) {
    const bool lit = (cell & 3) != 0;
    r = lit ? 200 + (cell >> 8 & 55) : 25, g = lit ? 180 + (cell >> 16 & 60) : 30, b = lit ? 90 + (cell >> 24 & 60) : 45;
  }
  const uint32_t noise = Hash(x * 7919 + y * 104729 + seed) & 15;
  return std::min(255u, r + noise) | std::min(255u, g + noise) << 8 | std::min(255u, b + noise) << 16 | 0xFFu << 24;
}

uint16_t To565(uint32_t rgba) {
  return uint16_t(((rgba & 0xFF) >> 3) << 11 | ((rgba >> 8 & 0xFF) >> 2) << 5 | (rgba >> 16 & 0xFF) >> 3);
}

void WriteTexture(uint8_t* physical, uint32_t base, uint32_t texture, uint32_t seed) {
  const TextureKind kind = KindOf(texture);
  uint8_t* out = physical + base;
  if (kind == TextureKind::k8888) {
    for (uint32_t y = 0; y < kTextureSize; ++y) {
      for (uint32_t x = 0; x < kTextureSize; ++x) {
        const uint32_t texel = Facade(x, y, seed);
        if (g_preconverted) {
          std::memcpy(out + 4 * (y * kTextureSize + x), &texel, 4);
        } else {
          StoreBe32(out + uint32_t(gfx::vk::TiledOffset2D(int32_t(x), int32_t(y), kTextureSize, 2)), texel);
        }
      }
    }
    return;
  }
  const uint32_t blocks = kTextureSize / 4, block_bytes = kind == TextureKind::kDxt1 ? 8 : 16;
  for (uint32_t by = 0; by < blocks; ++by) {
    for (uint32_t bx = 0; bx < blocks; ++bx) {
      // Endpoints from the facade at the block's corners, indices from a hash: a PC-order block, then each 16-bit
      // word swapped (the 8-in-16 endianness titles store DXT blocks in).
      uint8_t block[16] = {};
      uint8_t* color = block;
      if (kind == TextureKind::kDxt5) {
        const uint32_t h = Hash(bx * 31 + by * 17 + seed);
        block[0] = uint8_t(255 - (by * 3)), block[1] = uint8_t(h & 0x7F);
        for (int i = 2; i < 8; ++i) block[i] = uint8_t(Hash(h + i));
        color = block + 8;
      }
      uint16_t c0 = To565(Facade(bx * 4, by * 4, seed)), c1 = To565(Facade(bx * 4 + 3, by * 4 + 3, seed ^ 0x55));
      if (c0 < c1) std::swap(c0, c1);
      const uint32_t indices = Hash(bx * 131 + by * 7 + seed * 3);
      color[0] = uint8_t(c0), color[1] = uint8_t(c0 >> 8), color[2] = uint8_t(c1), color[3] = uint8_t(c1 >> 8);
      for (int i = 0; i < 4; ++i) color[4 + i] = uint8_t(indices >> (8 * i));
      if (g_preconverted) {
        std::memcpy(out + (by * blocks + bx) * block_bytes, block, block_bytes);
        continue;
      }
      for (uint32_t i = 0; i < block_bytes; i += 2) std::swap(block[i], block[i + 1]);
      const uint32_t at = uint32_t(gfx::vk::TiledOffset2D(int32_t(bx), int32_t(by), blocks, kind == TextureKind::kDxt1 ? 3 : 4));
      std::memcpy(out + at, block, block_bytes);
    }
  }
}

}  // namespace

void SetPreconvertedTextures(bool on) { g_preconverted = on; }
bool PreconvertedTextures() { return g_preconverted; }

TextureKind KindOf(uint32_t texture) {
  return texture < 8 ? TextureKind::kDxt1 : texture < 12 ? TextureKind::kDxt5 : TextureKind::k8888;
}

uint32_t TextureBytes(uint32_t texture) {
  const uint32_t texels = kTextureSize * kTextureSize;
  switch (KindOf(texture)) {
    case TextureKind::kDxt1: return texels / 2;
    case TextureKind::kDxt5: return texels;
    default: return texels * 4;
  }
}

uint32_t GeometryBytes() { return 4096; }

City::City(const CityOptions& options) : options_(options) {
  if (options_.samples == 1) {
    // One pass holds its colour below kMainDepthTile; more is drawn in bands, their colour and depth below kBandEnd.
    const uint32_t across = (options_.width + kTileWidth - 1) / kTileWidth;
    if (across * ((options_.height + kTileRows - 1) / kTileRows) > kMainDepthTile) {
      const uint32_t most = kBandEnd / (2 * across) * kTileRows & ~31u;
      const uint32_t bands = (options_.height + most - 1) / most;
      band_rows_ = ((options_.height + bands - 1) / bands + 31) & ~31u;
    }
  }
  grid_ = std::max(1u, uint32_t(std::ceil(std::sqrt(double(options_.objects)))));
  {
    std::vector<uint32_t>& w = vs_;
    t::PushCfPair(w, t::CfAlloc(uc::AllocType::kVsPosition, 0), t::CfExec(uc::ControlFlowOpcode::kExec, 2, 6, 0b0101));
    t::PushCfPair(w, t::CfAlloc(uc::AllocType::kVsInterpolators, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 8, 1, 0));
    t::PushVertexFetch(w, 1, 0, 0, VertexFormat::k_32_32_32_32_FLOAT, kVertexFloats, 0);
    t::PushVertexFetch(w, 2, 0, 0, VertexFormat::k_32_32_FLOAT, kVertexFloats, 4);
    for (uint32_t i = 0; i < 4; ++i) {
      t::Alu a;
      a.vector = uc::AluVectorOpcode::kDp4;
      a.vector_mask = 1u << i;
      a.dest = uint32_t(uc::ExportRegister::kVSPosition);
      a.is_export = true;
      a.src1 = {1, true};
      a.src2 = {i, false};
      t::PushAlu(w, a);
    }
    t::PushAluVector(w, uc::AluVectorOpcode::kMax, uint32_t(uc::ExportRegister::kVSInterpolator0), true, 0b1111, {2, true},
                     {2, true});
  }
  {
    std::vector<uint32_t>& w = ps_tint_;
    t::PushCfPair(w, t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 2, 0b0001));
    t::PushTextureFetch2D(w, 1, 0, 1);
    t::PushAluVector(w, uc::AluVectorOpcode::kMul, uint32_t(uc::ExportRegister::kPSColor0), true, 0b1111, {1, true},
                     {0, false});
  }
  {
    // The memexport vertex shader: position c2 (nothing drawn: EDRAM mode 0), then
    // `mad eA, r0.xxxx, c0 (0, 1, 0, 0), c1 (the stream)` and `mad eM0, r0.xxxx, c3 (1, 0, 0, 0), c4 (0, frame, 20, 30)`:
    // element r0.x (the vertex index) is (index, frame, 20, 30).
    std::vector<uint32_t> words;
    t::Alu position;
    position.vector_mask = 0b1111, position.is_export = true;
    position.dest = uint32_t(uc::ExportRegister::kVSPosition), position.src1 = position.src2 = {2, false};
    t::PushAlu(words, position);
    const uint32_t xxxx = 0 | 3u << 2 | 2u << 4 | 1u << 6;
    t::Alu address, data;
    address.vector = data.vector = uc::AluVectorOpcode::kMad;
    address.vector_mask = data.vector_mask = 0b1111, address.is_export = data.is_export = true;
    address.dest = uint32_t(uc::ExportRegister::kExportAddress), data.dest = uint32_t(uc::ExportRegister::kExportData0);
    address.src1 = data.src1 = {0, true}, address.src1_swizzle = data.src1_swizzle = xxxx;
    address.src2 = {0, false}, address.src3 = {1, false};
    data.src2 = {3, false}, data.src3 = {4, false};
    t::PushAlu(words, address);
    t::PushAlu(words, data);
    vs_memexport_ = t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0), t::CfExec(uc::ControlFlowOpcode::kExec, 2, 1, 0),
                                      t::CfAlloc(uc::AllocType::kMemory, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 3, 2, 0)},
                                     words);
  }
  vs_points_ = t::BuildFetchPositionShader();
  {
    // gpu: the box shader with each variant's fetches: position into r1 (w one where the format has none), texcoord
    // into r2, then the same transform and interpolator as vs_.
    constexpr uint32_t kXyz1 = 0 | 1u << 3 | 2u << 6 | 5u << 9, kKeep = 7;
    auto fetch = [](VertexFormat format, uint32_t dest, uint32_t stride, int32_t offset, uint32_t swizzle, bool is_signed = false,
                    bool is_integer = false, int32_t exp_adjust = 0) {
      t::VertexFetch f;
      f.dest = dest, f.format = format, f.stride_dwords = stride, f.offset_dwords = offset, f.dest_swizzle = swizzle;
      f.is_signed = is_signed, f.is_integer = is_integer, f.exp_adjust = exp_adjust;
      return f;
    };
    const uint32_t xyzw = 0 | 1u << 3 | 2u << 6 | 3u << 9;
    const std::vector<t::VertexFetch> fetches[kGpuBoxVariants] = {
        {fetch(VertexFormat::k_32_32_32_32_FLOAT, 1, kVertexFloats, 0, xyzw), fetch(VertexFormat::k_32_32_FLOAT, 2, kVertexFloats, 4, xyzw)},
        {fetch(VertexFormat::k_32_32_32_FLOAT, 1, 4, 0, kXyz1), fetch(VertexFormat::k_8_8_8_8, 2, 4, 3, xyzw)},
        {fetch(VertexFormat::k_32_FLOAT, 1, 4, 0, 0 | kKeep << 3 | kKeep << 6 | kKeep << 9),
         fetch(VertexFormat::k_32_FLOAT, 1, 4, 1, kKeep | 0u << 3 | kKeep << 6 | kKeep << 9),
         fetch(VertexFormat::k_32_FLOAT, 1, 4, 2, kKeep | kKeep << 3 | 0u << 6 | 5u << 9),
         fetch(VertexFormat::k_2_10_10_10, 2, 4, 3, xyzw)},
        {fetch(VertexFormat::k_16_16_16_16, 1, 3, 0, kXyz1, true, true, -1), fetch(VertexFormat::k_16_16_FLOAT, 2, 3, 2, xyzw)},
        {fetch(VertexFormat::k_32_32_32_FLOAT, 1, 4, 0, kXyz1), fetch(VertexFormat::k_16_16, 2, 4, 3, xyzw)},
    };
    for (uint32_t v = 0; v < kGpuBoxVariants; ++v) {
      // The fetches and the transform in two execs (an exec runs at most 7 instructions), from slot 3.
      std::vector<uint32_t> w;
      const uint32_t n = uint32_t(fetches[v].size()), sequence = (1u << (2 * n)) / 3;  // 01 for each fetch
      for (const t::VertexFetch& f : fetches[v]) t::PushVertexFetch(w, f);
      for (uint32_t i = 0; i < 4; ++i) {
        t::Alu a;
        a.vector = uc::AluVectorOpcode::kDp4;
        a.vector_mask = 1u << i;
        a.dest = uint32_t(uc::ExportRegister::kVSPosition);
        a.is_export = true;
        a.src1 = {1, true};
        a.src2 = {i, false};
        t::PushAlu(w, a);
      }
      t::PushAluVector(w, uc::AluVectorOpcode::kMax, uint32_t(uc::ExportRegister::kVSInterpolator0), true, 0b1111, {2, true},
                       {2, true});
      vs_gpu_[v] = t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0), t::CfExec(uc::ControlFlowOpcode::kExec, 3, n, sequence),
                                     t::CfExec(uc::ControlFlowOpcode::kExec, 3 + n, 4, 0), t::CfAlloc(uc::AllocType::kVsInterpolators, 0),
                                     t::CfExec(uc::ControlFlowOpcode::kExecEnd, 3 + n + 4, 1, 0)},
                                    w);
    }
  }
  ps_plain_ = t::BuildTexturedPixelShader(1);
  ps_constant_ = t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false});
  for (uint32_t d = 0; d < 3; ++d) {
    // r2 = r0 * c0 + c1 (the cell's coordinates from its interpolated u, v), r1 = tf1[r2] point-sampled, oC0 = r1.
    using D = rex::graphics::xenos::FetchOpDimension;
    t::Alu coords;
    coords.vector = uc::AluVectorOpcode::kMad, coords.vector_mask = 0b1111, coords.dest = 2;
    coords.src1 = {0, true}, coords.src2 = {0, false}, coords.src3 = {1, false};
    t::Tex fetch;
    fetch.src = 2, fetch.mag = fetch.min = 0, fetch.mip = 0, fetch.computed_lod = false;
    fetch.dimension = d == 0 ? D::k2D : d == 1 ? D::kCube : D::k3DOrStacked;
    std::vector<uint32_t> w;
    t::PushAlu(w, coords);
    t::PushTex(w, fetch);
    t::PushAluVector(w, uc::AluVectorOpcode::kMax, uint32_t(uc::ExportRegister::kPSColor0), true, 0b1111, {1, true}, {1, true});
    ps_probe_[d] = t::BuildCfShader({t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 3, 0b0100)}, w);
  }
  {
    // oC0-oC3 = c4-c7 (Draw sets c0).
    std::vector<uint32_t> w;
    for (uint32_t i = 0; i < 4; ++i) {
      t::PushAluVector(w, uc::AluVectorOpcode::kMax, uint32_t(uc::ExportRegister::kPSColor0) + i, true, 0b1111, {4 + i, false},
                       {4 + i, false});
    }
    ps_mrt_ = t::BuildCfShader({t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 4, 0)}, w);
  }
}

void City::Build(const CityMemory& m) const {
  uint8_t* geometry = m.physical + m.geometry;
  // Vertices: the unit box (x, z in [-0.5, 0.5], y in [0, 1]) face by face, the ground quad (xz), the billboard
  // quad (xy, y in [0, 1]).
  struct V {
    float x, y, z, u, v;
  };
  std::vector<V> vertices;
  const float faces[6][4][3] = {
      {{0.5f, 0, -0.5f}, {0.5f, 0, 0.5f}, {0.5f, 1, 0.5f}, {0.5f, 1, -0.5f}},
      {{-0.5f, 0, 0.5f}, {-0.5f, 0, -0.5f}, {-0.5f, 1, -0.5f}, {-0.5f, 1, 0.5f}},
      {{0.5f, 0, 0.5f}, {-0.5f, 0, 0.5f}, {-0.5f, 1, 0.5f}, {0.5f, 1, 0.5f}},
      {{-0.5f, 0, -0.5f}, {0.5f, 0, -0.5f}, {0.5f, 1, -0.5f}, {-0.5f, 1, -0.5f}},
      {{-0.5f, 1, -0.5f}, {0.5f, 1, -0.5f}, {0.5f, 1, 0.5f}, {-0.5f, 1, 0.5f}},
      {{-0.5f, 0, 0.5f}, {0.5f, 0, 0.5f}, {0.5f, 0, -0.5f}, {-0.5f, 0, -0.5f}}};
  const float uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
  for (const auto& face : faces) {
    for (int i = 0; i < 4; ++i) vertices.push_back({face[i][0], face[i][1], face[i][2], uv[i][0], uv[i][1]});
  }
  const float ground[4][3] = {{-0.5f, 0, -0.5f}, {0.5f, 0, -0.5f}, {0.5f, 0, 0.5f}, {-0.5f, 0, 0.5f}};
  for (int i = 0; i < 4; ++i) vertices.push_back({ground[i][0], ground[i][1], ground[i][2], uv[i][0] * 16, uv[i][1] * 16});
  const float board[4][3] = {{-0.5f, 0, 0}, {0.5f, 0, 0}, {0.5f, 1, 0}, {-0.5f, 1, 0}};
  for (int i = 0; i < 4; ++i) vertices.push_back({board[i][0], board[i][1], board[i][2], uv[i][0], uv[i][1]});
  for (size_t i = 0; i < vertices.size(); ++i) {
    const V& v = vertices[i];
    const float f[kVertexFloats] = {v.x, v.y, v.z, 1, v.u, v.v};
    for (uint32_t c = 0; c < kVertexFloats; ++c) StoreBe32(geometry + 4 * (kVertexFloats * i + c), Bits(f[c]));
  }
  uint8_t* indices = geometry + kIndexOffset;
  uint32_t n = 0;
  for (uint16_t f = 0; f < 6; ++f) {
    for (uint16_t i : {0, 1, 2, 0, 2, 3}) StoreBe16(indices + 2 * n++, uint16_t(kBoxFirst + 4 * f + i));
  }
  for (uint16_t i : {0, 1, 2, 0, 2, 3}) StoreBe16(indices + 2 * n++, uint16_t(kGroundFirst + i));
  for (uint16_t i : {0, 1, 2, 0, 2, 3}) StoreBe16(indices + 2 * n++, uint16_t(kBillboardFirst + i));
  for (uint32_t i = 0; i < kTextureCount; ++i) WriteTexture(m.physical, m.textures[i], i, i * 1013 + 7);
  if (options_.gpu) {
    // The box in each variant's layout (big-endian dwords, fetched with the 8-in-32 swap): the strip indices (each
    // face 1, 2, 0, 3: the list's two triangles, a reset between faces), then per vertex: 0 the v1 layout, and a 25th
    // vertex 4 above the box; 1 x, y, z floats and u, v as 8_8_8_8 (x in the low byte); 2 the same floats and u, v as
    // 2_10_10_10; 3 x, y, z doubled as signed 16-bit integers (fetched times 2^-1, w one) and u, v as half floats;
    // 4 x, y, z floats and u, v as 16_16 unorm.
    uint8_t* g = m.physical + m.gpu_geometry;
    std::memset(g, 0, kGpuGeometryBytes);
    uint32_t k = 0;
    for (uint16_t f = 0; f < 6; ++f) {
      if (f) StoreBe16(g + kGpuStripIndices + 2 * k++, uint16_t(kGpuStripReset));
      for (uint16_t i : {1, 2, 0, 3}) StoreBe16(g + kGpuStripIndices + 2 * k++, uint16_t(kBoxFirst + 4 * f + i));
    }
    for (uint16_t i = 0; i < kBoxVertices; ++i) StoreBe16(g + kGpuQuadIndices + 2 * i, i);
    for (uint32_t i = 0; i <= kBoxVertices; ++i) {
      const float f[kVertexFloats] = {i < kBoxVertices ? vertices[kBoxFirst + i].x : 0, i < kBoxVertices ? vertices[kBoxFirst + i].y : 4,
                                      i < kBoxVertices ? vertices[kBoxFirst + i].z : 0, 1,
                                      i < kBoxVertices ? vertices[kBoxFirst + i].u : 0, i < kBoxVertices ? vertices[kBoxFirst + i].v : 0};
      for (uint32_t c = 0; c < kVertexFloats; ++c) StoreBe32(g + kGpuVertices[0] + 4 * (kVertexFloats * i + c), Bits(f[c]));
    }
    for (uint32_t i = 0; i < kBoxVertices; ++i) {
      const V& v = vertices[kBoxFirst + i];
      const uint32_t u1 = v.u > 0.5f, v1 = v.v > 0.5f;
      for (uint32_t variant : {1u, 2u, 4u}) {
        uint8_t* at = g + kGpuVertices[variant] + 4 * kGpuStride[variant] * i;
        StoreBe32(at, Bits(v.x)), StoreBe32(at + 4, Bits(v.y)), StoreBe32(at + 8, Bits(v.z));
        StoreBe32(at + 12, variant == 1 ? (u1 * 255 | v1 * 255 << 8) : variant == 2 ? (u1 * 1023 | v1 * 1023 << 10)
                                                                                 : (u1 * 65535 | v1 * 65535 << 16));
      }
      uint8_t* at = g + kGpuVertices[3] + 4 * kGpuStride[3] * i;
      auto twice = [](float x) { return uint32_t(uint16_t(int16_t(std::lround(2 * x)))); };
      StoreBe32(at, twice(v.x) | twice(v.y) << 16);
      StoreBe32(at + 4, twice(v.z));
      StoreBe32(at + 8, (u1 ? 0x3C00u : 0u) | (v1 ? 0x3C00u : 0u) << 16);
    }
    // The probe: its quad (x, y in 0..1, u = x, v = y: v 0 the top row), two triangles, the depth resolve's 64x64
    // rectangle and the probe's 512x128 one; every texture at version 0; both resolve destinations filled with a
    // marker no texel matches, so a resolve that never reached memory fails the check.
    for (uint32_t i = 0; i < 4; ++i) {
      const float x = float(i & 1), y = float(i >> 1), f[kVertexFloats] = {x, y, 0, 1, x, y};
      for (uint32_t c = 0; c < kVertexFloats; ++c) StoreBe32(g + kProbeQuadVertices + 4 * (kVertexFloats * i + c), Bits(f[c]));
    }
    uint32_t q = 0;
    for (uint16_t i : {0, 1, 2, 2, 1, 3}) StoreBe16(g + kProbeQuadIndices + 2 * q++, i);
    const float probe_rects[2][6] = {{0, 0, float(kGpuProbeSize), 0, float(kGpuProbeSize), float(kGpuProbeSize)},
                                     {0, 0, float(kGpuProbeWidth), 0, float(kGpuProbeWidth), float(kGpuProbeHeight)}};
    for (uint32_t r = 0; r < 2; ++r) {
      for (uint32_t i = 0; i < 6; ++i) StoreBe32(g + kProbeRects + 32 * r + 4 * i, Bits(probe_rects[r][i]));
    }
    uint8_t* probe = m.physical + m.gpu_textures;
    std::memset(probe, 0xEE, kGpuTextureBytes);
    for (uint32_t texture = 0; texture < kProbeTextures; ++texture) WriteProbeTexture(probe + kProbeOffset[texture], texture, 0);
  }
  const float rects[2][6] = {{0, 0, float(options_.width), 0, float(options_.width), float(options_.height)},
                             {0, 0, float(kMinimapSize), 0, float(kMinimapSize), float(kMinimapSize)}};
  for (uint32_t r = 0; r < 2; ++r) {
    for (uint32_t i = 0; i < 6; ++i) StoreBe32(m.physical + m.rects + 32 * r + 4 * i, Bits(rects[r][i]));
  }
  if (options_.hdr) {
    uint32_t w, h, pitch;
    HdrSize(w, h);
    for (uint32_t r = 0; r <= kBloomLevels; ++r) {
      if (r) BloomSize(r - 1, w, h, pitch);
      const float rect[6] = {0, 0, float(w), 0, float(w), float(h)};
      for (uint32_t i = 0; i < 6; ++i) StoreBe32(m.physical + m.rects + kHdrRects + 32 * r + 4 * i, Bits(rect[i]));
    }
  }
  for (uint32_t band = 0; Bands() > 1 && band < Bands(); ++band) {
    uint32_t top, rows;
    Band(band, top, rows);
    const float w = float(options_.width), t0 = float(top), t1 = float(top + rows);
    const float rect[6] = {0, t0, w, t0, w, t1};
    for (uint32_t i = 0; i < 6; ++i) StoreBe32(m.physical + m.rects + kRectBytes + 32 * band + 4 * i, Bits(rect[i]));
  }
}

void City::Animate(uint32_t frame, uint32_t begin, uint32_t end, ObjectSlot* slots) const {
  const float extent = grid_ * kSpacing, angle = float(frame) * 0.003f, radius = extent * 0.55f;
  const float eye[3] = {std::cos(angle) * radius, 60.0f + 30.0f * std::sin(angle * 2.3f), std::sin(angle) * radius};
  const float at[3] = {0, 10, 0};
  const Mat view_projection =
      Perspective(1.0f, float(options_.width) / float(options_.height), 1.0f, 4.0f * extent) * LookAt(eye, at);
  Mat top = Mat::Identity();
  const float half = extent / 2;
  const uint32_t bands = Bands();
  top.m[0][0] = 1 / half;
  top.m[1][1] = 0, top.m[1][2] = 1 / half;
  top.m[2][2] = 0, top.m[2][1] = 1.0f / 400, top.m[2][3] = 0.5f;
  for (uint32_t i = begin; i < end; ++i) {
    ObjectSlot& s = slots[i];
    const uint32_t h = Hash(i * 2654435761u + 17);
    const float x = (float(i % grid_) - grid_ / 2.0f) * kSpacing, z = (float(i / grid_) - grid_ / 2.0f) * kSpacing;
    const float w = 4.0f + float(h & 3), height = 4.0f + float((h >> 4) % 40);
    const Mat world = World(x, 0, z, w, height, w);
    const Mat main = view_projection * world;
    const float center[4] = {0, 0.5f, 0, 1};
    float c[4];
    main.Apply(center, c);
    const bool visible = c[3] > 1.0f && std::fabs(c[0]) <= 1.2f * c[3] + 30 && std::fabs(c[1]) <= 1.2f * c[3] + 30;
    s.visible = Be(visible ? 1 : 0);
    s.texture = Be((h >> 10) % kTextureCount);
    s.tint = Be(0xFF000000u | (160 + (h >> 14 & 95)) | (160 + (h >> 19 & 95)) << 8 | (160 + (h >> 24 & 95)) << 16);
    main.Store(s.main);
    (top * world).Store(s.minimap);
    // The bands its box reaches on screen (its 8 corners projected); all when a corner is behind the eye.
    uint32_t bins = 0;
    if (bands > 1) {
      float low = 1e30f, high = -1e30f;
      bool behind = false;
      for (uint32_t corner = 0; corner < 8; ++corner) {
        const float p[4] = {corner & 1 ? 0.5f : -0.5f, corner & 2 ? 1.0f : 0.0f, corner & 4 ? 0.5f : -0.5f, 1};
        float q[4];
        main.Apply(p, q);
        if (q[3] <= 0.01f) {
          behind = true;
          break;
        }
        const float row = (1 - q[1] / q[3]) * 0.5f * float(options_.height);
        low = std::min(low, row), high = std::max(high, row);
      }
      for (uint32_t band = 0; band < bands; ++band) {
        uint32_t band_top, band_rows;
        Band(band, band_top, band_rows);
        if (behind || (high >= float(band_top) && low < float(band_top + band_rows))) bins |= 1u << band;
      }
    }
    s.bins = Be(bins);
  }
}

namespace {

// gpu: the texture probe's content. Version `version` of each texture (the rewrites so far) is stored as the titles
// store the format: tiled; k_8 bytes in 8-in-32 order, 16-bit words (k_5_6_5, k_16_16, the DXT2_3 and DXN blocks) in
// 8-in-16 order, 8888 texels in 8-in-32. The blocks use only their end points (indices 0 and 1), so every decoder
// gives the same texels; the k_16_16 values sit 100 above a multiple of 257, away from an 8-bit target's rounding
// edges, their two bytes different; the cube faces are symmetric about their diagonal (s and t either way round).
uint32_t ProbeHash(uint32_t cell, uint32_t version, uint32_t x, uint32_t y) {
  return Hash(cell * 0x9E3779B1u + version * 7919u + x * 131u + y * 104729u + 17u);
}
uint32_t Expand5(uint32_t v) { return v << 3 | v >> 2; }
uint32_t Expand6(uint32_t v) { return v << 2 | v >> 4; }
uint32_t LoadBe32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// DXT2_3 block (bx, by) as host bytes: 4-bit alpha a texel, two k_5_6_5 end points (red high), 2-bit indices 0 or 1.
void ProbeDxt3Block(uint32_t version, uint32_t bx, uint32_t by, uint8_t out[16]) {
  uint64_t alpha = 0;
  uint32_t indices = 0;
  for (uint32_t i = 0; i < 16; ++i) {
    const uint32_t h = ProbeHash(kProbeDxt3, version, bx * 4 + i % 4, by * 4 + i / 4);
    alpha |= uint64_t(h & 15) << (4 * i);
    indices |= ((h >> 4) & 1) << (2 * i);
  }
  const uint32_t ends = ProbeHash(kProbeDxt3 + 100, version, bx, by);
  for (uint32_t b = 0; b < 8; ++b) out[b] = uint8_t(alpha >> (8 * b));
  for (uint32_t b = 0; b < 4; ++b) out[8 + b] = uint8_t(ends >> (8 * b)), out[12 + b] = uint8_t(indices >> (8 * b));
}

// DXN block (bx, by) as host bytes: red then green, each two end points and 3-bit indices 0 or 1.
void ProbeDxnBlock(uint32_t version, uint32_t bx, uint32_t by, uint8_t out[16]) {
  for (uint32_t half = 0; half < 2; ++half) {
    const uint32_t ends = ProbeHash(kProbeDxn + 100 + half, version, bx, by);
    uint64_t bits = 0;
    for (uint32_t i = 0; i < 16; ++i) {
      bits |= uint64_t((ProbeHash(kProbeDxn, version, bx * 4 + i % 4, by * 4 + i / 4) >> (8 * half)) & 1) << (3 * i);
    }
    out[8 * half] = uint8_t(ends), out[8 * half + 1] = uint8_t(ends >> 8);
    for (uint32_t b = 0; b < 6; ++b) out[8 * half + 2 + b] = uint8_t(bits >> (8 * b));
  }
}

// The depth pass's 4x4 rectangles of 16x16 texels: rectangle k at depth level / 255 (k permuted, away from rounding).
uint32_t ProbeDepthLevel(uint32_t k) { return 16 * ((k * 7 + 3) % 16) + 8; }

// The 8888 texel (x, y) of a cube face's or a 3D slice's cell: RGBA, red in the low byte.
uint32_t ProbeTexel8888(uint32_t cell, uint32_t version, uint32_t x, uint32_t y) {
  return cell < kProbe3D ? ProbeHash(cell, version, std::min(x, y), std::max(x, y)) : ProbeHash(cell, version, x, y);
}

// Probe texture `texture` (0-4 the 2D cells', kProbeTextureCube, kProbeTexture3D) of `version` at `base` (host pointer).
void WriteProbeTexture(uint8_t* base, uint32_t texture, uint32_t version) {
  constexpr uint32_t n = kGpuProbeSize;
  using gfx::vk::TiledOffset2D;
  for (uint32_t y = 0; y < n; ++y) {
    for (uint32_t x = 0; x < n; ++x) {
      const uint32_t h = ProbeHash(texture, version, x, y);
      if (texture == kProbe8) {
        base[uint32_t(TiledOffset2D(int32_t(x), int32_t(y), n, 0)) ^ 3] = uint8_t(h);
      } else if (texture == kProbe565) {
        StoreBe16(base + TiledOffset2D(int32_t(x), int32_t(y), n, 1), uint16_t(h));
      } else if (texture == kProbe1616) {
        uint8_t* at = base + TiledOffset2D(int32_t(x), int32_t(y), n, 2);
        StoreBe16(at, uint16_t((h & 255) % 255 * 257 + 100));
        StoreBe16(at + 2, uint16_t((h >> 8 & 255) % 255 * 257 + 100));
      } else if ((texture == kProbeDxt3 || texture == kProbeDxn) && x < n / 4 && y < n / 4) {
        uint8_t block[16];
        (texture == kProbeDxt3 ? ProbeDxt3Block : ProbeDxnBlock)(version, x, y, block);
        const uint32_t at = uint32_t(TiledOffset2D(int32_t(x), int32_t(y), n / 4, 4));
        for (uint32_t b = 0; b < 16; ++b) base[at + (b ^ 1)] = block[b];
      } else if (texture == kProbeTextureCube) {
        for (uint32_t face = 0; face < 6; ++face) {
          StoreBe32(base + face * kProbeFaceBytes + TiledOffset2D(int32_t(x), int32_t(y), n, 2),
                    ProbeTexel8888(kProbeCube + face, version, x, y));
        }
      } else if (texture == kProbeTexture3D) {
        for (uint32_t z = 0; z < kProbeSlices; ++z) {
          StoreBe32(base + gfx::vk::TiledOffset3D(int32_t(x), int32_t(y), int32_t(z), n, n, 2), ProbeTexel8888(kProbe3D + z, version, x, y));
        }
      }
    }
  }
}

// The version each probe texture has once frame `frame`'s Stream ran (Stream rewrites texture r % 7 at version
// r / 7 + 1 on frame r * period + 3).
void ProbeVersions(uint32_t frame, uint32_t versions[kProbeTextures]) {
  for (uint32_t t = 0; t < kProbeTextures; ++t) versions[t] = 0;
  for (uint32_t r = 0; r * kProbeRewritePeriod + 3 <= frame; ++r) versions[r % kProbeTextures] = r / kProbeTextures + 1;
}

// What cell `cell` shows at texel (x, y) as RGBA8 (red low), and how far each channel may be from it (5 and 6-bit
// components expand to 8 bits by replication or by rounding: 1).
uint32_t ProbeExpected(uint32_t cell, const uint32_t versions[kProbeTextures], uint32_t x, uint32_t y, uint32_t& tolerance) {
  tolerance = cell < kProbeCube ? 1 : 0;
  if (cell >= kProbe3D) return ProbeTexel8888(cell, versions[kProbeTexture3D], x, y);
  if (cell >= kProbeCube) return ProbeTexel8888(cell, versions[kProbeTextureCube], x, y);
  if (cell == kProbeDepth) return ProbeDepthLevel((y / 16) * 4 + x / 16) | 0xFFu << 24;
  const uint32_t h = ProbeHash(cell, versions[cell], x, y);
  if (cell == kProbe8) return (h & 255) | 0xFFu << 24;
  if (cell == kProbe565) {
    const uint32_t w = h & 0xFFFF;
    return Expand5(w & 31) | Expand6(w >> 5 & 63) << 8 | Expand5(w >> 11) << 16 | 0xFFu << 24;
  }
  if (cell == kProbe1616) return (h & 255) % 255 | ((h >> 8 & 255) % 255) << 8 | 0xFFu << 24;
  uint8_t block[16];
  const uint32_t i = (y % 4) * 4 + x % 4;
  if (cell == kProbeDxt3) {
    ProbeDxt3Block(versions[cell], x / 4, y / 4, block);
    const uint32_t alpha = (block[i / 2] >> (4 * (i & 1))) & 15;
    const uint32_t index = (block[12 + i / 4] >> (2 * (i % 4))) & 3;
    const uint32_t e = index ? (block[10] | block[11] << 8) : (block[8] | block[9] << 8);
    return Expand5(e >> 11) | Expand6(e >> 5 & 63) << 8 | Expand5(e & 31) << 16 | alpha * 17 << 24;
  }
  ProbeDxnBlock(versions[cell], x / 4, y / 4, block);
  auto index = [&](uint32_t half) {
    uint64_t bits = 0;
    for (uint32_t b = 0; b < 6; ++b) bits |= uint64_t(block[8 * half + 2 + b]) << (8 * b);
    return uint32_t(bits >> (3 * i)) & 7;
  };
  return block[index(0) ? 1 : 0] | uint32_t(block[index(1) ? 9 : 8]) << 8 | 0xFFu << 24;
}

// The probe's passes: the depth pass (the 16 rectangles of ProbeDepthLevel into a 64x64 k_24_8_FLOAT depth surface,
// resolved as a k_24_8_FLOAT texture), then each cell drawn texel for pixel from its texture, point-sampled, and
// resolved for City::CheckProbe.
// The probe quad onto pixels [x0, x1) x [y0, y1) of a w x h target, at `depth`. D3D pixel centres (PA_SU_VTX_CNTL
// pix_center 0) sit on whole window coordinates: the quad's edges half a pixel before them, as D3D titles draw 1:1,
// so no pixel centre, nor a resolution-scaled host pixel's, lies on a quad's edge or a texel's.
void ProbeRect(float x0, float y0, float x1, float y1, float w, float h, float depth, uint32_t out[kMatrixWords]) {
  x0 -= 0.5f, y0 -= 0.5f, x1 -= 0.5f, y1 -= 0.5f;
  Mat r;
  r.m[0][0] = (x1 - x0) / w * 2, r.m[0][3] = x0 / w * 2 - 1;
  r.m[1][1] = (y0 - y1) / h * 2, r.m[1][3] = 1 - y0 / h * 2;
  r.m[2][3] = depth, r.m[3][3] = 1;
  r.Store(out);
}

void ProbePass(Pm4& s, const CityMemory& m, const std::vector<uint32_t>& ps_constant, const std::vector<uint32_t> (&ps_probe)[3]) {
  const uint32_t tex = m.gpu_textures, g = m.gpu_geometry;
  auto rect = ProbeRect;
  auto quad = [&] { s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (g + kProbeQuadVertices) | 3, 2u | (4 * kVertexFloats) << 2}); };
  uint32_t matrix[kMatrixWords];
  PassState(s, kGpuProbeSize, kGpuProbeSize, kProbeDepthPassColorTile, kProbeDepthPassDepthTile | 1u << 16, true);
  s.Reg(0x2104, 0);
  s.Reg(0x2200, 1u << 1 | 1u << 2 | 7u << 4);  // z always, written
  quad();
  s.Shader(1, ps_constant);
  for (uint32_t k = 0; k < 16; ++k) {
    const float x0 = float(16 * (k % 4)), y0 = float(16 * (k / 4));
    rect(x0, y0, x0 + 16, y0 + 16, float(kGpuProbeSize), float(kGpuProbeSize), float(ProbeDepthLevel(k)) / 255.0f, matrix);
    Draw(s, matrix, 0, g + kProbeQuadIndices, 6);
  }
  // Depth (RB_COPY_CONTROL source 4) to a tiled k_24_8_FLOAT texture.
  s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (g + kProbeRects) | 3, 2u | 6u << 2});
  s.Put({Type0(0x2318, 4), 4u, tex + kProbeDepthOffset, kGpuProbeSize | kGpuProbeSize << 16, 2u | 23u << 7});
  s.Reg(0x2208, 6);
  s.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 8});
  s.Reg(0x2208, 4);

  PassState(s, kGpuProbeWidth, kGpuProbeHeight, kProbeColorTile, kProbeDepthPassDepthTile, false);
  quad();
  auto sw = [](uint32_t x, uint32_t y, uint32_t z, uint32_t w) { return x | y << 3 | z << 6 | w << 9; };
  const uint32_t r001 = sw(0, 4, 4, 5), rgb1 = sw(0, 1, 2, 5), rg01 = sw(0, 1, 4, 5), rgba = sw(0, 1, 2, 3);
  const uint32_t size2d = (kGpuProbeSize - 1) | (kGpuProbeSize - 1) << 13;
  uint32_t shader = UINT32_MAX;
  for (uint32_t cell = 0; cell < kGpuProbeCells; ++cell) {
    // format, endian (1 8-in-16, 2 8-in-32), address, size, swizzle, dimension (1 2D, 2 3D, 3 cube), c1.
    uint32_t format = 6, endian = 2, address = tex + kProbeOffset[kProbeTextureCube], size = size2d, swizzle = rgba, dimension = 3;
    float c1[3] = {1, 1, float(cell - kProbeCube)};
    if (cell < kProbeCube) {
      static constexpr uint32_t kFormat[6] = {2, 4, 25, 19, 49, 23}, kEndian[6] = {2, 1, 1, 1, 1, 2};
      format = kFormat[cell], endian = kEndian[cell], dimension = 1;
      address = tex + (cell == kProbeDepth ? kProbeDepthOffset : kProbeOffset[cell]);
      swizzle = cell == kProbe565 ? rgb1 : cell == kProbe1616 || cell == kProbeDxn ? rg01 : cell == kProbeDxt3 ? rgba : r001;
      c1[0] = c1[1] = c1[2] = 0;
    } else if (cell >= kProbe3D) {
      address = tex + kProbeOffset[kProbeTexture3D], dimension = 2;
      size = (kGpuProbeSize - 1) | (kGpuProbeSize - 1) << 11 | (kProbeSlices - 1) << 22;
      c1[0] = c1[1] = 0, c1[2] = (float(cell - kProbe3D) + 0.5f) / float(kProbeSlices);
    }
    s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 16 | (kGpuProbeSize / 32) << 22 | 1u << 31,
           format | endian << 6 | address, size, swizzle << 1, 0, dimension << 9});
    const uint32_t wanted = dimension == 1 ? 0 : dimension == 3 ? 1 : 2;
    if (wanted != shader) s.Shader(1, ps_probe[wanted]), shader = wanted;
    s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1028, Bits(c1[0]), Bits(c1[1]), Bits(c1[2]), Bits(0)});
    const float x0 = float(kGpuProbeSize * (cell % 8)), y0 = float(kGpuProbeSize * (cell / 8));
    rect(x0, y0, x0 + kGpuProbeSize, y0 + kGpuProbeSize, float(kGpuProbeWidth), float(kGpuProbeHeight), 0, matrix);
    Draw(s, matrix, 0x0000FFFF, g + kProbeQuadIndices, 6, false, 1.0f, 0.0f);  // c0 (1, 1, 0, 0)
  }
  Resolve(s, g + kProbeRects + 32, tex + kProbeResolveOffset, kGpuProbeWidth, kGpuProbeHeight, false, 0, false);
}

// The render-target probe's values, by frame (`version`), rectangle (16 of 16x16 pixels in a 64x64 target) and channel.
uint32_t RtByte(uint32_t version, uint32_t k, uint32_t c) { return Hash(version * 977 + k * 4 + c + 0x51) & 255; }
uint32_t RtTen(uint32_t version, uint32_t k, uint32_t c) { return Hash(version * 977 + k * 4 + c + 0x77) & (c == 3 ? 3 : 1023); }
// A half float with an exponent of 1-30 (no denormal, infinity or NaN): exact as a float, and back.
uint16_t RtHalf(uint32_t version, uint32_t k, uint32_t c) {
  const uint32_t h = Hash(version * 977 + k * 4 + c + 0x99);
  return uint16_t((h & 0x83FF) | (1 + ((h >> 10) & 0x1F) % 30) << 10);
}
float HalfToFloat(uint16_t h) {
  const float magnitude = std::ldexp(float((h & 0x3FF) | 0x400), int((h >> 10) & 0x1F) - 25);
  return h & 0x8000 ? -magnitude : magnitude;
}
float RtDepth(uint32_t k) { return float(k + 1) / 17.0f; }
uint32_t RtRect(uint32_t x, uint32_t y) { return (y / 16) * 4 + x / 16; }

void RtResolve(Pm4& s, uint32_t rect, uint32_t source, uint32_t dest, uint32_t dest_info) {
  s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
  s.Put({Type0(0x2318, 4), source, dest, kGpuProbeSize | kGpuProbeSize << 16, dest_info});
  s.Reg(0x2208, 6);
  s.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 8});
  s.Reg(0x2208, 4);
}

void RtPass(Pm4& s, const CityMemory& m, uint32_t version, const std::vector<uint32_t>& ps_constant,
            const std::vector<uint32_t>& ps_fetch, const std::vector<uint32_t>& ps_mrt) {
  const uint32_t tex = m.gpu_textures, g = m.gpu_geometry, rect64 = g + kProbeRects;
  const float size = float(kGpuProbeSize);
  uint32_t matrix[kMatrixWords];
  auto quad = [&] { s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (g + kProbeQuadVertices) | 3, 2u | (4 * kVertexFloats) << 2}); };
  // Four targets: RB_COLOR_INFO and RB_COLOR1-3_INFO (format << 16 | tile), a write mask nibble each.
  PassState(s, kGpuProbeSize, kGpuProbeSize, kRtTile8888, kRtTileScratch, false);
  s.Put({Type0(0x2003, 3), 2u << 16 | kRtTile1010102, 7u << 16 | kRtTileHalf4, 14u << 16 | kRtTileFloat});
  s.Reg(0x2104, 0xFFFF);
  quad();
  s.Shader(1, ps_mrt);
  for (uint32_t k = 0; k < 16; ++k) {
    // c4: k_8_8_8_8, c5: k_2_10_10_10, c6: k_16_16_16_16_FLOAT, c7: k_32_FLOAT (red).
    float c[16];
    for (uint32_t i = 0; i < 4; ++i) {
      c[i] = float(RtByte(version, k, i)) / 255.0f;
      c[4 + i] = float(RtTen(version, k, i)) / (i == 3 ? 3.0f : 1023.0f);
      c[8 + i] = HalfToFloat(RtHalf(version, k, i));
      c[12 + i] = i == 0 ? HalfToFloat(RtHalf(version, k, 4)) : 0.0f;
    }
    s.Put({Type3(pm4::SET_CONSTANT, 17), 0u << 16 | 1040});
    for (float v : c) s.Put({Bits(v)});
    const float x0 = float(16 * (k % 4)), y0 = float(16 * (k / 4));
    ProbeRect(x0, y0, x0 + 16, y0 + 16, size, size, 0, matrix);
    Draw(s, matrix, 0, g + kProbeQuadIndices, 6);
  }
  s.Reg(0x2104, 0xF);
  // Each target resolved (RB_COPY_CONTROL copy_src_select): endian 8-in-32 for 32 bpp, 8-in-16 for the halves.
  RtResolve(s, rect64, 0, tex + kRtOffset8888, 2u | 6u << 7);
  RtResolve(s, rect64, 1, tex + kRtOffset1010102, 2u | 7u << 7);
  RtResolve(s, rect64, 2, tex + kRtOffsetHalf4, 1u | 32u << 7);
  RtResolve(s, rect64, 3, tex + kRtOffsetFloat, 2u | 36u << 7);
  s.Put({Type0(0x2003, 3), 0u, 0u, 0u});
  // The k_32_FLOAT resolve fetched as a texture (point, x001), into a k_16_16_16_16_FLOAT target, resolved.
  PassState(s, kGpuProbeSize, kGpuProbeSize, 7u << 16 | kRtTileFetch, kRtTileScratch, false);
  quad();
  s.Shader(1, ps_fetch);
  s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 16 | (kGpuProbeSize / 32) << 22 | 1u << 31,
         36u | 2u << 6 | (tex + kRtOffsetFloat), (kGpuProbeSize - 1) | (kGpuProbeSize - 1) << 13, (0u | 4u << 3 | 4u << 6 | 5u << 9) << 1,
         0, 1u << 9});
  s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1028, Bits(0), Bits(0), Bits(0), Bits(0)});
  ProbeRect(0, 0, size, size, size, size, 0, matrix);
  Draw(s, matrix, 0x0000FFFF, g + kProbeQuadIndices, 6, false, 1.0f, 0.0f);  // c0 (1, 1, 0, 0)
  RtResolve(s, rect64, 0, tex + kRtOffsetFetch, 1u | 32u << 7);
  // A D24S8 surface drawn (16 depths, no colour), then its EDRAM read as a k_8_8_8_8 target's and resolved.
  PassState(s, kGpuProbeSize, kGpuProbeSize, kRtTileScratch, kRtTileDepth, true);
  s.Reg(0x2200, 1u << 1 | 1u << 2 | 7u << 4);  // z always, written
  s.Reg(0x2104, 0);
  quad();
  s.Shader(1, ps_constant);
  for (uint32_t k = 0; k < 16; ++k) {
    const float x0 = float(16 * (k % 4)), y0 = float(16 * (k / 4));
    ProbeRect(x0, y0, x0 + 16, y0 + 16, size, size, RtDepth(k), matrix);
    Draw(s, matrix, 0, g + kProbeQuadIndices, 6);
  }
  s.Reg(0x2104, 0xF);
  s.Reg(0x2001, kRtTileDepth);
  RtResolve(s, rect64, 0, tex + kRtOffsetDepth, 2u | 6u << 7);
}

}  // namespace

uint32_t City::CheckProbe(const CityMemory& m, uint32_t last_frame, uint32_t wrong[kGpuProbeCells]) const {
  uint32_t versions[kProbeTextures], total = 0;
  ProbeVersions(last_frame, versions);
  const uint8_t* resolved = m.physical + m.gpu_textures + kProbeResolveOffset;
  for (uint32_t cell = 0; cell < kGpuProbeCells; ++cell) {
    wrong[cell] = 0;
    const uint32_t cx = kGpuProbeSize * (cell % 8), cy = kGpuProbeSize * (cell / 8);
    for (uint32_t y = 0; y < kGpuProbeSize; ++y) {
      for (uint32_t x = 0; x < kGpuProbeSize; ++x) {
        uint32_t tolerance;
        const uint32_t expected = ProbeExpected(cell, versions, x, y, tolerance);
        const uint32_t got = LoadBe32(resolved + gfx::vk::TiledOffset2D(int32_t(cx + x), int32_t(cy + y), kGpuProbeWidth, 2));
        for (uint32_t c = 0; c < 4; ++c) {
          if (uint32_t(std::abs(int((got >> (8 * c)) & 255) - int((expected >> (8 * c)) & 255))) > tolerance) {
            ++wrong[cell];
            break;
          }
        }
      }
    }
    total += wrong[cell];
  }
  return total;
}

uint32_t City::CheckRt(const CityMemory& m, uint32_t last_frame, uint32_t wrong[kGpuRtCells]) const {
  const uint8_t* base = m.physical + m.gpu_textures;
  uint32_t total = 0;
  for (uint32_t cell = 0; cell < kGpuRtCells; ++cell) {
    wrong[cell] = 0;
    for (uint32_t y = 0; y < kGpuProbeSize; ++y) {
      for (uint32_t x = 0; x < kGpuProbeSize; ++x) {
        const uint32_t k = RtRect(x, y);
        const int32_t t32 = gfx::vk::TiledOffset2D(int32_t(x), int32_t(y), kGpuProbeSize, 2);
        const int32_t t64 = gfx::vk::TiledOffset2D(int32_t(x), int32_t(y), kGpuProbeSize, 3);
        bool right = true;
        if (cell == 0) {
          uint32_t want = 0;
          for (uint32_t c = 0; c < 4; ++c) want |= RtByte(last_frame, k, c) << (8 * c);
          right = LoadBe32(base + kRtOffset8888 + t32) == want;
        } else if (cell == 1) {
          const uint32_t want = RtTen(last_frame, k, 0) | RtTen(last_frame, k, 1) << 10 | RtTen(last_frame, k, 2) << 20 |
                                RtTen(last_frame, k, 3) << 30;
          right = LoadBe32(base + kRtOffset1010102 + t32) == want;
        } else if (cell == 2 || cell == 3) {
          const uint8_t* p = base + (cell == 2 ? kRtOffsetHalf4 : kRtOffsetFetch) + t64;
          for (uint32_t c = 0; c < 4; ++c) {
            const uint16_t want = cell == 2 ? RtHalf(last_frame, k, c) : c == 0 ? RtHalf(last_frame, k, 4) : c == 3 ? 0x3C00 : 0;
            right = right && uint16_t(p[2 * c] << 8 | p[2 * c + 1]) == want;
          }
        } else {
          // The EDRAM word: 24-bit depth << 8 | stencil (never written), within one unit of the depth. A depth tile
          // holds its 40-sample halves swapped against a colour tile: colour column x is depth column x + 40 or
          // x - 40 (columns 24-39 pair with samples past the 64-wide surface: their own column).
          const uint32_t half = x < 24 ? x + 40 : x >= 40 ? x - 40 : x;
          const uint32_t got = LoadBe32(base + kRtOffsetDepth + t32) >> 8;
          const uint32_t want = uint32_t(std::lround(double(RtDepth(RtRect(half, y))) * 16777215.0));
          right = (got > want ? got - want : want - got) <= 1;
        }
        wrong[cell] += !right;
      }
    }
    total += wrong[cell];
  }
  return total;
}

void City::TextureContent(uint32_t texture, uint32_t seed, uint8_t* out) { WriteTexture(out, 0, texture, seed); }

void City::Stream(uint32_t frame, const CityMemory& m, std::vector<uint32_t>& written) const {
  const uint32_t dynamic = 12 + frame % 4;
  WriteTexture(m.physical, m.textures[dynamic], dynamic, dynamic * 1013 + 7 + frame);
  written.push_back(m.textures[dynamic]);
  written.push_back(m.textures[dynamic] + TextureBytes(dynamic));
  if (frame % 60 == 30) {
    const uint32_t compressed = (frame / 60) % 8;
    WriteTexture(m.physical, m.textures[compressed], compressed, compressed * 1013 + 7 + frame);
    written.push_back(m.textures[compressed]);
    written.push_back(m.textures[compressed] + TextureBytes(compressed));
  }
  if (options_.gpu && frame % kProbeRewritePeriod == 3) {
    const uint32_t rewrite = frame / kProbeRewritePeriod, texture = rewrite % kProbeTextures;
    WriteProbeTexture(m.physical + m.gpu_textures + kProbeOffset[texture], texture, rewrite / kProbeTextures + 1);
    written.push_back(m.gpu_textures + kProbeOffset[texture]);
    written.push_back(m.gpu_textures + kProbeOffset[texture] + kProbeBytes[texture]);
  }
}

// A band of the main pass at MSAA (predicated tiling): the surface at its sample count, colour from tile 0 and depth
// after it, the window offset moving the band's rows to the top of EDRAM (vertices and scissor), the window scissor
// over the band's rows.
void TiledPassState(Pm4& s, uint32_t width, uint32_t height, uint32_t top, uint32_t rows, uint32_t msaa, uint32_t samples) {
  const uint32_t depth_tile = ((rows + 15) & ~15u) * samples * width * 4 / 5120;
  s.Put({Type0(0x2000, 3), width | msaa << 16, 0, depth_tile});  // RB_SURFACE_INFO, RB_COLOR_INFO, RB_DEPTH_INFO
  s.Reg(0x2208, 4);
  s.Put({Type0(0x2100, 4), 0xFFFFFF, 0, 0, 0});
  s.Reg(0x2206, 0x3F | 1u << 10);
  s.Put({Type0(0x210F, 6), Bits(width / 2.0f), Bits(width / 2.0f), Bits(-float(height) / 2.0f), Bits(height / 2.0f),
         Bits(1), Bits(0)});
  s.Put({Type0(0x200E, 2), 0, height << 16 | width});
  // PA_SC_WINDOW_OFFSET (y: -top), the window scissor over the band (moved by the offset).
  s.Put({Type0(0x2080, 3), (uint32_t(-int32_t(top)) & 0x7FFF) << 16, top << 16, (top + rows) << 16 | width});
  s.Put({Type0(0x2200, 2), 1u << 1 | 1u << 2 | 3u << 4, 0x00010001});
  s.Put({Type0(0x2209, 3), 0x00010001, 0x00010001, 0x00010001});
  s.Reg(0x2104, 0xF);
  s.Reg(0x2205, 1u << 16);  // PA_SU_SC_MODE_CNTL: the window offset moves vertices
}

void City::HdrSize(uint32_t& width, uint32_t& height) const {
  width = options_.hdr == 2 ? 960 : options_.width;
  height = options_.hdr == 2 ? 544 : options_.height;
}

void City::BloomSize(uint32_t level, uint32_t& width, uint32_t& height, uint32_t& pitch) {
  width = 640 >> level, height = 360 >> level;
  pitch = (width + 31) & ~31u;
}

uint32_t City::HdrSceneBytes() const {
  uint32_t w, h;
  HdrSize(w, h);
  return w * ((h + 31) & ~31u) * 8;
}

uint32_t City::BloomBytes(uint32_t level) {
  uint32_t w, h, pitch;
  BloomSize(level, w, h, pitch);
  return pitch * ((h + 31) & ~31u) * 8;
}

uint32_t City::MaxFrameDwords() const {
  const uint32_t one_pass = (2 * options_.objects + 8) * 40 + 8192 + (options_.hdr ? 2048 : 0) + (options_.gpu ? 6144 : 0);
  return Bands() > 1 ? one_pass + (options_.objects + 8) * 48 * Bands() : one_pass;
}

uint32_t City::Bands() const {
  if (band_rows_) return (options_.height + band_rows_ - 1) / band_rows_;
  return options_.samples == 4 ? 3 : options_.samples == 2 ? 2 : 1;
}

bool City::Fits(const CityOptions& options) {
  if (options.width == 1280 && options.height == 720) return true;
  const bool plain = options.samples == 1 && !options.hdr && !options.records && !options.memexport && !options.exports &&
                     !options.exports_stream && !options.gpu;
  return plain && options.width % 160 == 0 && options.height % 8 == 0 && options.width >= 640 && options.width <= 2560 &&
         options.height >= 360 && options.height <= 1440;
}

uint32_t City::FrontBytes() const {
  const uint32_t rows = Bands() > 1 ? (options_.height + 31) & ~31u : options_.height;
  return options_.width * rows * 4;
}

void City::Band(uint32_t k, uint32_t& top, uint32_t& rows) const {
  const uint32_t height = options_.height;
  if (band_rows_) top = band_rows_ * k, rows = std::min(band_rows_, height - top);
  else if (options_.samples == 4) top = 256 * k, rows = k < 2 ? 256 : height - 512;
  else if (options_.samples == 2) top = 384 * k, rows = k == 0 ? 384 : height - 384;
  else top = 0, rows = height;
}

uint32_t City::QueryBlock(const CityMemory& m, uint32_t frame, uint32_t band, uint32_t group, bool end) {
  return m.queries + ((((frame & 1) * kMaxBands + band) * kQueryGroups + group) * 2 + (end ? 1 : 0)) * kQueryBlockBytes;
}

QueryResults City::ReadQueries(const CityMemory& m, uint32_t frame) const {
  QueryResults r;
  for (uint32_t band = 0; band < Bands(); ++band) {
    for (uint32_t group = 0; group < kQueryGroups; ++group) {
      uint32_t zpass;
      std::memcpy(&zpass, m.physical + QueryBlock(m, frame, band, group, true) + 16, 4);  // ZPass_A, host order
      if (zpass == std::byteswap(0xFFFFFEEDu)) continue;  // D3D's marker: not written yet
      ++r.answered;
      r.samples += zpass;
    }
  }
  return r;
}

uint32_t City::WriteFrame(uint32_t frame, const CityMemory& m, const ObjectSlot* slots, uint8_t* out) const {
  Pm4 s{out};
  s.records = options_.records;
  if (options_.gpu) {
    // As the titles start a frame: the state invalidated, every bin selected and kept (the LO/HI halves), the colour
    // mask read-modified-written as it is.
    s.blob = m.physical + m.shader_blob, s.blob_address = m.shader_blob;
    // Every shader the frame loads at the same place each frame, whatever order the frame first uses them in: the
    // blob is never rewritten under a frame the GPU is still loading from.
    for (const std::vector<uint32_t>* shader : {&vs_, &ps_tint_, &ps_plain_, &ps_constant_}) s.Place(*shader);
    for (const std::vector<uint32_t>& shader : vs_gpu_) s.Place(shader);
    for (const std::vector<uint32_t>& shader : ps_probe_) s.Place(shader);
    s.Place(ps_mrt_);
    s.Put({Type3(pm4::INVALIDATE_STATE, 1), 0});
    s.Put({Type3(pm4::SET_BIN_SELECT_LO, 1), 0xFFFFFFFF});
    s.Put({Type3(pm4::SET_BIN_SELECT_HI, 1), 0xFFFFFFFF});
    s.Put({Type3(pm4::SET_BIN_MASK_LO, 1), 0xFFFFFFFF});
    s.Put({Type3(pm4::SET_BIN_MASK_HI, 1), 0xFFFFFFFF});
    s.Put({Type3(pm4::REG_RMW, 3), 0x2104, 0xFFFFFFFF, 0});
  }
  const uint32_t box_indices = m.geometry + kIndexOffset + 2 * kBoxIndexFirst;
  auto vertices = [&] { s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, m.geometry | 3, 2u | (32 * kVertexFloats) << 2}); };
  // The minimap: the first objects seen from above into a 256x256 target, resolved to a texture.
  PassState(s, kMinimapSize, kMinimapSize, band_rows_ ? kBandEnd : kMinimapTile, kMainDepthTile, false);
  s.Shader(0, vs_);
  s.Shader(1, ps_tint_);
  vertices();
  const uint32_t stride = std::max(1u, options_.objects / kMinimapObjects);
  for (uint32_t texture = 0; texture < kTextureCount; ++texture) {
    bool bound = false;
    for (uint32_t i = 0; i < options_.objects; i += stride) {
      if (Be(slots[i].texture) != texture) continue;
      if (!bound) TextureFetch(s, m.textures[texture], KindOf(texture), kTextureSize, false, true, true), bound = true;
      Draw(s, slots[i].minimap, Be(slots[i].tint), box_indices, kBoxIndices);
    }
  }
  Resolve(s, m.rects + 32, m.minimap, kMinimapSize, kMinimapSize, false, 0xFF402010);
  if (options_.gpu) ProbePass(s, m, ps_constant_, ps_probe_), RtPass(s, m, frame, ps_constant_, ps_probe_[0], ps_mrt_);
  // The main view: ground, buildings by texture, the billboard showing the minimap; resolved to the front buffer.
  const uint32_t width = options_.width, height = options_.height;
  if (Bands() > 1) {
    // The main pass is larger than EDRAM (MSAA, or 1920x1080): predicated tiling, as the XDK splits it. Each band
    // selects its bin, clears its rows (a full-screen rectangle at the far plane), draws every object predicated by the bins its box
    // reaches, counts each texture's buildings in an occlusion query, and resolves its depth and its colour to the
    // band's rows of the depth buffer and the front buffer. Without MSAA: neither queries nor the depth's resolve, as
    // the frame in one pass has none, and the sky's colour is that frame's.
    const bool sampled = options_.samples > 1;
    const uint32_t msaa = options_.samples == 4 ? 2 : sampled ? 1 : 0, bands = Bands(), all_bins = (1u << bands) - 1;
    const float extent = grid_ * kSpacing, angle = float(frame) * 0.003f, radius = extent * 0.55f;
    const float eye[3] = {std::cos(angle) * radius, 60.0f + 30.0f * std::sin(angle * 2.3f), std::sin(angle) * radius};
    const float at[3] = {0, 10, 0};
    const Mat vp = Perspective(1.0f, float(width) / float(height), 1.0f, 4.0f * extent) * LookAt(eye, at);
    uint32_t ground[kMatrixWords], board[kMatrixWords], clear[kMatrixWords];
    (vp * World(0, 0, 0, extent * 1.5f, 1, extent * 1.5f)).Store(ground);
    (vp * World(0, 70, 0, 80, 80, 1)).Store(board);
    Mat screen;  // the billboard quad over the whole screen at the far plane: clip (2x, 2y - 1, w, w)
    screen.m[0][0] = 2, screen.m[1][1] = 2, screen.m[1][3] = -1, screen.m[2][3] = 1, screen.m[3][3] = 1;
    screen.Store(clear);
    const uint32_t ground_indices = m.geometry + kIndexOffset + 2 * kGroundIndexFirst;
    const uint32_t board_indices = m.geometry + kIndexOffset + 2 * kBillboardIndexFirst;
    for (uint32_t band = 0; sampled && band < bands; ++band) {
      for (uint32_t group = 0; group < kQueryGroups; ++group) {
        std::memset(m.physical + QueryBlock(m, frame, band, group, false), 0, kQueryBlockBytes);
        for (uint32_t word = 8; word < 24; word += 4) StoreBe32(m.physical + QueryBlock(m, frame, band, group, true) + word, 0xFFFFFEED);
      }
    }
    for (uint32_t band = 0; band < bands; ++band) {
      uint32_t top, rows;
      Band(band, top, rows);
      s.Put({Type3(pm4::SET_BIN_SELECT, 2), 0, 1u << band});
      TiledPassState(s, width, height, top, rows, msaa, options_.samples);
      vertices();
      s.Put({Type3(pm4::SET_BIN_MASK, 2), 0, all_bins});
      s.Shader(1, ps_constant_);
      s.Reg(0x2200, 1u << 1 | 1u << 2 | 7u << 4);  // z test ALWAYS, z write
      Draw(s, clear, sampled ? 0xFF507A9A : 0xFF9A7A50, board_indices, kQuadIndices, true);
      s.Reg(0x2200, 1u << 1 | 1u << 2 | 3u << 4);
      s.Shader(1, ps_plain_);
      TextureFetch(s, m.textures[0], KindOf(0), kTextureSize, false, true, true);
      Draw(s, ground, 0xFFFFFFFF, ground_indices, kQuadIndices, true);
      TextureFetch(s, m.minimap, TextureKind::k8888, kMinimapSize, true, !options_.read_resolves);
      Draw(s, board, 0xFFFFFFFF, board_indices, kQuadIndices, true);
      s.Shader(1, ps_tint_);
      for (uint32_t texture = 0; texture < kTextureCount; ++texture) {
        if (sampled) {
          s.Reg(0x2325, QueryBlock(m, frame, band, texture, false));  // RB_SAMPLE_COUNT_ADDR: the query's begin block
          s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        }
        bool bound = false;
        for (uint32_t i = 0; i < options_.objects; ++i) {
          if (!slots[i].visible || Be(slots[i].texture) != texture) continue;
          if (!bound) TextureFetch(s, m.textures[texture], KindOf(texture), kTextureSize, false, true, true), bound = true;
          s.Put({Type3(pm4::SET_BIN_MASK, 2), 0, Be(slots[i].bins)});
          Draw(s, slots[i].main, Be(slots[i].tint), box_indices, kBoxIndices, true);
        }
        if (sampled) {
          s.Reg(0x2325, QueryBlock(m, frame, band, texture, true));  // its end block
          s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        }
      }
      const uint32_t rect = m.rects + kRectBytes + 32 * band;
      // Depth (RB_COPY_CONTROL source 4, sample 0) to k_24_8, then colour with its samples averaged as D3D resolves
      // a multisampled target; neither clears (the next band clears its rows).
      if (sampled) {
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        s.Put({Type0(0x2318, 4), 4u, m.depth + top * width * 4, width | rows << 16, 2u | 22u << 7});
        s.Reg(0x2208, 6);
        s.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 8});
        s.Reg(0x2208, 4);
      }
      Resolve(s, rect, m.front + top * width * 4, width, rows, false, 0, false, msaa == 2 ? 6u : msaa == 1 ? 4u : 0u);
    }
    s.Put({Type3(pm4::SET_BIN_SELECT, 2), 0xFFFFFFFF, 0xFFFFFFFF});
    s.Put({Type3(pm4::SET_BIN_MASK, 2), 0xFFFFFFFF, 0xFFFFFFFF});
    s.Reg(0x2205, 0);
    s.Put({Type0(0x2080, 1), 0});
    return s.n;
  }
  uint32_t hdr_width = width, hdr_height = height;
  if (options_.hdr) {
    // The HDR pass: k_16_16_16_16 or k_2_10_10_10_FLOAT colour, its depth after it.
    HdrSize(hdr_width, hdr_height);
    const uint32_t depth_tile = hdr_width * hdr_height * (options_.hdr == 2 ? 8 : 4) / 5120;
    PassState(s, hdr_width, hdr_height, (options_.hdr == 2 ? 5u : 3u) << 16 | kMainColorTile, depth_tile, true);
  } else {
    PassState(s, width, height, kMainColorTile, kMainDepthTile, true);
  }
  vertices();
  uint32_t ground[kMatrixWords];
  const uint32_t ground_indices = m.geometry + kIndexOffset + 2 * kGroundIndexFirst;
  {
    const float extent = grid_ * kSpacing, angle = float(frame) * 0.003f, radius = extent * 0.55f;
    const float eye[3] = {std::cos(angle) * radius, 60.0f + 30.0f * std::sin(angle * 2.3f), std::sin(angle) * radius};
    const float at[3] = {0, 10, 0};
    const Mat vp = Perspective(1.0f, float(width) / float(height), 1.0f, 4.0f * extent) * LookAt(eye, at);
    uint32_t board[kMatrixWords];
    (vp * World(0, 0, 0, extent * 1.5f, 1, extent * 1.5f)).Store(ground);
    (vp * World(0, 70, 0, 80, 80, 1)).Store(board);
    s.Shader(1, ps_plain_);
    TextureFetch(s, m.textures[0], KindOf(0), kTextureSize, false, true, true);
    Draw(s, ground, 0xFFFFFFFF, ground_indices, kQuadIndices);
    if (options_.gpu) {
      // From the billboard on, what passes the depth test writes stencil 1 (always, replace on z pass).
      s.Reg(0x210D, 1u | 0xFFu << 8 | 0xFFu << 16);  // RB_STENCILREFMASK: ref 1, mask, write mask
      s.Reg(0x2200, 1u | 1u << 1 | 1u << 2 | 3u << 4 | 7u << 8 | 2u << 14);
    }
    TextureFetch(s, m.minimap, TextureKind::k8888, kMinimapSize, true, !options_.read_resolves);
    Draw(s, board, 0xFFFFFFFF, m.geometry + kIndexOffset + 2 * kBillboardIndexFirst, kQuadIndices);
  }
  s.Shader(1, ps_tint_);
  uint32_t gpu_variant = UINT32_MAX;
  for (uint32_t texture = 0; texture < kTextureCount; ++texture) {
    bool bound = false;
    for (uint32_t i = 0; i < options_.objects; ++i) {
      if (!slots[i].visible || Be(slots[i].texture) != texture) continue;
      if (!bound) TextureFetch(s, m.textures[texture], KindOf(texture), kTextureSize, false, true, true), bound = true;
      if (options_.gpu) {
        // The box in variant i % 5, its shader, vertices and reset state set when the variant changes: 0 a triangle
        // strip of v1-layout vertices with primitive reset between faces, 1-3 triangle lists of the titles' vertex
        // formats, 4 a quad list.
        const uint32_t variant = i % kGpuBoxVariants;
        if (variant != gpu_variant) {
          if (gpu_variant == 0) s.Reg(0x2205, kGpuCull);
          s.Shader(0, vs_gpu_[variant]);
          const uint32_t base = m.gpu_geometry + kGpuVertices[variant];
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, base | 3, 2u | ((kBoxVertices + 1) * kGpuStride[variant]) << 2});
          if (variant == 0) {
            s.Reg(0x2103, kGpuStripReset);  // VGT_MULTI_PRIM_IB_RESET_INDX
            s.Reg(0x2205, kGpuCull | 1u << 21);  // PA_SU_SC_MODE_CNTL: back faces culled, multi_prim_ib_ena
          }
          if (gpu_variant == UINT32_MAX && variant != 0) s.Reg(0x2205, kGpuCull);
          gpu_variant = variant;
        }
        const uint32_t matrix = m.slots[frame & 1] + i * uint32_t(sizeof(ObjectSlot)) + uint32_t(offsetof(ObjectSlot, main));
        if (variant == 0) {
          DrawLoaded(s, matrix, Be(slots[i].tint), m.gpu_geometry + kGpuStripIndices, kGpuStripCount, kTriangleStrip);
        } else if (variant == 4) {
          DrawLoaded(s, matrix, Be(slots[i].tint), m.gpu_geometry + kGpuQuadIndices, kBoxVertices, kQuadList);
        } else {
          DrawLoaded(s, matrix, Be(slots[i].tint), box_indices, kBoxIndices);
        }
      } else {
        Draw(s, slots[i].main, Be(slots[i].tint), box_indices, kBoxIndices, false, options_.hdr ? kHdrGain : 1.0f);
      }
    }
  }
  if (gpu_variant != UINT32_MAX) {
    s.Reg(0x2205, 0);
    s.Shader(0, vs_);
    vertices();
  }
  if (options_.gpu) {
    // Three draws the state hides, each painting over the picture if its state is lost: the ground again where the
    // stencil is still 0 (depth always, no depth write: it covers the boxes and the billboard only if their stencil 1
    // is missing); the ground in red, offset toward the viewer, under greater-equal (it passes only without the
    // offset or with another test); a full-screen quad of alpha 0.25 under an alpha test greater than 0.5.
    s.Reg(0x210D, 0u | 0xFFu << 8);
    s.Reg(0x2200, 1u | 1u << 1 | 7u << 4 | 2u << 8);
    s.Shader(1, ps_plain_);
    TextureFetch(s, m.textures[0], KindOf(0), kTextureSize, false, true, true);
    Draw(s, ground, 0xFFFFFFFF, ground_indices, kQuadIndices);
    s.Reg(0x2200, 1u << 1 | 6u << 4);
    s.Put({Type0(0x2380, 4), Bits(kGpuOffsetScale), Bits(kGpuOffset), Bits(kGpuOffsetScale), Bits(kGpuOffset)});
    s.Reg(0x2205, 1u << 11 | 1u << 12);  // PA_SU_SC_MODE_CNTL: polygon offset, front and back
    s.Shader(1, ps_constant_);
    Draw(s, ground, 0xFF0000FF, ground_indices, kQuadIndices);
    s.Reg(0x2205, 0);
    Mat screen;  // clip (2x, 2y - 1, w, w): the billboard quad over the whole screen
    screen.m[0][0] = 2, screen.m[1][1] = 2, screen.m[1][3] = -1, screen.m[2][3] = 1, screen.m[3][3] = 1;
    uint32_t cover[kMatrixWords];
    screen.Store(cover);
    s.Reg(0x2200, 1u << 1 | 7u << 4);
    s.Reg(0x210E, Bits(0.5f));                 // RB_ALPHA_REF
    s.Reg(0x2202, 4u | 1u << 3);               // RB_COLORCONTROL: alpha test, greater
    Draw(s, cover, 0xFFFF00FF, m.geometry + kIndexOffset + 2 * kBillboardIndexFirst, kQuadIndices, false, 1.0f, 0.25f);
    s.Reg(0x2202, 0);
    s.Reg(0x2200, 1u << 1 | 1u << 2 | 3u << 4);
    s.Shader(1, ps_tint_);
  }
  if (options_.exports) {
    // One memexport draw: `count` auto-indexed points, element index + `offset` of the stream at `dest` (`elements` long)
    // written as index * c3 + c4.
    auto memexport = [&](uint32_t dest, uint32_t elements, uint32_t offset, uint32_t count, const float c3[4], const float c4[4]) {
      s.Put({Type3(pm4::SET_CONSTANT, 21), 0u << 16 | 0, Bits(0), Bits(1), Bits(0), Bits(0),
             1u << 30 | dest >> 2, 0x4B000000u + offset, 0x4B0u << 20 | 7u << 16 | 38u << 8, 0x96u << 23 | elements,
             0, 0, 0, 0, Bits(c3[0]), Bits(c3[1]), Bits(c3[2]), Bits(c3[3]), Bits(c4[0]), Bits(c4[1]), Bits(c4[2]), Bits(c4[3])});
      s.Reg(0x2208, 0);
      s.Put({Type3(pm4::DRAW_INDX_2, 1), count << 16 | 2u << 6 | 1u});
      s.Reg(0x2208, 4);
    };
    const uint32_t parity = frame & 1;
    // (a) Each export's points drawn right after it, from the vertices it wrote (one host pixel each, nearest the
    // viewer: z 0).
    s.Reg(0x2280, 8u << 16 | 8u);   // PA_SU_POINT_SIZE: half a pixel each way
    s.Reg(0x2281, 8u << 16 | 8u);   // PA_SU_POINT_MINMAX
    for (uint32_t k = 0; k < kExportDrawsA; ++k) {
      float origin[2], step[2];
      ExportPointsA(frame, k, origin, step);
      const float c3[4] = {step[0], step[1], 0, 0}, c4[4] = {origin[0], origin[1], 0, 1};
      const uint32_t dest = m.exports_a[parity] + k * kExportPointsA * 16;
      s.Shader(0, vs_memexport_);
      memexport(dest, kExportPointsA, 0, kExportPointsA, c3, c4);
      s.Shader(0, vs_points_);
      s.Shader(1, ps_constant_);
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, dest | 3, 0u | (kExportPointsA * 4) << 2});
      s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(1), Bits(float(k % 3) * 0.5f), Bits(0.2f), Bits(1)});
      s.Put({Type3(pm4::DRAW_INDX_2, 1), kExportPointsA << 16 | 2u << 6 | 1u});
    }
    // (b) Small exports the CPU reads once the frame's fence has passed: element i of export k is (i, frame, 20 + k, 30).
    s.Shader(0, vs_memexport_);
    for (uint32_t k = 0; k < kExportsB; ++k) {
      const float c3[4] = {1, 0, 0, 0}, c4[4] = {0, float(frame), float(20 + k), 30};
      memexport(m.exports_b[parity] + k * kExportElementsB * 16, kExportElementsB, 0, kExportElementsB, c3, c4);
    }
    // (c) kExportWindowC elements of the large stream, (i, frame, 40, 50), from element ExportWindowC(frame).
    {
      const float c3[4] = {1, 0, 0, 0}, c4[4] = {0, float(frame), 40, 50};
      memexport(m.exports_c[parity], kExportRangeC, ExportWindowC(frame), kExportWindowC, c3, c4);
      s.Put({Type3(pm4::MEM_WRITE, 2), m.exports_marker | 2, frame + 1});
    }
    s.Shader(0, vs_);
    s.Shader(1, ps_tint_);
    vertices();
  }
  if (options_.exports_stream) {
    // Every export declares the whole stream and writes kStreamExportWrite elements at its own offset.
    s.Reg(0x2280, 8u << 16 | 8u);
    s.Reg(0x2281, 8u << 16 | 8u);
    for (uint32_t k = 0; k < kStreamExports; ++k) {
      const uint32_t offset = StreamExportOffset(frame, k);
      const bool drawn = k < kStreamExportsDrawn;
      float c3[4] = {1, 0, 0, 0}, c4[4] = {0, float(frame), float(k), 60};
      if (drawn) {
        float origin[2], step[2];
        ExportPointsA(frame, k, origin, step);
        c3[0] = step[0] * 0.5f, c3[1] = step[1] * 0.5f, c4[0] = origin[0], c4[1] = origin[1] - 0.05f, c4[2] = 0, c4[3] = 1;
      }
      s.Shader(0, vs_memexport_);
      s.Put({Type3(pm4::SET_CONSTANT, 21), 0u << 16 | 0, Bits(0), Bits(1), Bits(0), Bits(0),
             1u << 30 | m.stream >> 2, 0x4B000000u + offset, 0x4B0u << 20 | 7u << 16 | 38u << 8, 0x96u << 23 | kStreamExportElements,
             0, 0, 0, 0, Bits(c3[0]), Bits(c3[1]), Bits(c3[2]), Bits(c3[3]), Bits(c4[0]), Bits(c4[1]), Bits(c4[2]), Bits(c4[3])});
      s.Reg(0x2208, 0);
      s.Put({Type3(pm4::DRAW_INDX_2, 1), kStreamExportWrite << 16 | 2u << 6 | 1u});
      s.Reg(0x2208, 4);
      if (drawn) {
        s.Shader(0, vs_points_);
        s.Shader(1, ps_constant_);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (m.stream + offset * 16) | 3, 0u | (kStreamExportWrite * 4) << 2});
        s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0.2f), Bits(0.6f), Bits(1), Bits(1)});
        s.Put({Type3(pm4::DRAW_INDX_2, 1), kStreamExportWrite << 16 | 2u << 6 | 1u});
      }
    }
    s.Put({Type3(pm4::MEM_WRITE, 2), m.exports_marker | 2, frame + 1});
    s.Shader(0, vs_);
    s.Shader(1, ps_tint_);
    vertices();
  }
  if (options_.memexport) {
    // This frame's elements into its buffer through memexport, drawn without rasterization (EDRAM mode 0: the
    // renderer's compute dispatch): kMemexportElements auto-indexed points.
    const uint32_t dest = m.memexport[frame & 1];
    s.Shader(0, vs_memexport_);
    s.Put({Type3(pm4::SET_CONSTANT, 21), 0u << 16 | 0, Bits(0), Bits(1), Bits(0), Bits(0),
           1u << 30 | dest >> 2, 0x4B000000u, 0x4B0u << 20 | 7u << 16 | 38u << 8, 0x96u << 23 | kMemexportElements,
           0, 0, 0, 0, Bits(1), Bits(0), Bits(0), Bits(0), Bits(0), Bits(float(frame)), Bits(20), Bits(30)});
    s.Reg(0x2208, 0);
    s.Put({Type3(pm4::DRAW_INDX_2, 1), kMemexportElements << 16 | 2u << 6 | 1u});
    s.Reg(0x2208, 4);
    s.Shader(0, vs_);
  }
  if (options_.hdr) {
    const uint32_t format = options_.hdr == 2 ? 26 : 32;  // k_16_16_16_16 or k_16_16_16_16_FLOAT texels, 8-in-16
    // The HDR pass resolved with its exponent bias, its colour and depth cleared after.
    ResolveTo(s, m.rects + kHdrRects, m.hdr_scene, hdr_width, hdr_height,
              1u | format << 7 | (uint32_t(kHdrBias) & 0x3F) << 16, true);
    // The bloom chain: each level a pass at half the size before, the level before sampled (filtered), resolved.
    Mat screen;  // the billboard quad over the whole target: clip (2x, 2y - 1, w, w)
    screen.m[0][0] = 2, screen.m[1][1] = 2, screen.m[1][3] = -1, screen.m[2][3] = 1, screen.m[3][3] = 1;
    uint32_t quad[kMatrixWords];
    screen.Store(quad);
    const uint32_t board_indices = m.geometry + kIndexOffset + 2 * kBillboardIndexFirst;
    s.Shader(1, ps_tint_);
    uint32_t source = m.hdr_scene, source_width = hdr_width, source_height = hdr_height, source_pitch = hdr_width;
    for (uint32_t level = 0; level < kBloomLevels; ++level) {
      uint32_t w, h, pitch;
      BloomSize(level, w, h, pitch);
      PassState(s, w, h, (options_.hdr == 2 ? 5u : 3u) << 16 | kMainColorTile, kBloomDepthTile, false);
      vertices();  // a resolve's rectangle replaced them
      TextureFetchAt(s, source, format, 1, source_width, source_height, source_pitch);
      Draw(s, quad, 0xFFFFFFFF, board_indices, kQuadIndices);
      ResolveTo(s, m.rects + kHdrRects + 32 * (1 + level), m.bloom[level], pitch, h, 1u | format << 7, false);
      source = m.bloom[level], source_width = w, source_height = h, source_pitch = pitch;
    }
    // The tonemap into the 8888 target: the scene times its exposure (the bias undone, clamped by the target), each
    // bloom level added (blending one, one), then resolved to the front buffer as the city is.
    PassState(s, width, height, kMainColorTile, kMainDepthTile, false);
    vertices();
    TextureFetchAt(s, m.hdr_scene, format, 1, hdr_width, hdr_height, hdr_width);
    Draw(s, quad, 0xFFFFFFFF, board_indices, kQuadIndices, false, kExposure);
    s.Reg(0x2201, 0x01010101);  // RB_BLENDCONTROL0: one + one
    for (uint32_t level = 0; level < kBloomLevels; ++level) {
      uint32_t w, h, pitch;
      BloomSize(level, w, h, pitch);
      TextureFetchAt(s, m.bloom[level], format, 1, w, h, pitch);
      Draw(s, quad, 0xFFFFFFFF, board_indices, kQuadIndices, false, kBloomWeights[level]);
    }
    s.Reg(0x2201, 0x00010001);
  }
  Resolve(s, m.rects, m.front, width, height, true, 0xFF9A7A50);
  if (options_.gpu) {
    // A fence the command processor itself waits for (WAIT_REG_MEM on memory, equal), as the titles fence their frames.
    s.Put({Type3(pm4::MEM_WRITE, 2), m.gpu_fence | 2, frame + 1});
    s.Put({Type3(pm4::WAIT_REG_MEM, 5), 0x10u | 3u, m.gpu_fence | 2, frame + 1, 0xFFFFFFFF, 1});
  }
  return s.n;
}

void City::FrontBufferFetch(uint32_t front_virtual, uint32_t out[6]) const {
  const uint32_t w = options_.width, h = options_.height;
  out[0] = 2u | 2u << 10 | 2u << 13 | (w / 32) << 22 | 1u << 31;
  out[1] = 6u | 2u << 6 | front_virtual;
  out[2] = (w - 1) | (h - 1) << 13;
  out[3] = 0x688u << 1;
  out[4] = 0;
  out[5] = 1u << 9;
}

void City::Mix(uint64_t first, uint8_t* out) {
  static const float kScale[5] = {261.63f, 293.66f, 329.63f, 392.00f, 440.00f};
  constexpr uint32_t kNote = 12000;  // samples a note at 48 kHz
  for (uint32_t j = 0; j < 256; ++j) {
    const uint64_t sample = first + j;
    const uint32_t note = uint32_t(sample / kNote), into = uint32_t(sample % kNote);
    const float envelope = std::exp(-float(into) / 4000.0f);
    const float bass = kScale[Hash(note / 4) % 5] / 4, lead = kScale[Hash(note) % 5] * float(1 + (note & 1));
    const double seconds = double(sample) / 48000.0;
    const float a = 0.25f * envelope * float(std::sin(6.283185307179586 * lead * seconds));
    const float b = 0.15f * float(std::sin(6.283185307179586 * bass * seconds));
    const float pan = 0.5f + 0.4f * float(std::sin(double(note) * 0.7));
    const float channels[6] = {a * (1 - pan) + b, a * pan + b, 0.5f * a, b, 0.2f * a, 0.2f * a};
    for (uint32_t c = 0; c < 6; ++c) StoreBe32(out + 4 * (c * 256 + j), Bits(channels[c]));
  }
}

}  // namespace any360::bench
