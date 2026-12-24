// any360::xdk: the D3D runtime's small command buffer writers, native on a runtime's layout (D3dLayout): the
// reservation of room (RingAlloc), the end of DrawPrimitiveUP's vertices (EndVertices), the visibility queries'
// brackets (BeginVizQuery, EndVizQuery) and the shader constants written straight into the command buffer
// (GpuBeginShaderConstantF4). Each leaves in memory what the runtime's function leaves, byte for byte, in the order it
// stores. Each declines (false, nothing written) where the runtime would make room in the command buffer first (its
// own code runs then) or a field it reads is outside the device or plain memory (a field the layout leaves at
// 0xFFFFFFFF among them). The rule: docs/NATIVE_FUNCTIONS.md; the plan: docs/D3D.md (phase D7).
#pragma once

#include <algorithm>
#include <cstdint>

#include "d3d_state.h"

namespace any360::xdk {

namespace detail {
inline bool DeviceField(const D3dLayout& l, uint32_t device, uint32_t offset, uint32_t bytes) {
  return l.device_bytes != 0xFFFFFFFFu && offset < l.device_bytes && bytes <= l.device_bytes - offset &&
         IsPlainMemory(device, l.device_bytes);
}
}  // namespace detail

// RingAlloc: r3 the device, r4 dwords -> the cursor, when the cursor plus 4 * dwords (32 bits) is at or below
// command_limit; past it the runtime makes room (declined).
inline bool D3dReserve(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t dwords, uint32_t& cursor) {
  if (!detail::DeviceField(l, device, l.command_cursor, 4) || !detail::DeviceField(l, device, l.command_limit, 4))
    return false;
  const uint32_t at = detail::Get32(m, device + l.command_cursor);
  if (at + (dwords << 2) > detail::Get32(m, device + l.command_limit)) return false;
  cursor = at;
  return true;
}

// EndVertices: the cursor set to begin_end. The runtime then calls the title's end-of-vertices function when
// tiling_flags' bit 7 is clear (a runtime with recording_mask elsewhere is declined).
// The layout's checks are made once, into a plan (EndVerticesPlan; span 0: the layout's fields are not all inside
// its device, every call declined); a call then checks the device's span is plain memory and does the runtime's
// two loads and store. Result: kDeclined (nothing written: the title's own code runs), kDone, kDoneTail (done, and
// the title's end-of-vertices function runs next).
struct D3dEndVerticesPlan {
  uint32_t begin_end = 0, command_cursor = 0, tiling_flags = 0, span = 0;
};
inline constexpr uint32_t kEndVerticesRecording = 0x80;
constexpr D3dEndVerticesPlan EndVerticesPlan(const D3dLayout& l) {
  const uint32_t last = std::max({l.begin_end, l.command_cursor, l.tiling_flags});
  if (l.device_bytes == 0xFFFFFFFFu || l.device_bytes < 4 || last > l.device_bytes - 4 ||
      l.recording_mask != kEndVerticesRecording)
    return {};
  return {l.begin_end, l.command_cursor, l.tiling_flags, l.device_bytes};
}
enum D3dEndVerticesResult : int { kEndVerticesDeclined = 0, kEndVerticesDone = 1, kEndVerticesDoneTail = 2 };
namespace detail {
// The device's host address, or nullptr when the plan declines (span 0) or its span is not plain memory: one compare
// for a device in the heap below the GPU's register window, the full check otherwise.
inline uint8_t* EndVerticesDevice(const Memory& m, const D3dEndVerticesPlan& p, uint32_t device) {
  if (uint64_t(device) + p.span <= 0x7F000000u && p.span != 0) [[likely]] return m.base + device;
  if (p.span == 0 || !IsPlainMemory(device, p.span)) return nullptr;
  return m.Host(device);
}
}  // namespace detail
inline int D3dEndVertices(const Memory& m, const D3dEndVerticesPlan& p, uint32_t device) {
  uint8_t* d = detail::EndVerticesDevice(m, p, device);
  if (!d) [[unlikely]] return kEndVerticesDeclined;
  const uint8_t flags = d[p.tiling_flags];
  detail::Store32(d + p.command_cursor, detail::Load32(d + p.begin_end));
  return flags & kEndVerticesRecording ? kEndVerticesDone : kEndVerticesDoneTail;
}
// The same on a layout (its plan made on each call).
inline bool D3dEndVertices(const Memory& m, const D3dLayout& l, uint32_t device, bool& callback) {
  const int r = D3dEndVertices(m, EndVerticesPlan(l), device);
  callback = r == kEndVerticesDoneTail;
  return r != kEndVerticesDeclined;
}

inline constexpr D3dDirty kD3dVizDirty{.fetch = uint64_t(1) << 35};
namespace detail {
// The device's offset of the word the queries' dirty bit is in, and the bit there.
struct VizDirty {
  uint32_t word;
  uint64_t bit;
};
inline VizDirty VizDirtyOf(const D3dLayout& l) {
  constexpr uint64_t kBit = kD3dVizDirty.In(kD3dRasterGroup);
  if (D3dReferenceDirty(l)) [[likely]] return {l.fetch_dirty, kBit};
  if (l.dirty_top[kD3dRasterGroup] == kD3dUnread) return {kD3dUnread, 0};
  return {l.dirty_word[kD3dRasterGroup], std::rotl(kBit, int(l.dirty_top[kD3dRasterGroup] - kD3dDirtyGroups[kD3dRasterGroup].top))};
}
inline bool VizFields(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t& cursor, const VizDirty& dirty) {
  if (!DeviceField(l, device, l.viz_ids, 256) || !DeviceField(l, device, l.viz_depth, 1) ||
      !DeviceField(l, device, l.viz_used, 8) || !DeviceField(l, device, l.viz_control, 4) ||
      !DeviceField(l, device, dirty.word, 8) || !DeviceField(l, device, l.command_cursor, 4) ||
      !DeviceField(l, device, l.command_end, 4))
    return false;
  cursor = Get32(m, device + l.command_cursor);
  return cursor <= Get32(m, device + l.command_end) && IsPlainMemory(cursor + 4, 16) &&
         !Overlap(cursor + 4, 16, device, l.device_bytes);
}
inline uint64_t ShiftLeft64(uint64_t v, uint64_t n) { return (n & 0x40) ? 0 : v << (n & 0x3F); }
inline uint64_t ShiftRight64(uint64_t v, uint64_t n) { return (n & 0x40) ? 0 : v >> (n & 0x3F); }
inline uint64_t ShiftRightSigned64(uint64_t v, uint64_t n) {
  return uint64_t(int64_t(v) >> ((n & 0x40) ? 63 : (n & 0x3F)));
}
}  // namespace detail

// BeginVizQuery: r3 the device, r4 the query's id, r5 its flag. A word ((r5 << 6) | r4, a byte) pushed on the open
// queries, the mirror's word ((r5 bit 0) << 6 | id) << 1 | 1, its register write (0x2293) and, when the id is not in
// use yet, VIZ_QUERY's start for it (the id marked in use); the word's dirty bit (the reference's fetch bit 35) cleared.
inline bool D3dBeginVizQuery(const Memory& m, const D3dLayout& l, uint32_t device, uint64_t id, uint64_t flag) {
  using namespace detail;
  uint32_t cursor;
  const VizDirty dirty = VizDirtyOf(l);
  if (!VizFields(m, l, device, cursor, dirty)) return false;
  uint8_t* d = m.Host(device);
  const uint32_t low = uint32_t(id) & 0x3F;
  const uint32_t control = ((((uint32_t(flag) << 6) & 0x40) | low) << 1) | 1;
  const uint8_t depth = uint8_t(d[l.viz_depth] + 1);
  d[l.viz_depth] = depth;
  d[l.viz_ids + depth] = uint8_t((flag << 6) | id);
  Set32(d + l.viz_control, control);
  Put32(m, cursor + 4, 0x2293), Put32(m, cursor + 8, control);
  cursor += 8;
  const uint64_t bit = ShiftLeft64(1, uint32_t(id));
  PutWord<false>(d + dirty.word, dirty.bit);
  const uint64_t used = ByteSwap64(Load64(d + l.viz_used));
  if (!(used & bit)) {
    Put32(m, cursor + 4, 0xC0002300u), Put32(m, cursor + 8, low);
    cursor += 8;
    Store64(d + l.viz_used, ByteSwap64(used | bit));
  }
  Set32(d + l.command_cursor, cursor);
  return true;
}

// EndVizQuery: r3 the device, r4 bit 0: the query abandoned. The innermost open query popped; unless abandoned,
// VIZ_QUERY's end for its id (0x100 | id) and the id no longer in use. The mirror's word goes back to the query now
// innermost (its word << 1 | 1), or to (id << 1) & 0x7E with none open; its dirty bit set.
inline bool D3dEndVizQuery(const Memory& m, const D3dLayout& l, uint32_t device, uint64_t abandon) {
  using namespace detail;
  uint32_t cursor;
  const VizDirty dirty = VizDirtyOf(l);
  if (!VizFields(m, l, device, cursor, dirty)) return false;
  uint8_t* d = m.Host(device);
  const uint8_t depth = d[l.viz_depth];
  const uint32_t id = d[l.viz_ids + depth] & 0x3Fu;
  const uint8_t now = uint8_t(depth - 1);
  d[l.viz_depth] = now;
  if (!(abandon & 1)) {
    Put32(m, cursor + 4, 0xC0002300u), Put32(m, cursor + 8, id | 0x100);
    Set32(d + l.command_cursor, cursor + 8);
    Store64(d + l.viz_used, ByteSwap64(ByteSwap64(Load64(d + l.viz_used)) & ~(uint64_t(1) << id)));
  }
  Set32(d + l.viz_control, now ? 1u | ((uint32_t(d[l.viz_ids + now]) << 1) & 0xFEu) : (id << 1) & 0x7Eu);
  PutWord<true>(d + dirty.word, dirty.bit);
  return true;
}

// GpuBeginShaderConstantF4: r3 the device, r4 non-zero for the pixel shader's constants, r5 the first register, r6
// where the device's copy of them goes, r7 where the caller's writes start, r8 the count. Room for 4 * count + 4
// dwords reserved (D3dReserve: past its limit, declined); three type-2 words, the SET_CONSTANT header ((4 * count - 1)
// << 16 | (4096 + 256 * pixel + first) << 2) on the next 16-byte boundary, *r6 the device's float constants at the
// first register (device + ((r4 << 8) + first + float_constant_base[0]) * 16), *r7 past
// the header, the cursor past the constants; their dirty bits cleared. r3 0.
inline bool D3dGpuBeginShaderConstantF4(const Memory& m, const D3dLayout& l, uint32_t device, uint64_t pixel_flag,
                                        uint64_t first, uint32_t copy_out, uint32_t write_out, uint64_t count) {
  using namespace detail;
  const uint32_t pixel = int32_t(pixel_flag) != 0;
  const uint32_t words = uint32_t(count) << 2;
  uint32_t cursor;
  if (!LayoutHas<D3dDirty{}>(l, l.float_constant_base[0]) || !DeviceField(l, device, l.float_dirty[pixel], 8) ||
      !IsPlainMemory(copy_out, 4) || !IsPlainMemory(write_out, 4) ||
      !D3dReserve(m, l, device, words + 4, cursor) || !IsPlainMemory(cursor + 4, 28))
    return false;
  const uint32_t register_index = ((uint32_t(pixel_flag) << 8) & 0xFFFFFF00u) + uint32_t(first);
  const uint32_t groups = ((uint32_t(first + count) - 1) >> 2) - (uint32_t(first) >> 2);
  const uint64_t clear = ShiftRight64(ShiftRightSigned64(uint64_t(1) << 63, groups), uint32_t(first) >> 2);
  uint8_t* dirty = m.Host(device + l.float_dirty[pixel]);
  Store64(dirty, ByteSwap64(ByteSwap64(Load64(dirty)) & ~clear));
  uint32_t at = cursor + 4;
  Put32(m, at, 0x80000000u), Put32(m, at + 4, 0x80000000u), Put32(m, at + 8, 0x80000000u);
  at += (0u - 4u - at) & 0xF;
  Put32(m, at, (((register_index + 4096) << 2) & 0xFFFFFFFCu) | (((words - 1) << 16) & 0xFFFF0000u));
  at += 4;
  Put32(m, copy_out, (((register_index + l.float_constant_base[0]) << 4) & 0xFFFFFFF0u) + device);
  Put32(m, write_out, at);
  Put32(m, device + l.command_cursor, at + (words << 2) - 4);
  return true;
}

}  // namespace any360::xdk
