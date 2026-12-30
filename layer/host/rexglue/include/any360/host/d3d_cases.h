// The D3D self-test's cases (d3d_selftest.h): for each D3D function Any360 replaces, its replacement on the
// registers of a call and the inputs of one call, generated (random within what the titles pass). A title registers
// the cases of the functions it binds with ANY360_D3D_CASE and its own addresses and device offsets.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <cmath>
#include <random>
#include <vector>

#include "any360/xdk/d3d.h"
#include "d3d_selftest.h"
#include "d3d_draw.h"
#include "xdk_natives.h"

namespace any360::host::rexglue::d3d {

// The title's device layout as a case's Setup and Normalize read it: a field it lacks is noted in the call (the case is
// then not run) and reads as 0 (d3d_case_layout.h). Nothing else in them reads the layout.
inline CaseLayout LayoutOf(CallSetup& s) { return CaseLayout(xdk::g_d3d_layout, s.missing); }

// Big-endian words into guest memory.
inline void Put32(CallSetup& s, uint32_t address, uint32_t value) {
  uint8_t* p = s.Host(address);
  for (int i = 0; i < 4; ++i) p[i] = uint8_t(value >> (8 * (3 - i)));
}

// A mask of the shapes the runtime gets: one bit, one run, all set, sparse, random. Never 0: the runtime's callers
// never pass one, and its upload functions would loop through memory for ever on it.
inline uint64_t RandomMask(std::mt19937_64& rng) {
  uint64_t m = 0;
  switch (rng() % 6) {
    case 0: m = uint64_t(1) << (rng() % 64); break;
    case 1: m = ~uint64_t(0); break;
    case 2: m = ~uint64_t(0) << (rng() % 64); break;
    case 3: {
      const uint32_t low = uint32_t(rng() % 64), length = 1 + uint32_t(rng() % (64 - low));
      m = (length == 64 ? ~uint64_t(0) : ((uint64_t(1) << length) - 1)) << low;
      break;
    }
    case 4: m = rng() & rng(); break;
    default: m = rng(); break;
  }
  return m ? m : 1;
}

// D3D's copy of the title's shader constants into the device (xdk::D3dSetShaderConstants).
struct SetShaderConstants {
  static bool Native(PPCContext& ctx, uint8_t*) {
    return any360::xdk::D3dSetShaderConstants(SelfTestMemory(), ctx.r3.u64, ctx.r4.u64, ctx.r5.u32, ctx.r6.u32,
                                              ctx.r7.u64, ctx.r1.u32);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 256;                                   // the first register
    ctx.r5.u64 = s.scratch + 0x100 + uint32_t(rng() % 4096);    // any alignment
    ctx.r6.u64 = rng() % 4 == 0 ? rng() % 64 : rng() % 9;       // most copies are a few vectors
    ctx.r7.u64 = rng() % 2 ? uint64_t(1) << (rng() % 64) : rng();
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = nullptr;
};

// D3D's upload of the dirty shader constants (xdk::D3dDirtyConstants / D3dDirtyWords): the device's command buffer
// pointer and end (at kCursor) set into the scratch, so the call writes there and nowhere in the title's own buffer.
// Always room: out of room, the runtime's own code submits the buffer to the ring (the replacement declines those
// runs: the unit tests cover it).
inline const char* R3R4R5Differ(const PPCContext& a, const PPCContext& b) {
  if (a.r3.u64 != b.r3.u64) return "r3";
  if (a.r4.u64 != b.r4.u64) return "r4";
  if (a.r5.u64 != b.r5.u64) return "r5";
  return nullptr;
}
// kRecords: as the adapter writes them with any360_d3d_records (records, else PM4), compared through Normalize, r4
// (the cursor) not compared.
inline const char* R3R5Differ(const PPCContext& a, const PPCContext& b) {
  if (a.r3.u64 != b.r3.u64) return "r3";
  if (a.r5.u64 != b.r5.u64) return "r5";
  return nullptr;
}
template <uint32_t kCursor, bool kWords, bool kRecords = false>
struct DirtyUpload {
  static bool Native(PPCContext& ctx, uint8_t*) {
    uint64_t index = ctx.r5.u64, cursor = 0;
    const any360::xdk::Memory& m = SelfTestMemory();
    bool taken = false;
    if (kRecords)
      taken = kWords ? any360::xdk::D3dDirtyWordsRecords(m, ctx.r3.u32, kCursor, ctx.r4.u64, index, ctx.r6.u32, cursor)
                     : any360::xdk::D3dDirtyConstantsRecords(m, ctx.r3.u32, kCursor, ctx.r4.u64, index, ctx.r6.u32, cursor);
    if (!taken)
      taken = kWords ? any360::xdk::D3dDirtyWords(m, ctx.r3.u32, kCursor, ctx.r4.u64, index, ctx.r6.u32, cursor)
                     : any360::xdk::D3dDirtyConstants(m, ctx.r3.u32, kCursor, ctx.r4.u64, index, ctx.r6.u32, cursor);
    if (!taken) return false;
    ctx.r4.u64 = cursor;
    ctx.r5.u64 = index;
    return true;
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    const uint32_t end = s.scratch + 0x30000;
    Put32(s, s.scratch, cursor);  // the buffer's start, for Normalize
    Put32(s, s.device + kCursor, cursor);
    Put32(s, s.device + kCursor + 4, end);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = RandomMask(rng);
    ctx.r5.u64 = rng() % 0x4400;
    ctx.r6.u64 = s.scratch + 0x34000 + (kWords ? uint32_t(rng() % 64) * 4 : uint32_t(rng() % 64) * 16);
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = kRecords ? &R3R5Differ : &R3R4R5Differ;
  static void Normalize(CallSetup& s, PPCContext&);
};

// A state setter of xdk_natives.h (xdk::d3d_state: Native on the registers, in the title's layout) with the inputs
// of `Inputs` (a static Setup).
inline const char* NoRegisterDiffers(const PPCContext&, const PPCContext&) { return nullptr; }
template <class Kind, class Inputs>
struct State {
  static bool Native(PPCContext& ctx, uint8_t*) { return Kind::Native(SelfTestMemory(), ctx); }
  static void Setup(CallSetup& s, PPCContext& ctx) { Inputs::Setup(s, ctx); }
  static constexpr bool kPhysical = UsesPhysical<Inputs>();
  static constexpr CopiedFunction Copied = CopiedOf<Inputs>();
  // A function that returns nothing leaves r3 as its code last used it: not compared.
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) =
      xdk::KeepsR3<Kind>() ? nullptr : &NoRegisterDiffers;
};
namespace state {
// A value as titles pass them (0, 1, a small enumeration) and now and then any 64 bits.
inline uint64_t Value(std::mt19937_64& rng) {
  switch (rng() % 5) {
    case 0: return 0;
    case 1: return 1;
    case 2:
    case 3: return rng() % 32;
    default: return rng();
  }
}
// The blend setters: the device's blend flags and word changed now and then (both paths of each setter).
struct Blend {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    if (rng() % 3 == 0) Put32(s, s.device + LayoutOf(s).blend_flags, uint32_t(rng()));
    if (rng() % 3 == 0) Put32(s, s.device + LayoutOf(s).blend_control, uint32_t(rng()));
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = Value(rng);
  }
};
// SetRenderTarget (kDepth false) and SetDepthStencilSurface: surfaces of the scratch (their words random, word 28's
// format 2_10_10_10 or not) bound or not on the device's five slots and recorded or not by the tiling, the targets'
// _AS_ words 0, 1 or any, the tiling's flags and bin mask at random; targets 0-3 and now and then past 3 (declined).
// The command buffer's cursor in the scratch with room (the viewport function's packets compared there).
template <bool kDepth>
struct Surfaces {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    auto surface_at = [&](uint32_t k) { return s.scratch + 0x2000 + 64 * k; };
    for (uint32_t k = 0; k < 8; ++k) {
      static constexpr uint32_t kFormats[] = {2, 3, 10, 12, 0, 1, 6, 15};
      Put32(s, surface_at(k) + 28, (uint32_t(rng()) & ~0xF0000u) | kFormats[rng() % 8] << 16);
    }
    for (uint32_t k = 0; k < 5; ++k) {
      const uint32_t bound = rng() % 3 ? surface_at(uint32_t(rng() % 8)) : 0;
      Put32(s, s.device + l.surfaces + 4 * k, bound);
      Put32(s, s.device + l.tiled_surfaces + 4 * k, rng() % 2 ? bound : rng() % 2 ? 0 : surface_at(uint32_t(rng() % 8)));
    }
    for (uint32_t k = 0; k < 4; ++k) {
      Put32(s, s.device + l.target_as_wide + 4 * k, rng() % 4 ? uint32_t(rng() % 2) : uint32_t(rng()));
    }
    Put32(s, s.device + l.bin_mask_set, rng() % 2 ? 0 : uint32_t(rng()));
    for (uint32_t at : {l.tiling_flags, l.tiling_options, l.tiling_pending[0], l.tiling_pending[1]}) {
      s.Host(s.device + at)[0] = rng() % 3 ? uint8_t(rng()) : 0;
    }
    Put32(s, s.device + l.command_cursor, s.scratch + 0x20000);
    Put32(s, s.device + l.command_end, s.scratch + 0x30000);
    const uint32_t surface = rng() % 4 ? surface_at(uint32_t(rng() % 8)) : 0;
    ctx.r3.u64 = s.device;
    if (kDepth) {
      ctx.r4.u64 = surface;
    } else {
      ctx.r4.u64 = rng() % 8 ? rng() % 4 : rng() % 8;
      ctx.r5.u64 = surface;
    }
  }
};
// The viewport and scissor (kEntry 0 the scissor, 1 the viewport on its floats, 2 SetViewport, 3 a surface's viewport):
// the bound and recorded surfaces (in the scratch, their words 24 and 36 at random), the tiling's flags, options, tile
// count (0-15), rects, offsets, bin masks and size, the scissor's enable, the viewport as set, the window scissor's
// mirror; the command buffer with room. The rect (now and then the device's scissor as set), the floats (NaN,
// infinities, past 32 bits, not floats, negative), the D3DVIEWPORT9 (any words now and then) or the surface.
template <uint32_t kEntry>
struct Viewports {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    auto surface_at = [&](uint32_t k) { return s.scratch + 0x2000 + 64 * k; };
    auto coordinate = [&]() -> uint32_t {
      switch (rng() % 6) {
        case 0: return uint32_t(rng());
        case 1: return uint32_t(int32_t(rng() % 512) - 256);
        default: return uint32_t(rng() % 2048);
      }
    };
    auto real = [&]() -> double {
      switch (rng() % 10) {
        case 0: return std::numeric_limits<double>::quiet_NaN();
        case 1: return rng() % 2 ? HUGE_VAL : -HUGE_VAL;
        case 2: return double(int64_t(rng() % 0x200000000ull) - 0x100000000ll) + 0.5;
        case 3: return std::bit_cast<double>(rng());
        case 4: return double(rng() % 4096) + double(rng() % 1000) / 997.0;
        case 5: return -double(rng() % 300) - 0.25;
        default: return double(float(rng() % 2048));
      }
    };
    for (uint32_t k = 0; k < 8; ++k) Put32(s, surface_at(k) + 24, uint32_t(rng())), Put32(s, surface_at(k) + 36, uint32_t(rng()));
    for (uint32_t k = 0; k < 5; ++k) {
      const uint32_t bound = rng() % 3 ? surface_at(uint32_t(rng() % 8)) : 0;
      Put32(s, s.device + l.surfaces + 4 * k, bound);
      Put32(s, s.device + l.tiled_surfaces + 4 * k, rng() % 2 ? bound : surface_at(uint32_t(rng() % 8)));
    }
    for (uint32_t at : {l.tiling_flags, l.tiling_options}) s.Host(s.device + at)[0] = rng() % 3 ? uint8_t(rng()) : 0;
    Put32(s, s.device + l.tile_count, rng() % 4 ? uint32_t(rng() % 5) : uint32_t(rng() % 16));
    for (uint32_t k = 0; k < 15; ++k) {
      for (uint32_t w = 0; w < 4; ++w) Put32(s, s.device + l.tile_rects + 16 * k + 4 * w, coordinate());
      for (uint32_t w = 0; w < 2; ++w) Put32(s, s.device + l.tile_offsets + 8 * k + 4 * w, coordinate());
    }
    for (uint32_t w = 0; w < 2; ++w) {
      Put32(s, s.device + l.tile_bins + 4 * w, uint32_t(rng()));
      Put32(s, s.device + l.tiled_size + 4 * w, rng() % 4 ? uint32_t(rng() % 4096) : uint32_t(rng()));
      Put32(s, s.device + l.window_scissor + 4 * w, uint32_t(rng()));
    }
    Put32(s, s.device + l.scissor_enable, rng() % 3 ? uint32_t(rng() % 2) : uint32_t(rng()));
    for (uint32_t k = 0; k < 4; ++k) Put32(s, s.device + l.viewport_set + 4 * k, std::bit_cast<uint32_t>(float(real())));
    const uint32_t cursor = s.scratch + 0x20000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, cursor);  // the buffer's start, for CanonicalCommands
    Put32(s, s.device + l.command_cursor, cursor);
    Put32(s, s.device + l.command_end, s.scratch + 0x30000);
    ctx.r3.u64 = s.device;
    if constexpr (kEntry == 0) {
      const uint32_t rect = rng() % 4 ? s.scratch + 0x3000 + 4 * uint32_t(rng() % 64) : s.device + l.scissor_set;
      if (rect != s.device + l.scissor_set) {
        for (uint32_t w = 0; w < 4; ++w) Put32(s, rect + 4 * w, coordinate());
      }
      ctx.r4.u64 = rect;
    } else if constexpr (kEntry == 1) {
      ctx.f1.f64 = real(), ctx.f2.f64 = real(), ctx.f3.f64 = real(), ctx.f4.f64 = real();
      ctx.f5.f64 = real(), ctx.f6.f64 = real();
    } else if constexpr (kEntry == 2) {
      const uint32_t viewport = s.scratch + 0x3400 + 4 * uint32_t(rng() % 32);
      for (uint32_t k = 0; k < 6; ++k) {
        Put32(s, viewport + 4 * k, k < 4 ? (rng() % 4 ? coordinate() : uint32_t(rng())) : std::bit_cast<uint32_t>(float(real())));
      }
      ctx.r4.u64 = viewport;
    } else {
      ctx.r4.u64 = surface_at(uint32_t(rng() % 8));
    }
  }
};
// The render state fields' setters and getters: the mirror's words, the depth surface, the polygon offsets and the
// blend floats (0, -0, NaN, infinities, denormals, any bits, or a byte over 255) at random now and then, those the
// title's layout has (many functions share these inputs: the native of one whose field is unread declines); values as
// titles pass them (a plane's index 0-5 and now and then past it, the plane's floats in the scratch).
struct RenderStateFields {
  static uint32_t Float(std::mt19937_64& rng) {
    static constexpr uint32_t kBits[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0xBF000000u, 0x7FC00000u,
                                         0x7F800001u, 0x00000001u, 0x80000001u, 0x7F800000u, 0x3A83126Fu};
    return rng() % 3 ? kBits[rng() % 10] : uint32_t(rng());
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    for (const LayoutWord& at : {l.mode_control, l.color_control, l.depth_control, l.clip_control, l.blend_control, l.blend_flags}) {
      if (rng() % 4 == 0 && at.Known()) Put32(s, s.device + at, uint32_t(rng()));
    }
    if (rng() % 4 == 0 && l.surfaces.Known()) Put32(s, s.device + l.surfaces + 16, rng() % 2 ? 0u : s.scratch + 0x2000);
    for (uint32_t k = 0; k < 4; ++k) {
      if (rng() % 4 == 0 && l.poly_offset.Known()) Put32(s, s.device + l.poly_offset + 4 * k, rng() % 2 ? 0u : Float(rng));
      if (rng() % 4 == 0 && l.blend_color.Known()) {
        Put32(s, s.device + l.blend_color + 4 * k,
              rng() % 2 ? Float(rng) : std::bit_cast<uint32_t>(float(rng() % 300) / 255.0f));
      }
    }
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 3 ? Value(rng) : (rng() % 2 ? Float(rng) : rng());
    ctx.r5.u64 = s.scratch + 0x100 + uint32_t(rng() % 0x8000);
  }
};
// SetClipPlane: an index 0-5, now and then past it (declined); the plane's floats in the scratch.
struct ClipPlane {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 16 ? rng() % 6 : rng() % 64;
    ctx.r5.u64 = s.scratch + 0x100 + uint32_t(rng() % 0x8000);
  }
};
// The sampler state siblings: the stage's fetch constant words 3 and 4 and its bytes at random now and then; the
// anisotropy's index into the runtime's table (0-7, now and then up to 255) or any value.
struct SamplerStates {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    const uint32_t stage = uint32_t(rng() % 32);
    const uint32_t f = s.device + l.fetch_constants + 24 * stage;
    if (rng() % 3 == 0) Put32(s, f + 12, uint32_t(rng()));
    if (rng() % 3 == 0) Put32(s, f + 16, uint32_t(rng()));
    if (rng() % 3 == 0 && l.stage_lod_limit.Known()) s.Host(s.device + l.stage_lod_limit + stage)[0] = uint8_t(rng());
    if (rng() % 3 == 0 && l.stage_filter_index.Known()) s.Host(s.device + l.stage_filter_index + stage)[0] = uint8_t(rng() % 8);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = stage;
    ctx.r5.u64 = rng() % 2 ? rng() % 8 : rng() % 4 ? rng() % 256 : uint64_t(rng() % 2);
  }
};
// SetRenderState_ViewportEnable: PA_CL_CLIP_CNTL's word at random now and then, values as titles pass them.
struct ViewportEnable {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    if (rng() % 3 == 0) Put32(s, s.device + LayoutOf(s).clip_control, uint32_t(rng()));
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = Value(rng);
  }
};
// SetRenderState_DepthBias: the polygon offsets' scales 0 or not, the bias as float bits (0, -0, small values, NaN,
// infinities, denormals, any bits).
struct DepthBias {
  static uint32_t Float(std::mt19937_64& rng) {
    static constexpr uint32_t kBits[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0xBF000000u, 0x7FC00000u,
                                         0x7F800001u, 0x00000001u, 0x80000001u, 0x7F800000u, 0x3A83126Fu};
    return rng() % 3 ? kBits[rng() % 10] : uint32_t(rng());
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    if (rng() % 2) Put32(s, s.device + LayoutOf(s).poly_offset, rng() % 2 ? 0u : Float(rng));
    if (rng() % 2) Put32(s, s.device + LayoutOf(s).poly_offset + 8, rng() % 2 ? 0u : Float(rng));
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = Float(rng);
  }
  static CopiedFloat Copied(CallSetup& s, const PPCContext& call) {
    const uint32_t offsets = s.device + LayoutOf(s).poly_offset;
    return {call.r4.u32, {offsets + 4, offsets + 12}};
  }
};
// The bool and integer constants: registers and counts within the bank and now and then past it, a source in the
// scratch at any alignment. (A count of 0 never: the runtime's code loops on it.)
template <uint32_t kRegisters, uint32_t kBytes>
struct Constants {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t first = rng() % 8 ? uint32_t(rng() % kRegisters) : uint32_t(rng() % (4 * kRegisters));
    const uint32_t most = rng() % 8 ? std::max<uint32_t>(kRegisters - first % kRegisters, 1) : 2 * kRegisters;
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = first;
    ctx.r5.u64 = s.scratch + 0x100 + uint32_t(rng() % 0x8000);
    ctx.r6.u64 = 1 + rng() % most;
    (void)kBytes;
  }
};
// The resource binders: the old resource in the slot (none or a header in the scratch), a fence pending or not, the
// busy mask, the release list in the scratch with room for 128 records (never full, even over a timed round's 64 calls:
// the runtime would take a new block from the command buffer, which in the device copy is the title's own).
inline void Release(CallSetup& s, uint32_t slot) {
  std::mt19937_64& rng = *s.rng;
  const CaseLayout l = LayoutOf(s);
  Put32(s, s.device + slot, rng() % 4 == 0 ? 0 : s.scratch + 0x20000 + uint32_t(rng() % 0x1000));
  Put32(s, s.device + l.resource_fence, rng() % 3 == 0 ? uint32_t(rng()) : 0);
  Put32(s, s.device + l.resource_busy_mask, rng() % 4 == 0 ? 0 : uint32_t(rng()));
  const uint32_t cursor = s.scratch + 0x28000 + 8 * uint32_t(rng() % 256);
  Put32(s, s.device + l.release_cursor, cursor);
  Put32(s, s.device + l.release_end, cursor + 1024);
}
struct Texture {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t stage = uint32_t(rng() % 32);
    Release(s, LayoutOf(s).texture_bound + 4 * stage);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = stage;
    ctx.r5.u64 = rng() % 4 == 0 ? 0 : s.scratch + 0x100 + uint32_t(rng() % 0x8000);
    ctx.r6.u64 = rng() % 2 ? uint64_t(1) << (rng() % 64) : rng();
  }
};
struct Stream {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t stream = uint32_t(rng() % 16);
    Release(s, LayoutOf(s).stream_bound + 4 * stream);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = stream;
    ctx.r5.u64 = rng() % 4 == 0 ? 0 : s.scratch + 0x100 + uint32_t(rng() % 0x8000);
    ctx.r6.u64 = rng() % 3 == 0 ? 0 : rng() % 0x10000;
    ctx.r7.u64 = rng() % 8 == 0 ? rng() : 4 * (rng() % 32);
    ctx.r8.u64 = rng() % 2 ? uint64_t(1) << (rng() % 64) : rng();
  }
};
struct SamplerFilter {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    const uint32_t stage = uint32_t(rng() % 32);
    if (rng() % 3 == 0) s.Host(s.device + l.stage_filter_index + stage)[0] = uint8_t(rng() % 8);
    if (rng() % 3 == 0) s.Host(s.device + l.stage_lod_limit + stage)[0] = uint8_t(rng());
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = stage;
    ctx.r5.u64 = rng() % 2 ? rng() % 8 : rng();
  }
};
struct VertexDeclaration {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    Release(s, LayoutOf(s).vertex_declaration);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 4 == 0 ? 0 : s.scratch + 0x100 + uint32_t(rng() % 0x8000);
  }
};
// A shader in the scratch with a constant program writing within the first 768 bytes of the fetch constants.
inline void PutHalf(CallSetup& s, uint32_t at, uint32_t v) {
  uint8_t* p = s.Host(at);
  p[0] = uint8_t(v >> 8), p[1] = uint8_t(v);
}
template <bool kVertex>
struct Shader {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    Release(s, kVertex ? LayoutOf(s).vertex_shader : LayoutOf(s).pixel_shader);
    ctx.r3.u64 = s.device;
    if (rng() % 5 == 0) {
      ctx.r4.u64 = 0;
      return;
    }
    const uint32_t shader = s.scratch + 0x8000 + 4 * uint32_t(rng() % 0x800);
    const uint32_t block = shader + (kVertex ? 872 : 40);
    ctx.r4.u64 = shader;
    if (rng() % 6 == 0) {
      Put32(s, block + 20, 0);
      return;
    }
    const uint32_t header = s.scratch + 0x10000 + 4 * uint32_t(rng() % 0x1000);
    Put32(s, block + 20, header - block);
    if (rng() % 3 == 0) Put32(s, header + 8, 0), Put32(s, header + 12, 0);
    const uint32_t program = header + 20;
    uint32_t at = program;
    const auto place = [&](uint32_t bytes) { return uint32_t(rng() % (768 - bytes)) & ~3u; };
    for (uint32_t i = rng() % 4; i > 0; --i) PutHalf(s, at + 2, 1 + uint32_t(rng() % 100)), at += 8;
    if (rng() % 5) {
      PutHalf(s, at + 2, 0), at += 4;
      for (uint32_t i = rng() % 4; i > 0; --i) {
        const uint32_t words = 1 + uint32_t(rng() % 8);
        PutHalf(s, at, place(4 * words)), PutHalf(s, at + 2, words), at += 4 + 4 * words;
      }
      if (rng() % 3) {
        PutHalf(s, at + 2, 0), at += 4;
        for (uint32_t i = rng() % 4; i > 0; --i) {
          const uint32_t count = 2 * (1 + uint32_t(rng() % 8));
          PutHalf(s, at, place(2 * count)), PutHalf(s, at + 2, count), at += 4 + 4 * count;
        }
        if (rng() % 2) PutHalf(s, at + 2, 0), at += 4;
      }
    }
    Put32(s, header + 16, at - program);
  }
};
// The CPU range write-back: r3 the start, r4 the end (not a size: an end below the start makes the runtime's loop
// run for 2^29 lines), a range below 1 MB.
struct FlushRange {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    ctx.r3.u64 = rng() % 4 == 0 ? 0x7F100000u + uint32_t(rng() % 0x1000000) : s.scratch + uint32_t(rng() % 0x40000);
    ctx.r4.u64 = ctx.r3.u64 + rng() % (1u << 20);
  }
};
// D3D's DrawIndexedVertices (d3d_draw.h). Its dirty groups: only the uploads (float constants, registers of a word),
// not the groups that load shaders, flush state or wait (they follow pointers the device copy shares with the title).
// The command buffer in the scratch, its start kept in the scratch's first word for Normalize; room to its end.
inline uint32_t Get32(CallSetup& s, uint32_t address) {
  const uint8_t* p = s.Host(address);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
inline uint64_t Get64(CallSetup& s, uint32_t address) { return uint64_t(Get32(s, address)) << 32 | Get32(s, address + 4); }
inline void Put64(CallSetup& s, uint32_t address, uint64_t value) {
  Put32(s, address, uint32_t(value >> 32));
  Put32(s, address + 4, uint32_t(value));
}
// A pointer the device holds, 0 when the layout lacks a field: the word read in its place is no pointer, and the case is
// refused.
inline uint32_t PointerAt(CallSetup& s, uint32_t field) { return s.missing.Any() ? 0 : Get32(s, s.device + field); }
// The draws' dirty groups where the title's runtime keeps them: the 64-bit word a group is in and its top bit there.
struct DirtyPlace {
  uint32_t word, top;
};
inline DirtyPlace DirtyAt(const CaseLayout& l, uint32_t group) {
  const any360::xdk::D3dDirtyGroup& g = any360::xdk::kD3dDirtyGroups[group];
  if (!any360::xdk::D3dReferenceDirty(l.Layout())) return {l.dirty_word[group], l.dirty_top[group]};
  return {g.word == 0 ? l.state_dirty : g.word == 1 ? l.fetch_dirty : l.constant_dirty, g.top};
}
inline uint64_t DirtyBits(const CaseLayout& l, uint32_t group) {
  const any360::xdk::D3dDirtyGroup& g = any360::xdk::kD3dDirtyGroups[group];
  return std::rotl(g.Bits(), int(DirtyAt(l, group).top) - int(g.top));
}
inline void ClearDirtyGroup(CallSetup& s, const CaseLayout& l, uint32_t group) {
  const uint32_t at = s.device + DirtyAt(l, group).word;
  Put64(s, at, Get64(s, at) & ~DirtyBits(l, group));
}
inline constexpr uint32_t kShaderGroup = 2;
// Random dirty groups in a runtime that keeps some elsewhere than the reference; without `helpers`, not those whose
// flush calls the runtime's shader, state, misc and wait helpers: a group whose place the layout lacks is then left as
// the device has it, and with the busy bits' place unread no group is dirty (none can wait on a busy bit).
inline void PutMovedDirty(CallSetup& s, const CaseLayout& l, bool helpers) {
  std::mt19937_64& rng = *s.rng;
  constexpr uint32_t kGroups = any360::xdk::kD3dDirtyGroupCount;
  const auto placed = [&](uint32_t g) { return helpers || (l.dirty_word[g].Known() && l.dirty_top[g].Known()); };
  for (uint32_t g = 0; g < kGroups; ++g)
    if (placed(g)) Put64(s, s.device + DirtyAt(l, g).word, 0);
  if (!helpers && !l.state_busy.Known()) return;
  for (uint32_t g = 0; g < kGroups; ++g) {
    if (!placed(g)) continue;
    if (!helpers && (g == kShaderGroup || g == any360::xdk::kD3dStageGroup || g == any360::xdk::kD3dClipPlaneGroup)) continue;
    if (rng() % 2) continue;
    const uint32_t at = s.device + DirtyAt(l, g).word;
    Put64(s, at, Get64(s, at) | (RandomMask(rng) & DirtyBits(l, g)));
  }
  if (!helpers) Put64(s, s.device + l.state_busy, 0);
}
// Whether the title's shader helper may run on the copy's vertex shader: none, or one without 0x10 in its word at +872
// (some runtimes stop on such a shader with KeBugCheck when a device word the layout does not name is 0).
inline bool ShaderHelperRuns(CallSetup& s, const CaseLayout& l) {
  const uint32_t shader = PointerAt(s, l.vertex_shader);
  return !shader || (any360::xdk::IsPlainMemory(shader, 876) && !(Get32(s, shader + 872) & 0x10));
}
// The command buffer from the start to `cursor` (the last word written: by default the device's cursor), decoded into
// register writes and draws in the order they come, in place of the buffer (the rest of its room zeroed); the device's
// cursor made the list's length. PM4 and Any360's records of the same writes and draws give the same list.
inline void CanonicalCommands(CallSetup& s, uint32_t cursor = 0) {
  const CaseLayout l = LayoutOf(s);
  namespace record = any360::xdk::record;
  const uint32_t start = Get32(s, s.scratch);
  if (!cursor) cursor = Get32(s, s.device + l.command_cursor);
  if (s.missing.Any()) return;
  std::vector<uint32_t> out;
  uint32_t at = start + 4;
  while (at <= cursor && out.size() < 0x4000) {
    const uint32_t h = Get32(s, at);
    at += 4;
    const uint32_t count = ((h >> 16) & 0x3FFF) + 1;
    switch (h >> 30) {
      case 0:
        for (uint32_t i = 0; i < count; ++i, at += 4)
          out.insert(out.end(), {0, (h & 0x8000) ? (h & 0x7FFF) : (h & 0x7FFF) + i, Get32(s, at)});
        break;
      case 1:
        out.insert(out.end(), {0, h & 0x7FF, Get32(s, at), 0, (h >> 11) & 0x7FF, Get32(s, at + 4)});
        at += 8;
        break;
      case 2:
        break;
      default: {
        const uint32_t opcode = (h >> 8) & 0x7F;
        uint32_t raw[8] = {};
        for (uint32_t i = 0; i < 8 && i < count; ++i) std::memcpy(&raw[i], s.Host(at + 4 * i), 4);
        const uint32_t predicated = h & 1;
        if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kDraw && count == record::DrawWords(true)) {
          out.insert(out.end(), {1, raw[1], raw[2], raw[3], predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kDraw && count == record::DrawWords(false)) {
          out.insert(out.end(), {1, raw[1], 0, 0, predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kBins && count == record::kBinsWords) {
          out.insert(out.end(), {3, raw[0] >> 8, raw[1], predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kRegisters) {
          for (uint32_t i = 1; i < count; ++i) {
            uint32_t v;
            std::memcpy(&v, s.Host(at + 4 * i), 4);
            out.insert(out.end(), {0, (raw[0] >> 8) + i - 1, v});
            if (predicated) out.push_back(1);
          }
        } else if (opcode == 0x22 && count == 4) {  // DRAW_INDX with DMA indices: its query dword is not drawn
          out.insert(out.end(), {1, Get32(s, at + 4), Get32(s, at + 8), Get32(s, at + 12), predicated});
        } else if (opcode == 0x22 && count == 2) {  // DRAW_INDX with auto indices
          out.insert(out.end(), {1, Get32(s, at + 4), 0, 0, predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kShader) {
          out.insert(out.end(), {5, raw[0] >> 8, count - 1, predicated});
          for (uint32_t i = 1; i < count; ++i) out.push_back(Get32(s, at + 4 * i));
        } else if (opcode == 0x2B && count >= 2) {  // IM_LOAD_IMMEDIATE
          const uint32_t dwords = Get32(s, at + 4) & 0xFFFF;
          out.insert(out.end(), {5, Get32(s, at), dwords, predicated});
          for (uint32_t i = 0; i < dwords && 2 + i < count; ++i) out.push_back(Get32(s, at + 8 + 4 * i));
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kInvalidate) {
          out.insert(out.end(), {6, raw[1], predicated});
        } else if (opcode == 0x3B && count == 1) {  // INVALIDATE_STATE
          out.insert(out.end(), {6, Get32(s, at), predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kWait) {
          out.insert(out.end(), {7, raw[1], raw[2], raw[3], raw[4], raw[5], predicated});
        } else if (opcode == 0x3C && count == 5) {  // WAIT_REG_MEM
          out.insert(out.end(), {7, Get32(s, at), Get32(s, at + 4), Get32(s, at + 8), Get32(s, at + 12), Get32(s, at + 16),
                                 predicated});
        } else if (opcode == 0x2D && count >= 1) {  // SET_CONSTANT: registers from its type's base
          static constexpr uint32_t kBase[] = {0x4000, 0x4800, 0x4900, 0x4908, 0x2000};
          const uint32_t offset_type = Get32(s, at), type = (offset_type >> 16) & 0xFF;
          const uint32_t first = (type < 5 ? kBase[type] : 0) + (offset_type & 0x7FF);
          for (uint32_t i = 1; i < count; ++i) {
            out.insert(out.end(), {0, first + i - 1, Get32(s, at + 4 * i)});
            if (predicated) out.push_back(1);
          }
        } else if (opcode == 0x36 && count == 1) {  // DRAW_INDX_2 with auto indices
          out.insert(out.end(), {1, Get32(s, at), 0, 0, predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kEvent) {
          out.insert(out.end(), {4, raw[0] >> 8, count - 1, predicated});
          for (uint32_t i = 1; i < count && i < 8; ++i) out.push_back(raw[i]);
        } else if (opcode == 0x46 || opcode == 0x58 || opcode == 0x5A || opcode == 0x5B) {  // the events
          out.insert(out.end(), {4, opcode, count, predicated});
          for (uint32_t i = 0; i < count && i < 7; ++i) out.push_back(Get32(s, at + 4 * i));
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kInterrupt) {
          out.insert(out.end(), {11, raw[1], predicated});
        } else if (opcode == 0x54 && count == 1) {  // INTERRUPT
          out.insert(out.end(), {11, Get32(s, at), predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kIndirect) {
          out.insert(out.end(), {10, raw[1], raw[2], predicated});
        } else if (opcode == 0x3F && count == 2) {  // INDIRECT_BUFFER
          out.insert(out.end(), {10, Get32(s, at), Get32(s, at + 4), predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kShaderLoad) {
          out.insert(out.end(), {8, raw[1], raw[2], predicated});
        } else if (opcode == 0x27 && count == 2) {  // IM_LOAD
          out.insert(out.end(), {8, Get32(s, at), Get32(s, at + 4), predicated});
        } else if (opcode == record::kOpcode && (raw[0] & 0xFF) == record::kConstantLoad) {
          out.insert(out.end(), {9, raw[1], raw[2], raw[3], predicated});
        } else if (opcode == 0x2F && count == 3) {  // LOAD_ALU_CONSTANT
          out.insert(out.end(), {9, Get32(s, at), Get32(s, at + 4), Get32(s, at + 8), predicated});
        } else if (opcode >= 0x60 && opcode <= 0x63 && count == 1) {  // SET_BIN_MASK_LO/HI, SET_BIN_SELECT_LO/HI
          out.insert(out.end(), {3, opcode - 0x60, Get32(s, at), predicated});
        } else {
          out.insert(out.end(), {2, opcode, count});
          for (uint32_t i = 0; i < count; ++i) out.push_back(Get32(s, at + 4 * i));
        }
        at += 4 * count;
      }
    }
  }
  std::memset(s.Host(start + 4), 0, s.scratch + 0x30000 - (start + 4));
  std::memcpy(s.Host(start + 4), out.data(), 4 * out.size());
  Put32(s, s.device + l.command_cursor, uint32_t(out.size()));
}
// kHelpers: every dirty group, the title's shader, state, misc and wait helpers called too (they read through the
// device copy's pointers, which are the title's: shaders and buffers, read only by them).
// The Begin draws (d3d_draw.h): the draws' device, the runtime's allocator given a segment in the scratch (its
// descriptor at segment a fake one whose word at +152 is set, its top at segment_top), failing now and then (bit 6 of
// shader_flags). BeginIndexedVertices' index pointer in the scratch, its vertex pointer the ninth argument (the caller's
// stack word at +84). Their packet lies past the cursor (EndVertices moves it): decoded up to +13076.
template <bool kRecords, bool kIndexed>
struct Begin {
  static bool Native(PPCContext& ctx, uint8_t* base) {
    return kIndexed ? d3d_draw::BeginIndexedVertices(ctx, base, SelfTestMemory(), kRecords)
                    : d3d_draw::BeginVertices(ctx, base, SelfTestMemory(), kRecords);
  }
  static void Setup(CallSetup& s, PPCContext& ctx);
  // r3 compared: the block, or the HRESULT.
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = nullptr;
  static void Normalize(CallSetup& s, PPCContext& after) {
    const CaseLayout l = LayoutOf(s);
    if constexpr (!kRecords) return;
    const bool written = kIndexed ? after.r3.u32 == 0 : after.r3.u32 != 0;
    CanonicalCommands(s, written ? Get32(s, s.device + l.begin_end) : 0);
  }
};

// kIndexed false: DrawVertices (r5 the first vertex, r6 the count).
template <bool kRecords, bool kHelpers = false, bool kIndexed = true>
struct DrawIndexed {
  static bool Native(PPCContext& ctx, uint8_t* base) {
    return kIndexed ? d3d_draw::DrawIndexed(ctx, base, SelfTestMemory(), kRecords)
                    : d3d_draw::DrawVertices(ctx, base, SelfTestMemory(), kRecords);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    std::mt19937_64& rng = *s.rng;
    const uint32_t start = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, start);
    Put32(s, s.device + l.command_cursor, start);
    Put32(s, s.device + l.command_limit, s.scratch + 0x30000);
    Put32(s, s.device + l.command_end, s.scratch + 0x2F000);
    Put64(s, s.device + l.float_dirty[0], rng() % 2 ? RandomMask(rng) : 0);
    Put64(s, s.device + l.float_dirty[1], rng() % 2 ? RandomMask(rng) : 0);
    // Sparse masks too (a bit, a run, a few bits): a group's test and its upload's mask must agree bit for bit.
    if (kHelpers) {
      // The frame the GPU is done with (gpu_done_frame), read once into the scratch: the shader helper's cache test reads it,
      // and the title's GPU moves it between the two sides.
      if (const uint32_t fence = PointerAt(s, l.gpu_done_frame); any360::xdk::IsPlainMemory(fence, 4)) {
        Put32(s, s.scratch + 0x7E00, Get32(s, fence));
        Put32(s, s.device + l.gpu_done_frame, s.scratch + 0x7E00);
      }
    }
    if (!any360::xdk::D3dReferenceDirty(l.Layout())) {
      PutMovedDirty(s, l, kHelpers);
    } else if (kHelpers) {
      Put64(s, s.device + l.state_dirty, rng() % 2 ? RandomMask(rng) : 0);
      Put64(s, s.device + l.fetch_dirty, rng() % 2 ? RandomMask(rng) : 0);
      Put64(s, s.device + l.constant_dirty, rng() % 2 ? RandomMask(rng) : 0);
    } else {
      const uint64_t busy = Get64(s, s.device + l.state_busy);
      Put64(s, s.device + l.state_dirty, rng() % 2 ? RandomMask(rng) & ~uint64_t(0x001E0000) & ~busy : 0);
      Put64(s, s.device + l.fetch_dirty, rng() % 2 ? RandomMask(rng) & 0x007FFFFC00000000ull : 0);
      Put64(s, s.device + l.constant_dirty, rng() % 2 ? RandomMask(rng) & (0x0000003FFFFFFFFFull | 0x00003FC000000000ull | (uint64_t(1) << 56)) : 0);
    }
    if (kHelpers && !ShaderHelperRuns(s, l)) ClearDirtyGroup(s, l, kShaderGroup);
    s.Host(s.device + l.tiling_flags)[0] &= uint8_t(~l.query_mask);
    s.Host(s.device + LayoutOf(s).tiling_pending[1])[0] = uint8_t(rng() % 4);
    const uint32_t declaration = s.scratch + 0x8000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.device + LayoutOf(s).vertex_declaration, declaration);
    static constexpr uint32_t kPrimitives[] = {1, 2, 3, 4, 5, 6, 8, 13};
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = kPrimitives[rng() % 8];
    ctx.r5.u64 = uint32_t(rng());
    ctx.r6.u64 = rng() % 0x10000;
    ctx.r7.u64 = rng() % 16 == 0 ? 65536 + rng() % 200000 : 1 + rng() % 3000;
    if (!kIndexed) ctx.r5.u64 = rng() % 0x10000, ctx.r6.u64 = ctx.r7.u64;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// SetPredication (d3d_draw.h): the draws' device with its tiling flags, bound surfaces and query bytes changed now and
// then, a mask of 0 (all tiles) one call in three.
template <bool kRecords>
struct Predication {
  static bool Native(PPCContext& ctx, uint8_t* base) {
    return d3d_draw::SetPredication(ctx, base, SelfTestMemory(), kRecords);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    DrawIndexed<kRecords>::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    s.Host(s.device + l.tiling_flags)[0] = uint8_t(rng());
    s.Host(s.device + l.tiling_options)[0] = uint8_t(rng());
    s.Host(s.device + l.tiling_pending[0])[0] = rng() % 2 ? 0 : uint8_t(rng());
    s.Host(s.device + l.tiling_pending[1])[0] = rng() % 2 ? 0 : uint8_t(rng() % 4);
    for (uint32_t k = 0; k < 5; ++k) {
      const uint32_t surface = rng() % 3 == 0 ? 0 : uint32_t(rng() % 4);
      Put32(s, s.device + l.surfaces + 4 * k, surface);
      Put32(s, s.device + l.tiled_surfaces + 4 * k, rng() % 2 ? surface : uint32_t(rng() % 4));
    }
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 3 == 0 ? 0 : uint32_t(rng());
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// IDirect3DQuery9::GetData (xdk_natives.h): a query in the scratch on the device copy (event, occlusion, extent and
// other types; issued in no frame, this frame, in flight or done), its blocks in the self-test's physical memory (by
// either physical form; written, unwritten, or only the first word unwritten; 0-4 of them, past 30 now and then), the
// device's GPU frame word in the scratch, its frame now, the flags' bit 2, float depth or not; the data in the scratch
// (never over the query: the timed calls run in a row, and the original's writes there would change the next call's
// query; the unit tests check that decline), its size. No kick: a query issued this frame has the GPU done with it
// (a title's hooks on make_room keep the real ring's segment switches, which the copy's would corrupt); the unit tests
// check the kick, and the verify mode declines it. Should one run anyway, the copy's command buffer is in the scratch
// and its allocation failed (+10813 bit 6, as the Replay case): make_room only rounds the cursor there.
struct Queries {
  static constexpr bool kPhysical = true;
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    const uint32_t query = s.scratch + 0x1000 + 4 * uint32_t(rng() % 16);
    const uint32_t pick = uint32_t(rng() % 16);
    // Without physical memory only event queries (they read no block).
    const uint32_t type = !s.physical || pick < 3 ? 8 : pick < 9 ? 9 : pick < 14 ? 10 : uint32_t(rng() % 32);
    Put32(s, query + l.query_device, s.device), Put32(s, query + l.query_type, type);
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.device + l.command_cursor, cursor), Put32(s, s.device + l.command_limit, s.scratch + 0x30000);
    Put32(s, s.device + l.command_end, s.scratch + 0x2F000);
    uint8_t& flags = s.Host(s.device + l.query_flags)[0];
    flags = uint8_t((flags & ~l.direct_scratch_mask) | l.no_segment_mask | (rng() % 4 == 0 ? uint32_t(l.direct_scratch_mask) : 0u));
    s.Host(s.device + l.depth_info + 1)[0] = uint8_t(rng());
    const uint32_t now = rng() % 4 ? uint32_t(rng()) : uint32_t(rng() % 8);
    Put32(s, s.device + l.resource_fence, now);
    uint32_t stamp;
    switch (rng() % 6) {
      case 0: stamp = 0; break;
      case 1: stamp = now; break;
      case 2: stamp = now - uint32_t(rng() % 4); break;
      default: stamp = uint32_t(rng()); break;
    }
    Put32(s, query + l.query_frame, stamp);
    const uint32_t done_word = s.scratch + 0x7E00;
    Put32(s, s.device + l.gpu_done_frame, done_word);
    Put32(s, done_word, stamp == now ? now : rng() % 8 ? now - uint32_t(rng() % 4) : uint32_t(rng()));
    const uint32_t count = rng() % 12 ? uint32_t(rng() % 5) : 31 + uint32_t(rng() % 4);
    Put32(s, query + l.query_block_count, count);
    constexpr uint32_t kBlocks = 32;
    for (uint32_t i = 0; i < 30; ++i) {
      const uint32_t offset = 64 * uint32_t(rng() % kBlocks);
      uint32_t word = s.physical_address + offset;
      if (rng() % 2 && word >= 0x1000) word = 0xE0000000u + word - 0x1000;  // the second form: 0x1000 further on
      Put32(s, query + l.query_blocks + 4 * i, s.physical ? word : 0x1FFFFFF8u);  // none: a block not plain
    }
    if (s.physical) {
      for (uint32_t k = 0; k < kBlocks; ++k) {
        const uint32_t at = s.physical + 64 * k;
        for (uint32_t w = 0; w < 16; ++w) Put32(s, at + 4 * w, uint32_t(rng()));
        switch (rng() % 5) {
          case 0: for (uint32_t w = 0; w < 4; ++w) Put32(s, at + 4 * w, any360::xdk::detail::kQueryUnwritten); break;
          case 1: Put32(s, at, any360::xdk::detail::kQueryUnwritten); break;
          case 2: for (uint32_t w = 0; w < 16; ++w) Put32(s, at + 4 * w, uint32_t(rng() % 4096)); break;
          default: break;
        }
      }
    }
    const uint32_t data = s.scratch + 0x3000 + 4 * uint32_t(rng() % 64);
    ctx.r3.u64 = query;
    ctx.r4.u64 = data;
    ctx.r5.u64 = rng() % 3 ? (rng() % 2 ? 16u : 4u) : uint32_t(rng() % 40);
  }
};

// D3DResource_GetType (xdk_natives.h): a resource in the scratch, its type mostly a texture (3) or a surface (4),
// every dimension, the array bit at +32 on or off, a surface's parent bit on or off and its parent (in the scratch)
// of every dimension.
struct ResourceTypes {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t resource = s.scratch + 0x1000 + 64 * uint32_t(rng() % 32);
    const uint32_t parent = s.scratch + 0x3000 + 64 * uint32_t(rng() % 32);
    const uint32_t pick = uint32_t(rng() % 8);
    const uint32_t type = pick < 3 ? 3 : pick < 6 ? 4 : uint32_t(rng() % 16);
    Put32(s, resource, (uint32_t(rng()) & ~0xFu) | type);
    Put32(s, resource + 24, parent);
    Put32(s, parent + 48, uint32_t(rng()));
    ctx.r3.u64 = resource;
  }
};
// The block of a GPU texture format (xdk_natives.h): formats 0-70 mostly, any 32 bits now and then; the width and
// height words in the scratch, now and then the same word or overlapping ones.
struct FormatBlocks {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    ctx.r3.u64 = rng() % 16 ? rng() % 71 : rng();
    const uint32_t width = s.scratch + 0x1000 + 4 * uint32_t(rng() % 64);
    ctx.r4.u64 = width;
    switch (rng() % 8) {
      case 0: ctx.r5.u64 = width; break;
      case 1: ctx.r5.u64 = width + 2; break;
      default: ctx.r5.u64 = s.scratch + 0x2000 + 4 * uint32_t(rng() % 64); break;
    }
  }
};
// The render and sampler state fields (xdk_natives.h, d3d_fields): the field's word (a stage's for the sampler ones)
// random half the time; a stage 0-31 (past it now and then: declined); values small or any 64 bits.
template <const any360::xdk::D3dField& F>
struct FieldInputs {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    using Op = any360::xdk::D3dField::Op;
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    const uint64_t stage = rng() % 16 ? rng() % 32 : 32 + rng() % 8;
    const uint32_t slot = uint32_t(stage % 32);
    const uint32_t at = s.device + l.At(F.field) + F.offset +
                        (F.op == Op::kStageByte ? slot : F.Staged() ? 24 * slot : 0);
    if (rng() % 2) {
      if (F.op == Op::kSetByte || F.op == Op::kStageByte) s.Host(at)[0] = uint8_t(rng());
      else Put32(s, at, uint32_t(rng()));
    }
    const uint64_t value = rng() % 2 ? rng() % 16 : rng() % 4 ? rng() % 256 : rng();
    ctx.r3.u64 = s.device;
    if (F.Staged()) ctx.r4.u64 = stage, ctx.r5.u64 = value;
    else ctx.r4.u64 = value;
  }
};
// A texture's sizes from its fetch constant (xdk_natives.h): a texture in the scratch, every dimension, +40's bit 31
// on or off; the three output words in the scratch, now and then one over the texture's word at +36 or over another.
struct TextureDimensionInputs {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t texture = s.scratch + 0x1000 + 64 * uint32_t(rng() % 32);
    const auto out = [&]() -> uint64_t {
      switch (rng() % 12) {
        case 0: return texture + 36;
        case 1: return texture + 34;
        default: return s.scratch + 0x3000 + 4 * uint32_t(rng() % 16);
      }
    };
    ctx.r3.u64 = texture;
    ctx.r4.u64 = out(), ctx.r5.u64 = out(), ctx.r6.u64 = out();
  }
};
// A texture level's bytes (xdk_natives.h): sizes 0-4096 mostly (any 32 bits now and then), bits 4-128 or 0, formats
// 0-70, dimensions 0-3, the fixed pitch on or off; the size words in the scratch, now and then the same word.
struct TextureLevelInputs {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    uint32_t at[3];
    for (uint32_t& a : at) {
      a = s.scratch + 0x3000 + 4 * uint32_t(rng() % 16);
      Put32(s, a, rng() % 8 ? uint32_t(rng() % 4097) : uint32_t(rng()));
    }
    if (rng() % 8 == 0) at[1] = at[0];
    ctx.r3.u64 = at[0], ctx.r4.u64 = at[1], ctx.r5.u64 = at[2];
    constexpr uint32_t kBits[] = {4, 8, 16, 32, 64, 128, 0, 24};
    ctx.r6.u64 = kBits[rng() % 8];
    ctx.r7.u64 = rng() % 71;
    ctx.r8.u64 = rng() % 4;
    ctx.r9.u64 = rng() % 2 ? 0 : 1 + rng() % 4;
  }
};
// DrawPrimitiveUP's body (xdk_natives.h): BeginVertices' inputs (Begin), small draws half the time (the part that is
// not BeginVertices or the copy), the vertices in the scratch at 0x34000 (up to 16 KB), r7 the stride. Both sides call
// the title's BeginVertices entry (its binding), the copy the title's CRT memcpy (bound) or the native.
struct DrawUps {
  static void Setup(CallSetup& s, PPCContext& ctx);
};

// The window scissor's packets (d3d_draw.h): the viewport cases' device, the rect's corners as they set them (and any
// 32 bits now and then); now and then a tiling past the 15 tiles the native takes (declined).
template <bool kRecords>
struct WindowScissor {
  static bool Native(PPCContext& ctx, uint8_t*) {
    return d3d_draw::WindowScissorPackets(ctx, SelfTestMemory(), kRecords);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    Viewports<0>::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    if (rng() % 16 == 0) Put32(s, s.device + LayoutOf(s).tile_count, 16 + uint32_t(rng() % 4));
    for (RegisterOf r : {&PPCContext::r4, &PPCContext::r5, &PPCContext::r6, &PPCContext::r7}) {
      (ctx.*r).u64 = rng() % 6 == 0 ? uint32_t(rng()) : rng() % 4 == 0 ? uint32_t(int32_t(rng() % 512) - 256) : uint32_t(rng() % 2048);
    }
  }
  using RegisterOf = decltype(&PPCContext::r4);
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// IDirect3DQuery9::Issue (d3d_draw.h): a query in the scratch on the device copy, of type 8, 9 (occlusion: the
// runtime's helper writes its packets), 10 (event) or another, its result blocks in the scratch, begun, ended or
// neither; the device tiling (its block count from +12468) now and then.
template <bool kRecords>
struct Query {
  static bool Native(PPCContext& ctx, uint8_t* base) { return d3d_draw::QueryIssue(ctx, base, SelfTestMemory(), kRecords); }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    DrawIndexed<kRecords>::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    const uint32_t query = s.scratch + 0x5000;
    Put32(s, query, s.device);
    static constexpr uint32_t kTypes[] = {8, 9, 10, 10, 4};
    Put32(s, query + 4, kTypes[rng() % 5]);
    for (uint32_t i = 0; i < 30; ++i) Put32(s, query + 24 + 4 * i, s.scratch + 0x5800 + 16 * i);
    Put32(s, query + 144, 1 + uint32_t(rng() % 4));  // the blocks a begin counted (an end's helper walks them)
    uint8_t& tiling = s.Host(s.device + l.tiling_flags)[0];
    tiling = uint8_t(rng() % 3 == 0 ? tiling | l.tiled_match_mask : tiling & ~l.tiled_match_mask);
    Put32(s, s.device + l.tile_count, 1 + uint32_t(rng() % 4));
    static constexpr uint32_t kFlags[] = {1, 2, 3, 0};
    ctx.r3.u64 = query;
    ctx.r4.u64 = kFlags[rng() % 4];
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// The clear (d3d_draw.h): the draws' device (its bound surfaces the title's: the runtime's target clear reads them),
// the viewport's floats (now and then NaN or huge: fctiwz), the scissor, the rect, the flags, the colors (none: the
// default), the depth surface absent one call in four.
template <bool kRecords>
struct ClearCase {
  static bool Native(PPCContext& ctx, uint8_t* base) { return d3d_draw::Clear(ctx, base, SelfTestMemory(), kRecords); }
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    DrawIndexed<false>::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    // The target clear takes blocks through the runtime's allocator: a segment in the scratch (as for the Begin
    // draws), never failing (without one it waits for the GPU on the title's ring).
    const uint32_t segment = s.scratch + 0x7000;
    Put32(s, s.device + l.segment, segment);
    Put32(s, segment + 152, 1);
    Put32(s, s.device + l.segment_top, s.scratch + 0x2E000);
    s.Host(s.device + l.query_flags)[0] &= uint8_t(~l.no_segment_mask);
    const auto coordinate = [&] { return uint32_t(int32_t(rng() % 1500) - 100); };
    for (uint32_t k = 0; k < 4; ++k) {
      float f = float(rng() % 1400);
      if (rng() % 32 == 0) f = rng() % 2 ? std::bit_cast<float>(0x7FC00000u) : 3.0e9f;
      Put32(s, s.device + l.viewport_set + 4 * k, std::bit_cast<uint32_t>(f));
      Put32(s, s.device + l.scissor_set + 4 * k, coordinate());
    }
    Put32(s, s.device + l.scissor_enable, rng() % 2);
    if (rng() % 4 == 0) Put32(s, s.device + (l.surfaces + 16), 0);
    const uint32_t rect = s.scratch + 0x6100;
    for (uint32_t k = 0; k < 4; ++k) Put32(s, rect + 4 * k, coordinate());
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 64;
    ctx.r5.u64 = rect;
    ctx.r6.u64 = rng() % 3 == 0 ? 0 : s.scratch + 0x6200;
    ctx.r8.u64 = rng() % 256;
    ctx.f1.f64 = double(rng() % 1000) / 1000.0;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
};

// A clear's target draw (sub_826BF8C0, d3d_draw.h): the draws' device with an allocator segment in the scratch, the
// four targets' surfaces made there (their format words at random, the EDRAM's fast-clear kinds and the converted
// ones often), the device's tiling (0-4 tiles, their rects and offsets), bins and flags at random, a rect from empty
// to wide, the depth alone one call in five, the stencil (the caller's +92) at random.
template <bool kRecords>
struct ClearTargetCase {
  static bool Native(PPCContext& ctx, uint8_t* base) {
    return d3d_draw::ClearTarget(ctx, base, SelfTestMemory(), kRecords);
  }
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    DrawIndexed<false>::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    const uint32_t segment = s.scratch + 0x7000;
    Put32(s, s.device + l.segment, segment);
    Put32(s, segment + 152, 1);
    Put32(s, s.device + l.segment_top, s.scratch + 0x2E000);
    s.Host(s.device + l.query_flags)[0] &= uint8_t(~l.no_segment_mask);
    const uint32_t kinds[] = {0xA, 0xC, 5, 7, 15, 6, 0, 1};
    for (uint32_t t = 0; t < 4; ++t) {
      const uint32_t surface = s.scratch + 0x6400 + 0x40 * t;
      Put32(s, s.device + l.surfaces + 4 * t, surface);
      Put32(s, surface + 28, (uint32_t(rng()) & ~0xF0000u) | (rng() % 2 ? kinds[rng() % 8] : uint32_t(rng() % 16)) << 16);
    }
    for (uint32_t at : std::initializer_list<uint32_t>{l.surface_info, l.depth_word, l.sample_control + 4, l.tile_bins,
                                                       l.tiling_hiz_pitch, l.tiling_hiz_height})
      Put32(s, s.device + at, uint32_t(rng()));
    s.Host(s.device + l.tiling_flags)[0] = uint8_t(rng());
    s.Host(s.device + l.tiling_options)[0] = uint8_t(rng());
    const uint32_t tiles = uint32_t(rng() % 5);
    Put32(s, s.device + l.tile_count, tiles);
    for (uint32_t i = 0; i < tiles; ++i) {
      const uint32_t x = uint32_t(rng() % 1280), y = uint32_t(rng() % 720);
      Put32(s, s.device + l.tile_rects + 16 * i, x), Put32(s, s.device + (l.tile_rects + 4) + 16 * i, y);
      Put32(s, s.device + (l.tile_rects + 8) + 16 * i, x + uint32_t(rng() % 800)), Put32(s, s.device + (l.tile_rects + 12) + 16 * i, y + uint32_t(rng() % 400));
      Put32(s, s.device + l.tile_offsets + 8 * i, x / 2), Put32(s, s.device + (l.tile_offsets + 4) + 8 * i, y / 2);
    }
    Put32(s, s.stack + 92, uint32_t(rng()));
    const uint32_t x1 = uint32_t(rng() % 1300), y1 = uint32_t(rng() % 720);
    const uint32_t x2 = rng() % 8 ? x1 + uint32_t(rng() % 600) : x1 - uint32_t(rng() % 40);
    const uint32_t y2 = rng() % 8 ? y1 + uint32_t(rng() % 300) : y1 - uint32_t(rng() % 20);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 64;
    ctx.r5.s64 = rng() % 5 == 0 ? -1 : int64_t(rng() % 4);
    ctx.r6.u64 = x1, ctx.r7.u64 = y1, ctx.r8.u64 = x2, ctx.r9.u64 = y2;
    ctx.r10.u64 = s.scratch + 0x6200;
    ctx.f1.f64 = double(rng() % 1000) / 1000.0;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
};

// The swap's packet (sub_826BC568): the draws' cursor room, the profiling ring on or off (its slots at random,
// sometimes full), every present mode the runtime knows (and others now and then: declined), the waits on or off.
template <bool kRecords>
struct SwapPacketCase {
  static bool Native(PPCContext& ctx, uint8_t* base) { return d3d_draw::SwapPacket(ctx, base, SelfTestMemory(), kRecords); }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    std::mt19937_64& rng = *s.rng;
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, cursor);
    Put32(s, s.device + l.command_cursor, cursor);
    Put32(s, s.device + l.command_limit, s.scratch + 0x30000);
    Put32(s, s.device + l.command_end, s.scratch + 0x2F000);
    Put32(s, s.device + l.fence_scratch, uint32_t(rng()));
    Put32(s, s.device + l.blend_flags, uint32_t(rng()));
    const uint32_t modes[] = {0, 1, 2, 4, 0x80000000u, 3, uint32_t(rng())};
    Put32(s, s.device + l.present_mode, modes[rng() % 16 == 0 ? 5 + rng() % 2 : rng() % 5]);
    Put32(s, s.device + l.mark_mode, rng() % 2 ? 2 : uint32_t(rng() % 4));
    Put32(s, s.device + l.mark_ring, s.scratch + 0x7F00);
    Put32(s, s.device + l.mark_read, uint32_t(rng() % 4)), Put32(s, s.device + l.mark_write, uint32_t(rng() % 4));
    s.Host(s.device + l.query_flags)[0] = uint8_t(rng());
    s.Host(s.device + l.tiling_options)[0] = uint8_t(rng());
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 2;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// D3DResource_AddRef / D3DResource_Release (d3d_draw.h): a chain of 1 to 4 resources in the scratch, each a type-4
// resource holding its parent or not, counts at random (0, 1, 2, 0xFFFFFFFF and the like). Release never takes the
// resource asked for to 0, not even over the timed calls in a row on the same inputs: its count starts at 0, at
// 0xFFFFFFFF or at 2^24 or more. At 0 it is destroyed through the title's function, which must not run on the scratch
// (it corrupted the title's heap once); the unit test covers that path with its own destroy.
template <bool kRelease>
struct ResourceRefCountCase {
  static bool Native(PPCContext& ctx, uint8_t* base) {
    return kRelease ? d3d_draw::ResourceRelease(ctx, base, SelfTestMemory()) : d3d_draw::ResourceAddRef(ctx, SelfTestMemory());
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    static constexpr uint32_t kCounts[] = {0u, 1u, 1u, 2u, 3u, 7u, 0xFFFFFFFFu};
    const uint32_t length = 1 + uint32_t(rng() % 4);
    uint32_t chain[4];
    for (uint32_t i = 0; i < length; ++i) chain[i] = s.scratch + 0x1000 * (i + 1) + 32 * uint32_t(rng() % 64);
    for (uint32_t i = 0; i < length; ++i) {
      const bool holds = i + 1 < length && rng() % 4;
      const uint32_t type = holds || rng() % 2 ? 4 : uint32_t(rng() % 16);
      Put32(s, chain[i], (uint32_t(rng()) & ~0x4000000Fu) | type | (holds ? 0x40000000u : 0));
      uint32_t count = kCounts[rng() % 7];
      if (kRelease && i == 0 && count != 0 && count != 0xFFFFFFFFu) count = (1u << 24) + uint32_t(rng() % (1u << 30));
      Put32(s, chain[i] + 4, count);
      Put32(s, chain[i] + 24, holds ? chain[i + 1] : uint32_t(rng()));
    }
    ctx.r3.u64 = chain[0];
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = nullptr;
};

// D3DVertexBuffer_Unlock (any360/xdk/d3d.h): a vertex buffer in the scratch, its lock field (bits 8-11 of its first
// word) at 1 to 3 or any value, its locked lines none or a range, bit 21 on or off, its data address (+24) in the
// scratch (the title's unlock writes back the lines' range there: dcbf, nothing in recompiled code).
// A title registers it as State<xdk::d3d_state::VertexBufferUnlock, VertexBufferUnlocks>.
struct VertexBufferUnlocks {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t buffer = s.scratch + 0x1000 + 32 * uint32_t(rng() % 64);
    const uint32_t field = rng() % 4 ? 1 + uint32_t(rng() % 3) : uint32_t(rng() % 16);
    Put32(s, buffer, (uint32_t(rng()) & ~0xF00u) | field << 8);
    const uint32_t first = uint32_t(rng() % 32), end = first + 1 + uint32_t(rng() % 32);
    Put32(s, buffer + 20, rng() % 4 ? first << 16 | end : 0xFFFF0000u);
    Put32(s, buffer + 24, s.scratch + 0x4000);
    ctx.r3.u64 = buffer;
  }
};

// A fence (sub_826BB5C8): the cursor in the scratch, every flag shape, the value, the two words, the device's
// counter address at random. PM4: the cursor back compared; records: through the canonical list (its length).
template <bool kRecords>
struct FenceCase {
  static bool Native(PPCContext& ctx, uint8_t*) { return d3d_draw::Fence(ctx, SelfTestMemory(), kRecords); }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    std::mt19937_64& rng = *s.rng;
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, cursor);
    Put32(s, s.device + l.fence_scratch, uint32_t(rng()));
    s.Host(s.device + l.tiling_options)[0] = uint8_t(rng());
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = cursor;
    ctx.r5.u64 = uint32_t(rng() % 8) | (rng() % 2 ? uint32_t(rng() % 64) << 24 : 0) | (uint32_t(rng()) & 0xC0FFFFF8u);
    ctx.r6.u64 = uint32_t(rng()), ctx.r7.u64 = uint32_t(rng());
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = kRecords ? &NoRegisterDiffers : nullptr;
  static void Normalize(CallSetup& s, PPCContext& after) {
    if constexpr (kRecords) CanonicalCommands(s, after.r3.u32);
  }
};

// A segment's end packets (sub_826BB0C0): the cursor, the scratch (in the scratch area, now and then over the
// words), the counter and the words beside them at random, the scratch written at once or not.
template <bool kRecords>
struct SegmentEndCase {
  static bool Native(PPCContext& ctx, uint8_t*) {
    return d3d_draw::SegmentEnd(ctx, SelfTestMemory(), xdk::g_d3d_layout, xdk::g_d3d_ring_extent);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    const uint32_t at = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    const uint32_t scratch = !kRecords && rng() % 8 == 0 ? at + 4 * uint32_t(rng() % 14) : s.scratch + 0x8000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, at - 4);  // the words' start, for CanonicalCommands
    Put32(s, s.device + l.gpu_done_frame, scratch);
    Put32(s, s.device + l.capture_interface, rng() % 3 == 0 ? uint32_t(rng()) : 0);
    s.Host(s.device + l.query_flags)[0] = uint8_t(rng());
    Put32(s, s.device + l.segment_word, uint32_t(rng()));
    Put32(s, s.device + l.command_cursor, uint32_t(rng()) & ~3u);
    Put32(s, s.device + l.segment_counter, uint32_t(rng()));
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = at;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = kRecords ? &NoRegisterDiffers : nullptr;
  static void Normalize(CallSetup& s, PPCContext& after) {
    if constexpr (kRecords) CanonicalCommands(s, after.r3.u32 - 4);  // r3 past the words, the cursor their last
  }
};

// A segment chained after the pending ones (sub_826BA5C8): the chain, the header and the last link in the scratch,
// now and then over each other; the dwords and the tag at random.
struct ChainSegmentCase {
  static bool Native(PPCContext& ctx, uint8_t*) { return d3d_draw::ChainSegment(ctx, SelfTestMemory()); }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t header = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    const uint32_t chain = rng() % 8 == 0 ? header + 4 * uint32_t(rng() % 4) : s.scratch + 0x9000 + 4 * uint32_t(rng() % 16);
    const uint32_t link = rng() % 8 == 0 ? header + 4 * uint32_t(rng() % 4) : s.scratch + 0xA000 + 4 * uint32_t(rng() % 64);
    Put32(s, chain + 8, link);
    ctx.r3.u64 = chain;
    ctx.r4.u64 = header;
    ctx.r5.u64 = uint32_t(rng()), ctx.r6.u64 = uint32_t(rng());
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = nullptr;
  static void Normalize(CallSetup&, PPCContext&) {}
};

// A recorded command buffer's replay (sub_826C3750): the draws' device and dirty groups as the helpers' draw case
// makes them, a buffer in the scratch (its masks, 1-3 segment nodes of 1-4 segments, 0-2 resource nodes with
// objects there, a fence now and then, its flags at random: room only, occlusion predication, bins back), the
// device's two lists with room, its tiling and predicate words at random, a bin select or none. A buffer that only
// makes room runs the title's make_room (sub_826BB408) on the device copy, whose ring, pending chain, recording list
// (+13000) and GPU fence are the title's own: the copy says its segment allocation failed and its frame's wait is
// done (+10813 bits 6 and 2, read only by make_room and its callees here), so that make_room only rounds the cursor
// in the scratch. Without them it ended the scratch's segment into the title's real ring (the GPU read random words
// and the title stopped: the case hung) or into the recording's list, and could wait on a fence that never moves.
// No shaders bound on the copy (+12412, +12416): the title's shader helper (both sides call it) links the bound vertex
// and pixel shaders in their own objects, the title's memory, not put back between the two sides; when the copy was
// taken with shaders bound, the replacement found the link the original had just made and wrote a word more.
template <bool kRecords>
struct ReplayCase {
  static bool Native(PPCContext& ctx, uint8_t* base) {
    return d3d_draw::ReplayCommandBuffer(ctx, base, SelfTestMemory(), kRecords);
  }
  // Records: the +12960 list's entry (the address of the bin select's value, which records before it move) compared
  // by what it points at: a SET_BIN_SELECT_HI's value, or something else.
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) {
      const uint32_t entry = s.scratch + 0xB000, mark = Get32(s, entry);
      if (mark >= s.scratch + 4 && mark < s.scratch + 0x30000)
        Put32(s, entry, Get32(s, mark - 4) == 0xC0006300u ? Get32(s, mark) : 0xFFFFFFFFu);
      CanonicalCommands(s);
    }
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    DrawIndexed<false, true>::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    const uint32_t buffer = s.scratch + 0xA000;
    const auto mask = [&] { return rng() % 3 == 0 ? ~uint64_t(0) : RandomMask(rng); };
    for (uint32_t k = 0; k < 5; ++k) Put64(s, buffer + 24 + 8 * k, mask()), Put64(s, buffer + 64 + 8 * k, rng());
    if (rng() % 2) Put64(s, buffer + 96, rng() | uint64_t(7) << 46);  // the viewport kept
    Put32(s, buffer + 108, (uint32_t(rng()) & ~0x860u) | (rng() % 16 == 0 ? 0x20u : 0) | (rng() % 3 == 0 ? 0x800u : 0) |
                               (rng() % 2 ? 0x40u : 0));
    // The segments: nodes at +0x100 on, 0x40 apart.
    const uint32_t nodes = 1 + uint32_t(rng() % 3);
    for (uint32_t n = 0; n < nodes; ++n) {
      const uint32_t node = buffer + 0x100 + 0x40 * n, count = 1 + uint32_t(rng() % 4);
      Put32(s, node, n + 1 < nodes ? node + 0x40 : 0);
      Put32(s, node + 4, count);
      for (uint32_t i = 0; i < count; ++i)
        Put32(s, node + 8 + 8 * i, uint32_t(rng())), Put32(s, node + 12 + 8 * i, uint32_t(rng() % 0x10000));
    }
    Put32(s, buffer + 116, buffer + 0x100);
    // The resources: nodes at +0x200, objects at +0x400 on.
    const uint32_t resources = uint32_t(rng() % 3);
    for (uint32_t n = 0; n < resources; ++n) {
      const uint32_t node = buffer + 0x200 + 0x80 * n, count = uint32_t(rng() % 6);
      Put32(s, node, n + 1 < resources ? node + 0x80 : 0);
      Put32(s, node + 4, (uint32_t(rng()) & 0x80000000u) | count);
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t object = rng() % 6 == 0 ? 0 : buffer + 0x400 + 0x20 * (8 * n + i);
        Put32(s, node + 8 + 8 * i, (object >> 2) | (rng() % 2 ? 0x40000000u : 0));
        Put32(s, node + 12 + 8 * i, uint32_t(rng()));
      }
    }
    Put32(s, buffer + 112, resources ? buffer + 0x200 : 0);
    Put32(s, buffer + 120, rng() % 2 ? uint32_t(rng()) : 0);
    Put32(s, buffer + 8, rng() % 4 == 0 ? Get32(s, s.device + l.resource_fence) : uint32_t(rng()));
    // The device: its lists with room, the tile recording's struct, the words the replay reads.
    for (const uint32_t list : {l.tile_lists[0], l.tile_lists[1]}) {
      const uint32_t block = s.scratch + (list == l.tile_lists[0] ? 0xB000 : 0xB400);
      Put32(s, s.device + list + 8, block), Put32(s, s.device + list + 12, block + 0x200);
    }
    Put32(s, s.device + l.segment, s.scratch + 0x7000);
    Put32(s, s.device + l.bin_mask_set, rng() % 4 == 0 ? uint32_t(rng()) & 0x0000FF01u : uint32_t(rng() % 2));
    uint8_t& tiling = s.Host(s.device + l.tiling_flags)[0];
    tiling = uint8_t((tiling & ~(l.recording_mask | l.tiled_match_mask | l.query_mask)) |
                     (rng() % 4 == 0 ? uint32_t(l.recording_mask) : 0u) | (rng() % 2 ? uint32_t(l.tiled_match_mask) : 0u) |
                     (rng() % 3 == 0 ? uint32_t(l.query_mask) : 0u));
    s.Host(s.device + l.query_flags)[0] |= uint8_t(l.no_segment_mask | l.direct_scratch_mask);
    Put32(s, s.device + l.pixel_shader, 0), Put32(s, s.device + l.vertex_shader, 0);
    ctx.r4.u64 = buffer;
    ctx.r5.u64 = rng() % 2 ? 0 : uint32_t(rng());
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
};

// The resolve (d3d_draw.h): the draws' device with an allocator segment in the scratch (the copy's rect vertices),
// a destination texture made in the scratch (format, pitch, size, tiling, endianness, kind), level and slice 0, the
// source rect, point and clear color given or not, the color and depth clears after the copy one call in eight each,
// the caller's two stack arguments set.
template <bool kRecords>
struct ResolveCase {
  static bool Native(PPCContext& ctx, uint8_t* base) { return d3d_draw::Resolve(ctx, base, SelfTestMemory(), kRecords); }
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    DrawIndexed<false>::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    const uint32_t segment = s.scratch + 0x7000;
    Put32(s, s.device + l.segment, segment);
    Put32(s, segment + 152, 1);
    Put32(s, s.device + l.segment_top, s.scratch + 0x2E000);
    s.Host(s.device + l.query_flags)[0] &= uint8_t(~l.no_segment_mask);
    const uint32_t texture = s.scratch + 0x6400;
    Put32(s, texture + 28, (uint32_t(1 + rng() % 64) << 22) | (uint32_t(rng() % 4) << 2));
    Put32(s, texture + 32, (s.scratch & 0xFFFFF000u) | uint32_t(rng() % 64) | (uint32_t(rng() % 4) << 6));
    Put32(s, texture + 36, uint32_t(rng() % 1280) | (uint32_t(rng() % 720) << 13));
    Put32(s, texture + 40, uint32_t(rng()));
    Put32(s, texture + 48, uint32_t(rng() % 4) << 9);
    uint32_t flags = uint32_t(rng() % 5);
    const uint32_t surface = flags == 4 ? Get32(s, s.device + (l.surfaces + 16)) : Get32(s, s.device + l.surfaces + 4 * flags);
    if (rng() % 2 || !surface) flags |= uint32_t(1 + rng() % 7) << 4;
    if (rng() % 8 == 0) flags |= 0x100;
    if (rng() % 8 == 0) flags |= 0x200;
    if (rng() % 4 == 0) flags |= 0x2000;
    flags |= uint32_t(rng() % 64) << 26;
    const uint32_t rect = s.scratch + 0x6500, point = s.scratch + 0x6520, colors = s.scratch + 0x6540;
    Put32(s, rect, uint32_t(rng() % 640)), Put32(s, rect + 4, uint32_t(rng() % 360));
    Put32(s, rect + 8, uint32_t(640 + rng() % 640)), Put32(s, rect + 12, uint32_t(360 + rng() % 360));
    Put32(s, point, uint32_t(rng() % 64)), Put32(s, point + 4, uint32_t(rng() % 64));
    // The tenth argument: a surface for the clears or 0 (the destination texture made here as one).
    Put32(s, s.stack + 92, uint32_t(rng() % 256)), Put32(s, s.stack + 100, rng() % 2 ? 0 : texture);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = flags;
    ctx.r5.u64 = rng() % 3 ? rect : 0;
    ctx.r6.u64 = texture;
    ctx.r7.u64 = rng() % 2 ? point : 0;
    // Level and slice 0: the runtime's level helper (the other levels' geometry) follows the texture's fields, which a
    // texture made here does not fill as a real one does. That path calls the helper with the same arguments.
    ctx.r8.u64 = 0, ctx.r9.u64 = 0;
    ctx.r10.u64 = rng() % 2 ? colors : 0;
    ctx.f1.f64 = double(rng() % 1000) / 1000.0;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
};

// The draws' fetch-constant and wait-group helpers (d3d_draw.h): the device copy's command buffer in the scratch (its
// start in the scratch's first word), every pointer alignment, masks of every shape (never 0).
template <bool kRecords, bool kWait>
struct GroupHelper {
  static bool Native(PPCContext& ctx, uint8_t*) {
    return kWait ? d3d_draw::FlushWaitGroup(ctx, SelfTestMemory(), kRecords)
                 : d3d_draw::FlushFetchConstants(ctx, SelfTestMemory(), kRecords);
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    std::mt19937_64& rng = *s.rng;
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, cursor);
    Put32(s, s.device + l.command_cursor, cursor);
    Put32(s, s.device + l.command_limit, s.scratch + 0x30000);
    Put32(s, s.device + l.command_end, s.scratch + 0x2F000);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = RandomMask(rng);
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// The draws' state helper (d3d_draw.h): every path (tiled or not, the five words matching or not, every +11572 mode,
// 1-4 tiles mostly, up to 19), random values, r3 (the bits left) compared.
template <bool kRecords>
struct StateHelper {
  static bool Native(PPCContext& ctx, uint8_t*) { return d3d_draw::FlushState(ctx, SelfTestMemory(), kRecords); }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    l.NeedReferenceDirty();
    std::mt19937_64& rng = *s.rng;
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, cursor);
    Put32(s, s.device + l.command_cursor, cursor);
    Put32(s, s.device + l.command_limit, s.scratch + 0x30000);
    Put32(s, s.device + l.command_end, s.scratch + 0x2F000);
    s.Host(s.device + l.tiling_options)[0] = uint8_t(rng());
    s.Host(s.device + l.tiling_flags)[0] = uint8_t(rng());
    for (uint32_t k = 0; k < 5; ++k) {
      const uint32_t want = rng() % 3 == 0 ? 0 : uint32_t(rng() % 4);
      Put32(s, s.device + l.surfaces + 4 * k, want);
      Put32(s, s.device + l.tiled_surfaces + 4 * k, rng() % 4 ? want : uint32_t(rng() % 4));
    }
    Put32(s, s.device + l.tile_count, rng() % 16 == 0 ? uint32_t(rng() % 20) : 1 + uint32_t(rng() % 4));
    for (uint32_t i = 0; i < 16; ++i) Put32(s, s.device + l.tile_values + 4 * i, uint32_t(rng()));
    for (uint32_t at : std::initializer_list<uint32_t>{l.blend_flags, l.tile_bins, l.tile_bins + 4, l.surface_info,
                                                       l.tiling_hiz_height, l.color_mask})
      Put32(s, s.device + at, uint32_t(rng()));
    const auto some = [&](uint64_t v) { return v | (rng() % 2 ? uint64_t(1) << 57 : 0) | (rng() % 2 ? uint64_t(1) << 37 : 0); };
    Put64(s, s.device + l.state_busy, some(rng() % 2 ? rng() : 0));
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = some(rng() % 2 ? rng() : 0) | (rng() % 4 ? 0x100 : 0);
    ctx.r5.u64 = rng();
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = nullptr;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// The draws' shader helper (d3d_draw.h): a vertex and a pixel shader built in the scratch (their parts, constant
// lists and microcode entries at random, the interpolators matching or not), every device field the helper reads at
// random, no pixel shader a third of the time, no vertex shader now and then. The calls that would patch or link the
// shaders (sub_826C6B00, sub_826C68E0: they write the title's shaders, its shader counter, and allocate) are kept
// from happening: their dirty bits cleared, or +11540 zeroed.
// The occlusion query helper (sub_826C05C8): a query in the scratch with 0-5 tiles mostly, up to 19 (over 16 the
// native declines), its buffers anywhere, either slot.
template <bool kRecords>
struct OcclusionHelper {
  static bool Native(PPCContext& ctx, uint8_t*) { return d3d_draw::QueryOcclusion(ctx, SelfTestMemory(), kRecords); }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    std::mt19937_64& rng = *s.rng;
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, cursor);
    Put32(s, s.device + l.command_cursor, cursor);
    Put32(s, s.device + l.command_limit, s.scratch + 0x30000);
    Put32(s, s.device + l.command_end, s.scratch + 0x2F000);
    const uint32_t query = s.scratch + 0x3000;
    Put32(s, query + 144, rng() % 8 == 0 ? uint32_t(rng() % 20) : uint32_t(rng() % 6));
    for (uint32_t at : std::initializer_list<uint32_t>{l.tile_bins, l.tile_bins + 4}) Put32(s, s.device + at, uint32_t(rng()));
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = query;
    ctx.r5.u64 = rng() % 2;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// The recording buffer's append (xdk::D3dBufferAppend): r3 the buffer {+0 data, +4 used, +8 capacity, +12 most used,
// +16 error}, r4 the source (0: nothing to copy), r5 the bytes. The buffer, the destination and the source are apart in
// the scratch (the native declines overlaps): copies that fit, a capacity of 0 (counting only), one exactly full, one a
// byte short (the error), no source; r3 compared.
struct BufferAppend {
  static bool Native(PPCContext& ctx, uint8_t*) {
    uint32_t r3;
    if (!any360::xdk::D3dBufferAppend(SelfTestMemory(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, r3)) return false;
    ctx.r3.u64 = r3;
    return true;
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t buffer = s.scratch + 0x40 + 4 * uint32_t(rng() % 16);
    const uint32_t data = s.scratch + 0x1000 + uint32_t(rng() % 16);
    const uint32_t used = rng() % 4 == 0 ? 0 : uint32_t(rng() % 0x10000);
    uint32_t bytes = 0;
    switch (rng() % 4) {
      case 0: bytes = uint32_t(rng() % 16); break;
      case 1: bytes = uint32_t(rng() % 256); break;
      case 2: bytes = uint32_t(rng() % 4096); break;
      default: bytes = uint32_t(rng() % 0x8000); break;
    }
    uint32_t capacity = 0;
    switch (rng() % 6) {
      case 0: capacity = 0; break;
      case 1: capacity = used + bytes; break;
      case 2: capacity = used + bytes ? used + bytes - 1 : 0; break;
      case 3: capacity = uint32_t(rng() % 0x20000); break;
      default: capacity = 0x20000; break;
    }
    uint32_t most = 0;
    switch (rng() % 3) {
      case 0: most = used; break;
      case 1: most = used + bytes + uint32_t(rng() % 64); break;
      default: most = uint32_t(rng() % 0x20000); break;
    }
    Put32(s, buffer + 0, data);
    Put32(s, buffer + 4, used);
    Put32(s, buffer + 8, capacity);
    Put32(s, buffer + 12, most);
    Put32(s, buffer + 16, rng() % 2 ? 0 : uint32_t(rng()));
    ctx.r3.u64 = buffer;
    ctx.r4.u64 = rng() % 8 == 0 ? 0 : s.scratch + 0x20000 + uint32_t(rng() % 0x1000);
    ctx.r5.u64 = bytes;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = nullptr;
};

// The vertex fetch patcher's inputs (sub_826C6010): the fetch count and list of the shader's part `which` (list words:
// the destination index below `indexes`, usage keys in 0-3, group bits half the time) and the patch set's elements
// (state offsets under 200, keys in 0-3).
inline void PutFetchInputs(CallSetup& s, std::mt19937_64& rng, uint32_t vs, uint32_t which, uint32_t patch,
                           uint32_t indexes) {
  const uint32_t part = vs + Get32(s, vs + 896 + 8 * which) + 872;
  const uint32_t n = uint32_t(rng() % 31), list_offset = uint32_t(rng() % 4);
  Put32(s, part + 24, list_offset);
  Put32(s, part + 28, n);
  for (uint32_t k = 0; k < n; ++k) {
    const uint32_t groups = rng() % 2 ? 0 : uint32_t(rng() % 4) << 20;
    Put32(s, part + 4 * (list_offset + 9) + 4 * k,
          (uint32_t(rng()) & 0xFFC00000u) | groups | uint32_t(rng() % 4) << 16 | uint32_t(rng() % 4) << 12 |
              uint32_t(rng() % indexes));
  }
  const uint32_t count = uint32_t(rng() % 9);
  Put32(s, patch + 24, count);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t e = patch + 52 + 12 * i;
    Put32(s, e, uint32_t(rng() % 200) << 16 | uint32_t(rng() & 0xFFFF));
    Put32(s, e + 4, uint32_t(rng()));
    Put32(s, e + 8, uint32_t(rng() % 4) << 16 | uint32_t(rng() % 4) << 8 | (uint32_t(rng()) & 0xFF0000FFu));
  }
}
// The shaders' link's inputs (sub_826C67A0): the vertex shader's part (after its fetch list: 0-8 outputs, semantics
// ascending, each with a list of 1-3 export instructions below `entries`) and the pixel shader's (0 to as many inputs
// as outputs, their semantics among the outputs', ascending), each's no-link bit now and then. `counts`, `first`: the
// counts' word and the outputs' first word in the title's parts (d3d_draw.h ShaderPartForm).
inline void PutLinkInputs(CallSetup& s, std::mt19937_64& rng, uint32_t part, uint32_t pixel, uint32_t entries,
                          uint32_t counts = 20, uint32_t first = 9) {
  const uint32_t outputs = uint32_t(rng() % 9), words = Get32(s, part + 28) + Get32(s, part + 24) + first;
  Put32(s, part + counts, (uint32_t(rng()) & ~0x403E0u) | outputs << 5 | (rng() % 16 == 0 ? 0x40000u : 0));
  uint32_t semantics[8], semantic = uint32_t(rng() % 3);
  for (uint32_t i = 0; i < outputs; ++i, semantic += 1 + uint32_t(rng() % 3)) {
    semantics[i] = semantic;
    Put32(s, part + 4 * (words + i), (uint32_t(rng()) & 0xF000F000u) | (3 * i) << 16 | uint32_t(rng() % 16) << 8 | semantic);
    const uint32_t n = 1 + uint32_t(rng() % 3);
    for (uint32_t k = 0; k < n; ++k)
      Put32(s, part + 4 * (words + outputs + 3 * i + k),
            (uint32_t(rng()) & 0xFFFFE000u) | (k + 1 == n ? 0x1000u : 0) | uint32_t(rng() % entries));
  }
  if (!pixel) return;
  uint32_t inputs = 0;
  for (uint32_t i = 0; i < outputs; ++i)
    if (rng() % 2) Put32(s, pixel + 32 + 4 * inputs++, (uint32_t(rng()) & 0xFFFFF000u) | uint32_t(rng() % 16) << 8 | semantics[i]);
  Put32(s, pixel + counts, (uint32_t(rng()) & ~0x203FFu) | inputs << 5 | uint32_t(rng() % 16) | (rng() % 16 == 0 ? 0x20000u : 0));
}
// D3D_LinkShaders on its own, the parameters those of the title's bind (d3d_draw.h LinkShadersWith): the parts in the
// scratch (the low 3 bits of the vertex part's no-link byte 7 one call in 8; byte 8 where the title's code tests none),
// the copy there (64 instructions), the program word there.
template <uint32_t kFirst, uint32_t kNoLinkByte, uint32_t kCounts, uint32_t kOutputs>
struct ShaderLinkWith {
  static constexpr uint32_t kByte = kNoLinkByte == d3d_draw::kNoLinkByteUnread ? 8 : kNoLinkByte;
  static_assert(kByte % 4 == 0, "the byte is a word's first");
  static bool Native(PPCContext& ctx, uint8_t*) {
    return d3d_draw::LinkShaders<kFirst, d3d_draw::ShaderPartForm{kNoLinkByte, kCounts, kOutputs}>(ctx, SelfTestMemory());
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t part = s.scratch + 0x2000, pixel = s.scratch + 0x5000;
    Put32(s, part + 24, uint32_t(rng() % 4)), Put32(s, part + 28, uint32_t(rng() % 8));
    Put32(s, part + kByte, (Get32(s, part + kByte) & 0xF8FFFFFFu) | uint32_t(rng() % 8 == 0 ? 7 : rng() % 7) << 24);
    const bool has_pixel = rng() % 4 != 0;
    PutLinkInputs(s, rng, part, has_pixel ? pixel : 0, 64, kCounts, kOutputs);
    ctx.r3.u64 = s.device;
    (kFirst == 4 ? ctx.r4 : ctx.r3).u64 = part;
    (kFirst == 4 ? ctx.r5 : ctx.r4).u64 = s.scratch + 0x9000;
    (kFirst == 4 ? ctx.r6 : ctx.r5).u64 = s.scratch + 0x7F00;
    (kFirst == 4 ? ctx.r7 : ctx.r6).u64 = has_pixel ? pixel : 0;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
};
using ShaderLink = ShaderLinkWith<3, 8, 20, 9>;

// sub_826C6010 on its own: a shader and a patch set in the scratch, the destination there.
struct FetchPatch {
  static bool Native(PPCContext& ctx, uint8_t*) { return d3d_draw::PatchVertexFetches(ctx, SelfTestMemory()); }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    std::mt19937_64& rng = *s.rng;
    const uint32_t vs = s.scratch + 0x2000, patch = s.scratch + 0x7000, which = uint32_t(rng() % 2);
    Put32(s, vs + 896, 0x500);
    Put32(s, vs + 904, 0x600);
    PutFetchInputs(s, rng, vs, which, patch, 64);
    ctx.r3.u64 = vs;
    ctx.r4.u64 = s.scratch + 0x9000;
    ctx.r5.u64 = patch;
    ctx.r6.u64 = s.device + l.stream_stride;
    ctx.r7.u64 = which;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
};

// The shader flush, `kForm` the title's build of it (ShaderHelperWith: the parameters of its FlushShadersWith).
template <bool kRecords, d3d_draw::detail::FlushForm kForm = d3d_draw::detail::FlushForm{}>
struct ShaderHelper {
  static bool Native(PPCContext& ctx, uint8_t* base) {
    return d3d_draw::FlushShaders<kForm>(ctx, base, SelfTestMemory(), kRecords);
  }
  // A constant list at `at`, its values within 0x2100 bytes of the data's base (a title's hook reads them).
  static void List(CallSetup& s, std::mt19937_64& rng, uint32_t at) {
    const uint32_t n = uint32_t(rng() % 5);
    Put32(s, at + 16, 8 * n + (rng() % 4 == 0 ? 8 : 0));
    for (uint32_t i = 0; i <= n; ++i) {
      const uint32_t dwords = rng() % 16 == 0 ? 0 : 1 + uint32_t(rng() % 64);
      Put32(s, at + 20 + 8 * i, uint32_t(rng() % 0x400) << 16 | dwords);
      Put32(s, at + 24 + 8 * i, 4 * uint32_t(rng() % 0x800));
    }
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    l.NeedReferenceDirty();
    std::mt19937_64& rng = *s.rng;
    // "Microcode" for a copy into the command buffer, read only: the page of the title's command buffer its device
    // was writing (physical memory, as shaders are), looked up at the case's first call (the device copy as the
    // title's).
    static uint32_t real_code = 0, real_bytes = 0;
    static bool looked = false;
    if (!looked) {
      looked = true;
      const uint32_t page = PointerAt(s, l.command_cursor) & ~0xFFFu;
      if (page >= 0xA0000000u && any360::xdk::IsPlainMemory(page, 0x600)) real_code = page, real_bytes = 0x600;
    }
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, cursor);
    Put32(s, s.device + l.command_cursor, cursor);
    Put32(s, s.device + l.command_limit, s.scratch + 0x30000);
    Put32(s, s.device + l.command_end, s.scratch + 0x2F000);
    const uint32_t vs = s.scratch + 0x2000, ps = s.scratch + 0x5000;
    Put32(s, vs + 32, s.scratch + 0x8000);
    Put32(s, ps + 24, s.scratch + 0x8000);
    Put32(s, vs + 892, rng() % 4 ? 0x400 - 872 : 0);
    Put32(s, vs + 896, 0x500);
    Put32(s, vs + 904, 0x600);
    List(s, rng, vs + 0x400);
    Put32(s, ps + 60, rng() % 4 ? 0x300 - 40 : 0);
    Put32(s, ps + 64, 0x100);
    List(s, rng, ps + 0x300);
    const bool has_ps = rng() % 3 != 0, has_vs = rng() % 16 != 0;
    Put32(s, s.device + l.vertex_shader, has_vs ? vs : 0);
    Put32(s, s.device + l.pixel_shader, has_ps ? ps : 0);
    const uint32_t pixel_mask = uint32_t(rng());
    Put32(s, ps + 0x100 + 40 + 20, pixel_mask);
    for (uint32_t part : {vs + 0x500 + 872, vs + 0x600 + 872})
      Put32(s, part + 20, rng() % 2 ? (has_ps ? pixel_mask : pixel_mask & ~0x1Fu) : uint32_t(rng()));
    for (uint32_t at : std::initializer_list<uint32_t>{l.color_control, l.tile_bins, l.tile_bins + 4, l.blend_flags,
                                                       l.depth_control, l.depth_word})
      Put32(s, s.device + at, uint32_t(rng()));
    const uint32_t modes[] = {4, 5, uint32_t(rng() % 8)};
    const uint32_t interpolation = (uint32_t(rng()) & ~7u) | modes[rng() % 3];
    Put32(s, s.device + (l.depth_control + 4 * 8), interpolation);
    Put32(s, s.device + l.shader_interpolation, rng() % 2 ? (interpolation & ~7u) | (rng() % 2 ? 5 : interpolation & 7) : uint32_t(rng()));
    for (uint32_t at : {l.tiling_flags, l.shader_flags, l.depth_flags}) s.Host(s.device + at)[0] = uint8_t(rng());
    Put32(s, s.device + l.index_buffer, rng() % 2 ? uint32_t(rng()) : 0);
    uint64_t bits = (rng() & ~uint64_t(0x1E0008)) | uint64_t(rng() % 16) << 17 | uint64_t(rng() % 2) << 3;
    if (has_vs) {
      const uint32_t part = (!has_ps && (Get32(s, vs + 872) & 0x20)) ? vs + 0x600 + 872 : vs + 0x500 + 872;
      uint64_t will = bits | ((bits & 0x20000) ? 0x100 : 0);
      const uint32_t mode = interpolation & 7;
      if (!has_ps && mode != 5) will |= 0x80008;
      if (has_ps && (will & 0x100000) && mode != 4) will |= 0x80008;
      const uint32_t mismatch = has_ps ? (pixel_mask ^ Get32(s, part + 20)) & 0x7FFFFu : Get32(s, part + 20) & 0x1Fu;
      const bool linked = (s.Host(s.device + l.shader_flags)[0] & l.shader_flag_mask) || mismatch;
      if (linked && (will & 0x180000) && real_bytes && rng() % 2) {
        // The link path: a copy of "microcode" linked and patched (a patch set, the fetches, the link's inputs).
        const uint32_t which = (!has_ps && (Get32(s, vs + 872) & 0x20)) ? 1 : 0;
        const uint32_t patch = s.scratch + 0x7000, entry = vs + Get32(s, vs + 896 + 8 * which);
        Put32(s, s.device + l.index_buffer, patch);
        Put32(s, entry + 872, real_code - Get32(s, vs + 32));
        Put32(s, entry + 876, real_bytes);
        PutFetchInputs(s, rng, vs, which, patch, std::min<uint32_t>(real_bytes / 12, 64));
        if (mismatch) {
          PutLinkInputs(s, rng, part, has_ps ? ps + 0x100 + 40 : 0, std::min<uint32_t>(real_bytes / 12, 64));
          // The counts live in the interpolator masks: kept differing (else the runtime would take another path).
          const uint32_t mine = Get32(s, part + 20);
          if (has_ps && !((mine ^ Get32(s, ps + 0x100 + 40 + 20)) & 0x7FFFFu)) Put32(s, part + 20, mine ^ 0x400u);
          if (!has_ps && !(mine & 0x1Fu)) Put32(s, part + 20, mine | 1u);
        }
      } else if (linked && (will & 0x180000)) {
        bits &= ~uint64_t(0x180000);
        if (!has_ps) Put32(s, s.device + (l.depth_control + 4 * 8), (interpolation & ~7u) | 5);
      } else if (!linked && (will & 0x80000) && !(Get32(s, vs + 872) & 0x40)) {
        // The patched copies' path: no link (+10812 bit 7), the first copy cached; the odd tiles' copy cached or
        // still read by the GPU (never one the runtime would patch).
        s.Host(s.device + l.tiling_flags)[0] &= uint8_t(~l.recording_mask);
        if (Get32(s, s.device + l.index_buffer)) {
          const uint32_t patch = s.scratch + 0x7000, done = s.scratch + 0x7100;
          Put32(s, s.device + l.index_buffer, patch);
          Put32(s, s.device + l.gpu_done_frame, done);
          const uint32_t now = uint32_t(rng());
          Put32(s, s.device + l.resource_fence, now);
          Put32(s, done, now - 100);
          const uint32_t which = (!has_ps && (Get32(s, vs + 872) & 0x20)) ? 1 : 0;
          const auto at64 = [&](uint32_t a) { return uint64_t(Get32(s, a)) << 32 | Get32(s, a + 4); };
          // The first copy busy now and then: the runtime patches a new one into the command buffer.
          const bool copy = real_bytes && rng() % 3 == 0;
          if (copy) {
            const uint32_t entry = vs + Get32(s, vs + 896 + 8 * which);
            Put32(s, entry + 872, real_code - Get32(s, vs + 32));
            Put32(s, entry + 876, real_bytes);
            PutFetchInputs(s, rng, vs, which, patch, std::min<uint32_t>(real_bytes / 12, 64));
          }
          for (uint32_t e : {vs, vs + 416}) {
            const bool busy = e != vs + 416 * which ? rng() % 3 == 0 : copy;
            Put32(s, e + 40, busy ? ~Get32(s, patch + 48) : Get32(s, patch + 48));
            Put64(s, e + 48, at64(s.device + l.stream_stride) ^ (rng() & ~at64(patch + 32)));
            Put64(s, e + 56, at64(s.device + (l.stream_stride + 8)) ^ (rng() & ~at64(patch + 40)));
            Put32(s, e + 64, busy ? now - uint32_t(rng() % 100) : uint32_t(rng()));
          }
        }
      }
    }
    if constexpr (kForm.tail) {
      // A shader with 0x10 in its flags stops the title when the hold word is 0.
      const bool hold = rng() % 2;
      Put32(s, s.device + kForm.hold, hold ? uint32_t(rng()) | 1 : 0);
      if (kForm.hold_state) Put32(s, s.device + kForm.hold_state, uint32_t(rng() % 3));
      if (!hold)
        for (uint32_t flags : {vs + 872, ps + 40}) Put32(s, flags, Get32(s, flags) & ~0x10u);
      Put32(s, s.device + l.surfaces, s.scratch + 0x7E00);
      Put32(s, s.device + l.color_info, uint32_t(rng()));
      for (uint32_t at : {l.tiling_options, l.query_flags}) s.Host(s.device + at)[0] = uint8_t(rng());
    }
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = bits;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = nullptr;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

template <bool kRecords, uint32_t kHold, uint32_t kHoldState>
using ShaderHelperWith = ShaderHelper<kRecords, d3d_draw::detail::FlushForm{true, kHold, kHoldState}>;

// The shaders' literal constants (sub_826C6A50): a list in the scratch (as the shader helper's), its data there.
template <bool kRecords>
struct ConstantListCase {
  static bool Native(PPCContext& ctx, uint8_t*) { return d3d_draw::ConstantList(ctx, SelfTestMemory(), kRecords); }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    const CaseLayout l = LayoutOf(s);
    std::mt19937_64& rng = *s.rng;
    const uint32_t cursor = s.scratch + 0x10000 + 4 * uint32_t(rng() % 64);
    Put32(s, s.scratch, cursor);
    Put32(s, s.device + l.command_cursor, cursor);
    Put32(s, s.device + l.command_limit, s.scratch + 0x30000);
    Put32(s, s.device + l.command_end, s.scratch + 0x2F000);
    const uint32_t part = s.scratch + 0x2000;
    Put32(s, part + 20, rng() % 8 ? 0x400 : 0);
    ShaderHelper<kRecords>::List(s, rng, part + 0x400);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = part;
    ctx.r5.u64 = s.scratch + 0x8000;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
  static void Normalize(CallSetup& s, PPCContext&) {
    if constexpr (kRecords) CanonicalCommands(s);
  }
};

// A runtime that takes room through a pair of the device: its function for the open segment, on the case's device. The
// copy of the title's holds the title's pair, whose context is the title's own device: the call would take room in the
// title's ring, a little more each time, then wait for a GPU that is never given it.
inline void RoomInSegment(CallSetup& s, const CaseLayout& l) {
  const any360::xdk::D3dAllocator& pair = xdk::d3d_state::g_allocator;
  if (!pair.at) return;
  if (!pair.segment) {
    l.Missing().allocator = true;
    return;
  }
  Put32(s, s.device + pair.at, pair.segment);
  Put32(s, s.device + pair.at + 4, s.device);
}
template <bool kRecords, bool kIndexed, bool kHelpers>
inline void BeginInputs(CallSetup& s, PPCContext& ctx) {
  const CaseLayout l = LayoutOf(s);
  DrawIndexed<kRecords, kHelpers>::Setup(s, ctx);
  std::mt19937_64& rng = *s.rng;
  const uint32_t segment = s.scratch + 0x7000;
  Put32(s, s.device + l.segment, segment);
  Put32(s, segment + 152, 1);
  Put32(s, s.device + l.segment_top, s.scratch + 0x2E000);
  Put32(s, s.device + l.begin_end, 0);
  RoomInSegment(s, l);
  uint8_t& flags = s.Host(s.device + l.query_flags)[0];
  flags = uint8_t(rng() % 8 == 0 ? flags | l.no_segment_mask : flags & ~l.no_segment_mask);
  if (kIndexed) {
    ctx.r5.u64 = uint32_t(rng());
    ctx.r6.u64 = 1 + rng() % 256;
    ctx.r7.u64 = 1 + rng() % 512;
    ctx.r8.u64 = rng() % 8;
    ctx.r9.u64 = 4 * (1 + rng() % 16);
    ctx.r10.u64 = s.scratch + 0x6000;
    Put32(s, s.stack + 84, s.scratch + 0x6004);
  } else {
    ctx.r5.u64 = 1 + rng() % 256;
    ctx.r6.u64 = 4 * (1 + rng() % 16);
  }
}
// Stream 0's stride as the vertex shader last had it: the call's, so that BeginVertices does not mark the shaders.
inline void KeepShaderStride(CallSetup& s, const CaseLayout& l, uint64_t stride) {
  s.Host(s.device + l.shader_stream_stride)[0] = uint8_t(stride >> 2);
}
template <bool kRecords, bool kIndexed>
void Begin<kRecords, kIndexed>::Setup(CallSetup& s, PPCContext& ctx) {
  const CaseLayout l = LayoutOf(s);
  BeginInputs<kRecords, kIndexed, true>(s, ctx);
  if (!ShaderHelperRuns(s, l)) KeepShaderStride(s, l, kIndexed ? ctx.r9.u64 : ctx.r6.u64);
}
inline void DrawUps::Setup(CallSetup& s, PPCContext& ctx) {
  const CaseLayout l = LayoutOf(s);
  BeginInputs<false, false, false>(s, ctx);
  std::mt19937_64& rng = *s.rng;
  KeepShaderStride(s, l, ctx.r6.u64);
  ctx.r7.u64 = ctx.r6.u64;
  if (rng() % 2) ctx.r5.u64 = 1 + rng() % 8;
  ctx.r6.u64 = s.scratch + 0x34000 + 4 * uint32_t(rng() % 64);
}
// The command buffer's small writers (xdk_natives.h, any360/xdk/d3d_buffer.h): the device's cursor in the scratch
// with room for every call (out of room the runtime makes room in the title's real buffer: never generated), the
// reservation's limit there too; open visibility queries 0-3 deep, ids 0-63 (any 64 bits now and then), flags and the
// abandon bit at random; constants of either shader, first registers 0-255, counts 1-32, both addresses in the
// scratch (now and then in the words the call writes).
struct CommandBufferRoom {
  static uint32_t Setup(CallSetup& s) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    const uint32_t cursor = s.scratch + 0x20000 + 4 * uint32_t(rng() % 1024);
    Put32(s, s.device + l.command_cursor, cursor);
    Put32(s, s.device + l.command_end, s.scratch + 0x30000);
    Put32(s, s.device + l.command_limit, s.scratch + 0x38000);
    return cursor;
  }
};
struct ReserveInputs {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    CommandBufferRoom::Setup(s);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = s.rng->operator()() % 4096;
  }
};
template <bool kEnd>
struct VizQueryInputs {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    CommandBufferRoom::Setup(s);
    s.Host(s.device + LayoutOf(s).viz_depth)[0] = uint8_t(kEnd ? 1 + rng() % 4 : rng() % 4);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = kEnd ? (rng() % 3 ? rng() & 1 : rng()) : (rng() % 8 ? rng() % 64 : rng());
    ctx.r5.u64 = rng() % 4 ? rng() & 1 : rng();
  }
};
struct ShaderConstantF4Inputs {
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const uint32_t cursor = CommandBufferRoom::Setup(s);
    const auto out = [&]() -> uint64_t {
      return rng() % 8 ? s.scratch + 0x100 + 4 * uint32_t(rng() % 64) : cursor + 4 * uint32_t(rng() % 8);
    };
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 2;
    ctx.r5.u64 = rng() % 256;
    ctx.r6.u64 = out(), ctx.r7.u64 = out();
    ctx.r8.u64 = 1 + rng() % 32;
  }
};
// SetPixelShaderConstantF: as SetShaderConstants.
struct PixelFloats {
  static void Setup(CallSetup& s, PPCContext& ctx) { SetShaderConstants::Setup(s, ctx); }
};
}  // namespace state

// EndVertices (xdk_natives.h D3dEndVertices): the title's end-of-vertices function `kTail` run where the runtime's
// code runs it; begin_end in the scratch, tiling_flags' byte random (both paths).
template <GuestFunction kTail>
struct EndVertices {
  static bool Native(PPCContext& ctx, uint8_t* base) {
    const int done = any360::xdk::D3dEndVertices(SelfTestMemory(), xdk::g_end_vertices, ctx.r3.u32);
    if (done == any360::xdk::kEndVerticesDoneTail) kTail(ctx, base);
    return done != any360::xdk::kEndVerticesDeclined;
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const CaseLayout l = LayoutOf(s);
    Put32(s, s.device + l.begin_end, s.scratch + 0x20000 + 4 * uint32_t(rng() % 4096));
    s.Host(s.device + l.tiling_flags)[0] = uint8_t(rng());
    ctx.r3.u64 = s.device;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = &NoRegisterDiffers;
};

// D3DDevice_CreateTexture (xdk_natives.h texture::CreateTexture) on the title's own allocator: both sides allocate,
// so each call is settled where it returns (Settle, on both sides, timed with them): the header's 52 bytes copied into
// the scratch with its memory's address bits cleared (+32 and +48 keep their low 12 bits), whether it has mip memory,
// then the header, its base memory and its mips given back through the title's free; r3 left 1 (made) or 0. Small
// textures of the formats and types the titles create. Registered with ANY360_D3D_TEXTURE_CASE.
template <const xdk::D3dTextureBuild* kBuild>
struct CreateTexture {
  static inline uint32_t g_scratch = 0;
  static void Settle(PPCContext& ctx, uint8_t* base) {
    const uint32_t header = ctx.r3.u32;
    if (!header) return;
    const any360::xdk::Memory& m = SelfTestMemory();
    uint8_t* to = m.Host(g_scratch);
    std::memcpy(to, m.Host(header), any360::xdk::kD3dTextureHeaderBytes);
    const uint32_t memory = any360::xdk::detail::GuestWord(m, header + 32) & 0xFFFFF000u;
    const uint32_t mips = any360::xdk::detail::GuestWord(m, header + 48) & 0xFFFFF000u;
    for (const uint32_t at : {32u, 48u}) to[at] = 0, to[at + 1] = 0, to[at + 2] &= 0x0F;
    to[52] = mips != 0;
    PPCContext call = ctx;
    call.r1.u32 = ctx.r1.u32 - 1024;
    if (mips) xdk::texture::Free(call, base, *kBuild, 0, mips, kBuild->memory_free_tag);
    xdk::texture::Free(call, base, *kBuild, 0, memory, kBuild->memory_free_tag);
    xdk::texture::Free(call, base, *kBuild, 0, header, kBuild->header_free_tag);
    ctx.r3.u64 = 1;
  }
  template <GuestFunction kOriginal>
  static void Original(PPCContext& ctx, uint8_t* base) {
    kOriginal(ctx, base);
    Settle(ctx, base);
  }
  static bool Native(PPCContext& ctx, uint8_t* base) {
    if (!xdk::texture::CreateTexture(ctx, base, *kBuild)) return false;
    Settle(ctx, base);
    return true;
  }
  static void Setup(CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    g_scratch = s.scratch;
    static constexpr uint32_t kTypes[] = {3, 3, 3, 3, 18, 17, 19};
    static constexpr uint32_t kFormats[] = {6, 6, 2, 0x12, 0x13, 0x14, 0x1A, 0x31, 0x86, 0x106};
    const uint32_t type = kTypes[rng() % std::size(kTypes)];
    ctx.r3.u64 = 1 + rng() % 256;
    ctx.r4.u64 = type == 18 ? ctx.r3.u64 : 1 + rng() % 256;
    ctx.r5.u64 = type == 17 ? 1 + rng() % 16 : type == 19 ? 1 + rng() % 6 : 1;
    ctx.r6.u64 = rng() % 3 ? 0 : 1 + rng() % 4;
    ctx.r7.u64 = rng() % 4 ? 0 : 4;
    ctx.r8.u64 = kFormats[rng() % std::size(kFormats)];
    ctx.r10.u64 = type;
  }
  static constexpr const char* (*Differs)(const PPCContext&, const PPCContext&) = nullptr;
};

template <uint32_t kCursor, bool kWords, bool kRecords>
void DirtyUpload<kCursor, kWords, kRecords>::Normalize(CallSetup& s, PPCContext&) {
  if constexpr (kRecords) {
    // The device's cursor field at kCursor (48 here, as the canonical decoding reads).
    if constexpr (kCursor == 48) state::CanonicalCommands(s, 0);
  }
}


}  // namespace any360::host::rexglue::d3d

// A CreateTexture case `id` of the title's `original_function` and its build (tools/d3d_textures.py's bindings):
// the original settled as the native is (CreateTexture<build>::Original).
#define ANY360_D3D_TEXTURE_CASE(id, name_text, original_function, build)                                       \
  [[maybe_unused]] static const bool any360_d3d_case_##id = ::any360::host::rexglue::d3d::Register(             \
      {name_text, &::any360::host::rexglue::d3d::CreateTexture<&build>::Original<&original_function>,           \
       &::any360::host::rexglue::d3d::CreateTexture<&build>::Native,                                             \
       &::any360::host::rexglue::d3d::CreateTexture<&build>::Setup, nullptr, nullptr})
