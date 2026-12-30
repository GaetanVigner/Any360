// any360::xdk: the XDK D3D runtime's state setters (its entry functions: they write the device's fields and dirty
// bits, no command buffer), native. The device stays in guest memory in the runtime's own layout (D3dLayout: where
// a runtime keeps each field), so that the runtime's own flush functions and the native ones read the same state.
// Each function here does what the runtime's function leaves in memory, byte for byte; registers other than r3 are
// the caller's scratch. A call the function would handle in a way the replacement does not (memory that is not
// plain, a count of 0 the runtime loops on for ever, overlapping source and destination) is declined: the runtime's
// own code runs. The rule this follows: docs/NATIVE_FUNCTIONS.md; the plan: docs/D3D.md (phase D1).
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <utility>

#include "crt.h"
#include "d3d.h"

struct PPCContext;

namespace any360::xdk {

// Where a D3D runtime keeps the state its setters write, as byte offsets in its device. The defaults are those of
// the runtime Crackdown links; another runtime gives its own.
struct D3dLayout {
  // The device's size as the resource binders check it (no field of theirs past it).
  uint32_t device_bytes = 16384;
  // Which runtime the layout is: 0 the reference's (every value the default), else a title's own (kD3dVariantFields),
  // with kD3dVariantDirty when a group of its dirty bits is not where the reference has it, or a group or one of the
  // three dirty words below is unread, kD3dVariantBits when the layout gives the flag bytes' bits (else they are taken as
  // unread) and kD3dVariantBitsMoved when one of them is unread or not the reference's. Written by
  // tools/d3d_layout_header.py.
  uint32_t variant = 0;
  // Where the runtime keeps each group of dirty bits (kD3dDirtyGroups): the device's 64-bit word and the group's top
  // bit in it. Unread: 0xFFFFFFFF.
  uint32_t dirty_word[11] = {16, 16, 16, 16, 16, 24, 24, 32, 32, 32, 32};
  uint32_t dirty_top[11] = {11, 16, 20, 41, 57, 31, 54, 37, 45, 54, 56};
  uint32_t state_dirty = 16;     // 64 bits: the render state's dirty bits
  uint32_t constant_dirty = 32;  // 64 bits: the bool and integer constants' (bit 56)
  // The blend word as the title set it (color fields low, alpha fields high) and its flags (bit 31 blending on,
  // bit 30 separate alpha), then the render targets' blend words, which the flush sends.
  uint32_t blend_control = 11568, blend_flags = 11572;
  uint32_t target_blend[4] = {10424, 10456, 10460, 10464};
  // Vertex then pixel: bool constants (a bit a register), integer constants (a word a register), float constants
  // (16 bytes a register, as a register offset: the register's place is (first + base) * 16) and their dirty bits.
  uint32_t bool_constants[2] = {2496 * 4, 2500 * 4};
  uint32_t int_constants[2] = {2504 * 4, 2520 * 4};
  uint32_t float_constant_base[2] = {112, 368};
  uint32_t float_dirty[2] = {0, 8};
  // The device bytes the blend setters touch, from the device's start (plain-memory check).
  uint32_t blend_extent = 11576;
  // Fetch constants (24 bytes a texture stage from fetch_constants; the vertex fetch constants, two words a stream,
  // down from vertex_fetch_last for stream 0) and their 64 dirty bits.
  uint32_t fetch_constants = 1024, vertex_fetch_last = 1784, fetch_dirty = 24;
  // The bound resources (a word a texture stage, a word a stream), the stages' mip limits (a byte each), the
  // streams' strides in words as set and as the vertex shader has them (a byte each).
  uint32_t texture_bound = 12264, stream_bound = 12180, texture_mip_floor = 11670, texture_mip_ceiling = 11696;
  uint32_t stream_stride = 12248, shader_stream_stride = 11552;
  // A replaced resource's release (D3dSetTexture): the pending fence, the busy mask, the release list's cursor and
  // end.
  uint32_t resource_fence = 10780, resource_busy_mask = 10784, release_cursor = 13148, release_end = 13152;
  // The binders' own frames (values, not device offsets): the release record's word below the caller's stack pointer
  // (SetTexture's, SetStreamSource's), and whether SetStreamSource applies its offset to the buffer's address and size
  // (1) or binds the buffer from its start (0).
  uint32_t texture_record = 80, stream_record = 64, stream_offset = 1;
  // The sampler filters (D3dSetSamplerFilter): the runtime's table of anisotropic bits (a guest address in the
  // title's image), each stage's index into it and its LOD limit (a byte each).
  uint32_t sampler_filter_table = 0x820E9E30u, stage_filter_index = 11644, stage_lod_limit = 11722;
  // The bound vertex declaration and shaders, and the flags byte whose bit 0 a vertex shader clears.
  uint32_t vertex_declaration = 12156, pixel_shader = 12412, vertex_shader = 12416, shader_flags = 10813;
  // The registers' mirror (a word a register): PA_CL_CLIP_CNTL (0x2204), PA_SU_SC_MODE_CNTL (0x2205), PA_CL_VTE_CNTL
  // (0x2206), the polygon offsets (front scale, front offset, back scale, back offset: 0x2380-0x2383), and the runtime's
  // 0.0f the depth bias is compared with (a guest address in the title's image).
  uint32_t clip_control = 10436, mode_control = 10440, vte_control = 10444, poly_offset = 10704;
  uint32_t zero_float = 0x820722DCu;
  // The bound surfaces: render targets 0-3 then the depth surface (a word each), and those a tiling recorded (same
  // order). The mirror's RB_SURFACE_INFO (0x2000), RB_COLOR_INFO (0x2001; RB_DEPTH_INFO 0x2002, RB_COLOR1-3_INFO
  // 0x2003-0x2005 after it), RB_COLOR_MASK (0x2104), RB_DEPTHCONTROL (0x2200), the word of 0x2203 a depth surface sets.
  uint32_t surfaces = 12160, tiled_surfaces = 12448;
  uint32_t surface_info = 10240, color_info = 10244, color_mask = 10332, depth_control = 10420, depth_word = 10432;
  // As the title set them: the color write masks (a word a target), the depth and stencil enables; a word a target:
  // its 2_10_10_10 formats taken as their _AS_ variants (1) or not (0).
  uint32_t color_mask_set = 11580, depth_enable_set = 11596, stencil_enable_set = 11600, target_as_wide = 11748;
  // The tiling's state: the bin mask's word (non-zero: one set), the flags (bit 4 tiled, bit 5 tiled when the
  // surfaces match the recorded ones, bit 3 none, bit 1 the draws' predicated-query variant), the depth's flags (bit 6
  // the surface's word 32 bit 0), the options (bit 6), two bytes the query also needs at 0, the hi-z pitch.
  uint32_t bin_mask_set = 12436, tiling_flags = 10812, depth_flags = 10814, tiling_options = 10815;
  uint32_t tiling_pending[2] = {11841, 11907};
  uint32_t tiling_hiz_pitch = 12892;
  // The bits of the flag bytes (values, read by tools/d3d_flag_bits.py). tiling_flags: tiled; tiled when the surfaces
  // match the recorded ones; the command buffer recorded; the draws' predicated-query variant, the bits that keep it
  // off, tiling_options' bit that stands for the pending bytes at 0 (0: none) and how many of those bytes it needs at 0
  // (2, 1: the second, or 0). tiling_options' and tiling_flags' bits that together ask a tiled scissor for its whole
  // rect, and tiling_options' bit binding a target sets for some formats (0: none). depth_flags' bit for the depth
  // surface's word 32 bit 0. shader_flags' bit a vertex shader clears.
  uint32_t tiled_mask = 0x10, tiled_match_mask = 0x20, recording_mask = 0x80;
  uint32_t query_mask = 0x02, no_query_mask = 0x08, query_options_mask = 0x40, query_pending = 2;
  uint32_t tiling_options_mask = 0x40, tiling_whole_mask = 0x40, target_format_mask = 0;
  uint32_t depth_word_mask = 0x40, shader_flag_mask = 0x01;
  // The command buffer's cursor and the point past which a writer first makes room (the runtime's own check).
  uint32_t command_cursor = 48, command_end = 56;
  // The point past which a reservation of the command buffer (the runtime's RingAlloc) makes room first.
  uint32_t command_limit = 52;
  // DrawPrimitiveUP's end: the command buffer's position past the vertices BeginVertices reserved (EndVertices moves the
  // cursor there).
  uint32_t begin_end = 13076;
  // The command buffer's segment the runtime's allocator hands vertices out of: its descriptor and its top.
  uint32_t segment = 13140, segment_top = 14540;
  // The mirror's RB_COLORCONTROL (0x2202: alpha function bits 0-2, alpha test bit 3), RB_BLEND_RED-ALPHA (0x2105-0x2108,
  // floats), the six user clip planes (16 bytes each), the word the clip plane enables set 0x1000 in, the bound index
  // buffer.
  uint32_t color_control = 10428, blend_color = 10336, clip_planes = 10144, clip_plane_flag = 10292;
  uint32_t index_buffer = 11540;
  // The runtime's float constants (guest addresses in the title's image): the blend factor's byte to float scale,
  // its float to byte scale and rounding term, the slope-scaled depth bias's factor.
  uint32_t blend_byte_scale = 0x8206F3D4u, blend_float_scale = 0x820ED464u, blend_rounding = 0x8207047Cu;
  uint32_t slope_scale_factor = 0x82BA8634u;
  // The viewport and scissor. As set: the viewport's x, y, width, height (the width and height as clamped to the
  // surface), min z, max z (floats) and a word the viewport function clears; the scissor rect (four words). The mirror's
  // window scissor (two words: top left, bottom right, 15 bits each coordinate) and the viewport's scale and offset (x
  // scale, x offset, y scale, y offset, z scale, z offset: floats). The scissor's enable (a word), the tiling's size
  // (width, height), tile count, tile rects (16 bytes each: left, top, right, bottom), tile offsets (8 bytes each: x,
  // y) and bin masks (low, high: the masks the scissor's packets put back), the multisample word the surface's sample
  // count sets.
  uint32_t viewport_set = 12368, scissor_set = 12396, window_scissor = 10308, viewport_scale = 10376;
  uint32_t scissor_enable = 11576, tiled_size = 12900, tile_count = 12468, tile_rects = 12472, tile_offsets = 12712;
  uint32_t tile_bins = 12428, sample_control = 10556;
  // The mirror's VGT_MULTI_PRIM_IB_RESET_INDX (0x2103), SQ_WRAPPING_0 (0x2183; SQ_WRAPPING_1 after it), RB_STENCILREFMASK
  // (0x210D) and RB_STENCILREFMASK_BF (0x210C): the state fields' (d3d_fields).
  uint32_t reset_index = 10328, wrapping = 10412, stencil_ref_mask = 10368, stencil_ref_mask_back = 10364;
  // The runtime's viewport and scissor a surface's viewport starts from (guest addresses in the title's image: a
  // D3DVIEWPORT9 of words and floats, a rect of four words).
  uint32_t surface_viewport = 0x820E9E08u, surface_scissor = 0x820E9E20u;
  // The queries (IDirect3DQuery9): the query's device, type, state (1 issued, 2 begun), the frame it was issued in, its
  // result blocks (a physical address a word) and how many, its size; the device's pointer to the frame the GPU is done with, the flags byte
  // whose bit 2 answers every occlusion and extent query at once, RB_DEPTH_INFO's mirror (its high half's bit 0: float
  // depth). The frame now is resource_fence's word.
  uint32_t query_device = 0, query_type = 4, query_state = 16, query_frame = 20, query_blocks = 24, query_block_count = 144;
  uint32_t query_bytes = 148;
  uint32_t gpu_done_frame = 10768, query_flags = 10813, depth_info = 10248;
  // The visibility queries (BeginVizQuery / EndVizQuery): the open queries' words (a byte each, from viz_ids + 1, the
  // innermost at viz_ids + viz_depth's byte), the ids in use (64 bits, a bit an id), the mirror's word the brackets
  // set (PA_SC_VIZ_QUERY). Not in Crackdown's runtime (0xFFFFFFFF: the natives decline).
  uint32_t viz_ids = 0xFFFFFFFFu, viz_depth = 0xFFFFFFFFu, viz_used = 0xFFFFFFFFu, viz_control = 0xFFFFFFFFu;
  // The command buffer's segments and the ring (D6). Offsets: the segments ended so far (the counter a segment's end
  // writes, then raises by 2), the open segment's start, the word a segment's end ORs its low 2 bits into the cursor
  // with, where that end saves the cursor (the word after it), the tiled recording's state (non-zero while recording),
  // the segments pending under the kernel's lock (their count; their chain), the title's ring write index, the capture
  // tool's interface and the ring callback (non-zero: set). Values (`_mask`, not offsets): query_flags' bit saying the
  // device writes its fence scratch itself and its bit saying the device has no segment open, the rounding a segment's
  // close applies to segment_top when a capture interface is set (0: none), the bits a segment's submit puts over its
  // dwords in the word it hands the ring's submit.
  uint32_t segment_counter = 10780, segment_start = 14552, segment_word = 14544, segment_saved = 12952;
  uint32_t tiled_recording = 12944, pending_segments = 10872, segment_chain = 13000, ring_write = 10824;
  uint32_t capture_interface = 21156, ring_callback = 21296;
  uint32_t direct_scratch_mask = 4, no_segment_mask = 0x40, top_round_mask = 4095, segment_tag_mask = 0;
  // The draws' flush (the host's d3d_draw.h). The dirty bits (64) whose groups the runtime's own flush sends. The
  // mirror's blocks the flush uploads, a word a register from the block's first register: 0x2100, 0x2180, 0x2280,
  // 0x2300. The register the shader link last sent as SQ_PROGRAM_CNTL's interpolation (a word).
  uint32_t state_busy = 40;
  uint32_t mirror_2100 = 10316, mirror_2180 = 10400, mirror_2280 = 10468, mirror_2300 = 10552;
  uint32_t shader_interpolation = 12420;
  // The device's lock: the thread holding it and the range other threads' writes are pending in (64 bits: the start
  // low, the end high). The fence scratch's address (the counter, then the swap's word), the fence flag's shift.
  uint32_t owner_thread = 10760, pending_range = 11544, fence_scratch = 10772, fence_shift = 11196;
  // BeginVertices and BeginIndexedVertices' counts (four words: the vertices, the index block, the vertex dwords, the
  // index dwords).
  uint32_t begin_counts = 13080;
  // The swap: the present mode; the profiler's timestamp ring (its address, its mode: 2 on, the read and write slots).
  uint32_t present_mode = 13220, mark_ring = 21268, mark_mode = 21272, mark_read = 21276, mark_write = 21280;
  // The title's ring: its base and the mask its write index wraps with.
  uint32_t ring_base = 14520, ring_wrap = 14524;
  // The tiling: the bin words BeginTiling sets (two), a value a tile (its tile index), the hi-z height, BeginTiling's
  // flags, the clear color (16 bytes, 16-byte aligned), depth and stencil, the depth surface the tiling recorded and
  // its state word, the device's two lists (a descriptor each: the cursor at +8, the end at +12), the saved
  // segment chain (five words) and command words (six).
  uint32_t tiling_bins_set = 10804, tile_values = 12832, tiling_hiz_height = 12896, tiling_begin_flags = 12908;
  uint32_t clear_color = 12912, clear_depth = 12928, clear_stencil = 12932, tiled_depth = 12444, tiled_depth_state = 12440;
  uint32_t tile_lists[2] = {12960, 12980};
  uint32_t saved_chain = 13020, saved_command = 13040;
};
inline constexpr D3dLayout kD3dReferenceLayout{};
inline constexpr uint32_t kD3dUnread = 0xFFFFFFFFu;
inline constexpr uint32_t kD3dVariantFields = 1, kD3dVariantDirty = 2, kD3dVariantBits = 4, kD3dVariantBitsMoved = 8;
// A title's layout as its d3d_layout.h gives it (tools/d3d_layout_header.py, LAYOUT_VERSION): kVersion, the fields the
// header was made for, goes up when D3dLayout gets a field. A header without it was made before the flag bytes' bits.
inline constexpr uint32_t kD3dLayoutVersion = 1;
// How the title's DrawVerticesUP ends, read from its code by the build that makes the header (tools/d3d_draw_up.py).
//   kPlain  the cursor is moved and it returns, r3 the block (the reference's: Crackdown sub_826B9688)
//   kTail   when it gave a block and bit 0x80 of the device's byte at `flags` is clear, r3 the device and `tail` called,
//           its r3 the result; null: the title's is a lone return
enum class D3dDrawUpEnd : uint32_t { kUnread, kPlain, kTail };
struct D3dDrawUp {
  D3dDrawUpEnd end = D3dDrawUpEnd::kUnread;
  uint32_t flags = 0;
  void (*tail)(::PPCContext&, uint8_t*) = nullptr;
};
inline constexpr D3dDrawUp kD3dReferenceDrawUp{D3dDrawUpEnd::kPlain, 0, nullptr};
// The pair of words of the device through which the title's runtime takes room in the command buffer, read from its code by
// the same build (tools/d3d_allocator.py): the address of the function it calls at `at`, that function's context (a
// device) in the word after it. `segment`: the address of the runtime's own function that takes the room in the open
// segment; 0: not read. at 0: no pair, the runtime takes the room itself (the reference's: Crackdown sub_826BA938).
struct D3dAllocator {
  uint32_t at = 0, segment = 0;
};
template <uint32_t kVersion>
struct D3dTitleLayout : D3dLayout {
  D3dDrawUp draw_up;
  D3dAllocator allocator;
};
// The layout's fields for the flag bytes' bits.
inline constexpr uint32_t D3dLayout::* kD3dFlagBits[] = {
    &D3dLayout::tiled_mask, &D3dLayout::tiled_match_mask, &D3dLayout::recording_mask, &D3dLayout::query_mask,
    &D3dLayout::no_query_mask, &D3dLayout::query_options_mask, &D3dLayout::query_pending, &D3dLayout::tiling_options_mask,
    &D3dLayout::tiling_whole_mask, &D3dLayout::target_format_mask, &D3dLayout::depth_word_mask, &D3dLayout::shader_flag_mask,
    &D3dLayout::direct_scratch_mask, &D3dLayout::no_segment_mask};

// The dirty bits by group, a group the registers or constants one upload of the runtime's flush sends (the register
// numbers) or one of its other calls takes: the reference's word (0 state_dirty, 1 fetch_dirty, 2 constant_dirty), its
// top bit there (the group's first register) and how many bits. Another build keeps a group in another word or at
// other bits, whole and in the same order.
struct D3dDirtyGroup {
  uint32_t word, top, width;
  constexpr uint64_t Bits() const { return (~uint64_t(0) >> (64 - width)) << (top + 1 - width); }
};
inline constexpr uint32_t kD3dDirtyGroupCount = 11;
inline constexpr D3dDirtyGroup kD3dDirtyGroups[kD3dDirtyGroupCount] = {
    {0, 11, 12},  // 0x2200-0x220B
    {0, 16, 5},   // 0x2180-0x2184
    {0, 20, 4},   // the shaders' link
    {0, 41, 21},  // 0x2100-0x2114
    {0, 57, 16},  // 0x2000-0x200F
    {1, 31, 32},  // the texture stages' fetch constants
    {1, 54, 21},  // 0x2280-0x2294
    {2, 37, 38},  // 0x2300-0x2325
    {2, 45, 8},   // 0x2380-0x2387
    {2, 54, 6},   // the user clip planes
    {2, 56, 1},   // the bool and integer constants
};
inline constexpr uint32_t kD3dSurfaceGroup = 4, kD3dStageGroup = 5, kD3dRasterGroup = 6, kD3dClipPlaneGroup = 9,
                          kD3dConstantGroup = 10;
// Dirty bits as the reference's runtime marks them, a mask a word.
struct D3dDirty {
  uint64_t state = 0, fetch = 0, constant = 0;
  constexpr uint64_t Word(uint32_t word) const { return word == 0 ? state : word == 1 ? fetch : constant; }
  constexpr uint64_t In(uint32_t group) const {
    return Word(kD3dDirtyGroups[group].word) & kD3dDirtyGroups[group].Bits();
  }
};
constexpr D3dDirty D3dStageDirty(uint32_t stage) { return {.fetch = uint64_t(1) << (31 - stage)}; }

// The dirty groups at their reference places.
inline bool D3dReferenceDirty(const D3dLayout& l) { return !(l.variant & kD3dVariantDirty); }
// The dirty groups and the flag bytes' bits at their reference places.
inline bool D3dReferenceBits(const D3dLayout& l) { return !(l.variant & (kD3dVariantDirty | kD3dVariantBitsMoved)); }

// What each setter marks.
inline constexpr D3dDirty kD3dBlendDirty{.state = 0x407};
inline constexpr D3dDirty kD3dViewportEnableDirty{.state = 0xA0};
inline constexpr D3dDirty kD3dDepthBiasDirty{.state = 0x40, .constant = uint64_t(5) << 42};
inline constexpr D3dDirty kD3dSlopeScaleDirty{.state = 0x40, .constant = uint64_t(5) << 43};
inline constexpr D3dDirty kD3dCullModeDirty{.state = 0x40};
inline constexpr D3dDirty kD3dAlphaTestDirty{.state = 0x40200};
inline constexpr D3dDirty kD3dAlphaFuncDirty{.state = 0x200};
inline constexpr D3dDirty kD3dBlendFactorDirty{.state = uint64_t(15) << 33};
inline constexpr D3dDirty kD3dZEnableDirty{.state = 0x20800};
inline constexpr D3dDirty kD3dZWriteDirty{.state = 0x800};
inline constexpr D3dDirty kD3dClipPlaneEnableDirty{.state = 0x80 | uint64_t(1) << 44};
inline constexpr D3dDirty kD3dIndicesDirty{.state = 0x80000};
inline constexpr D3dDirty kD3dClipPlanesDirty{.constant = uint64_t(63) << 49};
inline constexpr D3dDirty kD3dRenderTargetDirty{.state = uint64_t(1) << 56 | uint64_t(7) << 52 | uint64_t(1) << 37};
inline constexpr D3dDirty kD3dDepthSurfaceDirty{.state = uint64_t(1) << 55 | 0x100 | 0x800 | 0x20000};
inline constexpr D3dDirty kD3dConstantsDirty{.constant = uint64_t(1) << 56};
inline constexpr D3dDirty kD3dAnyStageDirty{.fetch = 0xFFFFFFFFull};
inline constexpr D3dDirty kD3dStreamDirty{.state = 0x80000, .fetch = 0xFFFFFFFFull};
inline constexpr D3dDirty kD3dVertexShaderDirty{.state = 0x80000};
inline constexpr D3dDirty kD3dPixelShaderDirty{.state = 0x120000};
inline constexpr D3dDirty kD3dViewportDirty{.state = 0x07E00000};
inline constexpr D3dDirty kD3dSurfaceInfoDirty{.state = uint64_t(1) << 57, .constant = uint64_t(1) << 36};

namespace detail {

// Every group `bits` lies in has a place in the runtime.
[[gnu::always_inline]] inline bool DirtyRead(const D3dLayout& l, const D3dDirty& bits) {
  return D3dReferenceDirty(l) || [&]<size_t... G>(std::index_sequence<G...>) {
    return ((!bits.In(G) || (l.dirty_word[G] != kD3dUnread && l.dirty_top[G] != kD3dUnread)) && ...);
  }(std::make_index_sequence<kD3dDirtyGroupCount>{});
}
// What a setter needs of a title's own layout: its fields read and its dirty groups'.
template <class... Fields>
[[gnu::always_inline]] inline bool LayoutHas(const D3dLayout& l, const D3dDirty& bits, Fields... fields) {
  if (l.variant == 0) [[likely]] return true;
  return ((fields != kD3dUnread) && ...) && DirtyRead(l, bits);
}

// The same for a setter whose dirty bits are fixed: the groups they are in chosen by the compiler. (An unread word or top
// has bit 31 set, a read one does not.)
template <uint32_t G, D3dDirty kBits>
[[gnu::always_inline]] inline bool GroupRead(const D3dLayout& l) {
  if constexpr (kBits.In(G) != 0) return int32_t(l.dirty_word[G] | l.dirty_top[G]) >= 0;
  else return true;
}
template <D3dDirty kBits>
[[gnu::always_inline]] inline bool GroupsRead(const D3dLayout& l) {
  return GroupRead<0, kBits>(l) && GroupRead<1, kBits>(l) && GroupRead<2, kBits>(l) && GroupRead<3, kBits>(l) &&
         GroupRead<4, kBits>(l) && GroupRead<5, kBits>(l) && GroupRead<6, kBits>(l) && GroupRead<7, kBits>(l) &&
         GroupRead<8, kBits>(l) && GroupRead<9, kBits>(l) && GroupRead<10, kBits>(l);
}
template <D3dDirty kBits, class... Fields>
[[gnu::always_inline]] inline bool LayoutHas(const D3dLayout& l, Fields... fields) {
  if (l.variant == 0) [[likely]] return true;
  if (!((fields != kD3dUnread) && ...)) return false;
  return D3dReferenceDirty(l) || GroupsRead<kBits>(l);
}

inline uint32_t Get32(const Memory& m, uint32_t address) { return std::byteswap(Load32(m.Host(address))); }
inline void Put32(const Memory& m, uint32_t address, uint32_t v) { Store32(m.Host(address), std::byteswap(v)); }
inline void Or64(uint8_t* p, uint64_t bits) { Store64(p, ByteSwap64(ByteSwap64(Load64(p)) | bits)); }
// The device's offset of the word a group's bits are in.
inline uint32_t DirtyWordOf(const D3dLayout& l, uint32_t group) {
  if (!D3dReferenceDirty(l)) return l.dirty_word[group];
  const uint32_t word = kD3dDirtyGroups[group].word;
  return word == 0 ? l.state_dirty : word == 1 ? l.fetch_dirty : l.constant_dirty;
}
template <bool kSet>
[[gnu::always_inline]] inline void PutWord(uint8_t* p, uint64_t mask) {
  const uint64_t word = ByteSwap64(Load64(p));
  Store64(p, ByteSwap64(kSet ? word | mask : word & ~mask));
}
// Group G's `bits` (as the reference has them) ORed into the word the runtime has them in, at its bits.
template <uint32_t G>
[[gnu::always_inline]] inline void PutGroup(uint8_t* d, const D3dLayout& l, uint64_t bits) {
  PutWord<true>(d + l.dirty_word[G], std::rotl(bits, int(l.dirty_top[G] - kD3dDirtyGroups[G].top)));
}
template <D3dDirty kBits, uint32_t G>
[[gnu::always_inline]] inline void PutGroupOf(uint8_t* d, const D3dLayout& l) {
  if constexpr (kBits.In(G) != 0) PutGroup<G>(d, l, kBits.In(G));
}
// The same at the reference's bits of the layout's three dirty words.
template <D3dDirty kBits>
[[gnu::always_inline]] inline void PutReference(uint8_t* d, const D3dLayout& l) {
  if constexpr (kBits.state != 0) PutWord<true>(d + l.state_dirty, kBits.state);
  if constexpr (kBits.fetch != 0) PutWord<true>(d + l.fetch_dirty, kBits.fetch);
  if constexpr (kBits.constant != 0) PutWord<true>(d + l.constant_dirty, kBits.constant);
}
template <uint32_t G>
[[gnu::always_inline]] inline void PutReferenceIn(uint8_t* d, const D3dLayout& l, uint64_t bits) {
  constexpr uint32_t kWord = kD3dDirtyGroups[G].word;
  PutWord<true>(d + (kWord == 0 ? l.state_dirty : kWord == 1 ? l.fetch_dirty : l.constant_dirty), bits);
}
template <D3dDirty kBits>
[[gnu::always_inline]] inline void PutGroups(uint8_t* d, const D3dLayout& l) {
  PutGroupOf<kBits, 0>(d, l), PutGroupOf<kBits, 1>(d, l), PutGroupOf<kBits, 2>(d, l);
  PutGroupOf<kBits, 3>(d, l), PutGroupOf<kBits, 4>(d, l), PutGroupOf<kBits, 5>(d, l);
  PutGroupOf<kBits, 6>(d, l), PutGroupOf<kBits, 7>(d, l), PutGroupOf<kBits, 8>(d, l);
  PutGroupOf<kBits, 9>(d, l), PutGroupOf<kBits, 10>(d, l);
}
// `kBits` ORed into the device's dirty words, each group where the runtime keeps it (LayoutHas says it is read).
template <D3dDirty kBits>
[[gnu::always_inline]] inline void MarkDirty(uint8_t* d, const D3dLayout& l) {
  if (D3dReferenceDirty(l)) [[likely]] return PutReference<kBits>(d, l);
  PutGroups<kBits>(d, l);
}
// Bits known at the call only, all in group G.
template <uint32_t G>
[[gnu::always_inline]] inline void MarkDirtyIn(uint8_t* d, const D3dLayout& l, uint64_t bits) {
  if (!D3dReferenceDirty(l)) [[unlikely]] return PutGroup<G>(d, l, bits);
  PutReferenceIn<G>(d, l, bits);
}
[[gnu::always_inline]] inline void MarkStageDirty(uint8_t* d, const D3dLayout& l, uint32_t stage) {
  MarkDirtyIn<kD3dStageGroup>(d, l, uint64_t(1) << (31 - stage));
}

inline bool DeviceAccepts(const D3dLayout& l, uint32_t device) { return IsPlainMemory(device, l.device_bytes); }
// The device's host pointer when DeviceAccepts, else null: base + device for a device below the GPU's register window
// or between it and the physical view at 0xE0000000, the full check otherwise.
inline uint8_t* DeviceHost(const Memory& m, const D3dLayout& l, uint32_t device) {
  const uint64_t end = uint64_t(device) + l.device_bytes;
  if (end <= 0x7F000000ull || (device >= 0x80000000u && end <= 0xE0000000ull)) [[likely]] return m.base + device;
  return DeviceAccepts(l, device) ? m.Host(device) : nullptr;
}
// A setter's body, a lambda OnDevice runs: compiled into each of its paths.
#define ANY360_XDK_BODY __attribute__((always_inline))
// What a setter needs of a layout, prepared once for it (SetterNeeds::Plan) and read by each call. `bytes`: in the low
// half the device bytes the call checks, in the high half 0, or 1 when a group is not at its reference place (setters
// marking several groups), or kSetterDeclined when the layout leaves a field or a group unread, which is also how a plan
// starts. For a setter marking one group, its bits in the runtime's word: `mask` byte-swapped as the word is, `top` the
// highest one, `word` the device's offset of the word.
inline constexpr uint64_t kSetterDeclined = uint64_t(2) << 32;
struct SetterPlan {
  uint64_t bytes = kSetterDeclined, mask = 0, top = 0;
  uint32_t word = 0;
};
[[gnu::always_inline]] inline bool FieldRead(uint32_t v) { return v != kD3dUnread; }
template <size_t N>
[[gnu::always_inline]] inline bool FieldRead(const uint32_t (&v)[N]) {
  return std::none_of(v, v + N, [](uint32_t x) { return x == kD3dUnread; });
}
// The bits a setter marks, the layout's size the call checks on the device, the layout's fields the setter reads or writes.
template <D3dDirty kBits, uint32_t D3dLayout::*kExtent, auto... kFields>
struct SetterNeeds {
  static constexpr D3dDirty kDirty = kBits;
  static constexpr uint32_t kGroups = [] {
    uint32_t n = 0;
    for (uint32_t g = 0; g < kD3dDirtyGroupCount; ++g) n += kBits.In(g) != 0;
    return n;
  }();
  static constexpr uint32_t kGroup = [] {
    uint32_t g = 0;
    while (g + 1 < kD3dDirtyGroupCount && kBits.In(g) == 0) ++g;
    return g;
  }();
  static_assert(kGroups != 0);
  static SetterPlan Plan(const D3dLayout& l) {
    SetterPlan plan;
    if (!FieldRead(l.*kExtent) || !(FieldRead(l.*kFields) && ...) || !DirtyRead(l, kBits)) return plan;
    bool moved = false;
    for (uint32_t g = 0; g < kD3dDirtyGroupCount; ++g) {
      if (kBits.In(g) == 0) continue;
      const D3dDirtyGroup& at = kD3dDirtyGroups[g];
      const uint32_t word = DirtyWordOf(l, g), top = D3dReferenceDirty(l) ? at.top : l.dirty_top[g];
      moved |= word != (at.word == 0 ? l.state_dirty : at.word == 1 ? l.fetch_dirty : l.constant_dirty) || top != at.top;
      if (kGroups == 1) {
        const uint64_t bits = std::rotl(kBits.In(g), int(top - at.top));
        plan.word = word, plan.mask = ByteSwap64(bits), plan.top = std::bit_floor(bits);
      }
    }
    plan.bytes = uint64_t(kGroups > 1 && moved) << 32 | l.*kExtent;
    return plan;
  }
};
// Where a call takes its plan: made from the layout given (the host keeps one per setter: SetterPlans in xdk_natives.h).
struct PlanFromLayout {
  template <class Needs>
  static SetterPlan Of(const D3dLayout& l) { return Needs::Plan(l); }
};
// How a setter's body marks its bits. One group: at the plan's place, all of them (Mark) or the `k`th from the top (MarkNth).
struct PlannedMark {
  const SetterPlan& plan;
  [[gnu::always_inline]] void Mark(uint8_t* d, const D3dLayout&) const {
    Store64(d + plan.word, Load64(d + plan.word) | plan.mask);
  }
  [[gnu::always_inline]] void MarkNth(uint8_t* d, const D3dLayout&, uint32_t k) const {
    Store64(d + plan.word, Load64(d + plan.word) | ByteSwap64(plan.top >> k));
  }
};
// Several groups: the reference's words and bits, or the layout's groups.
template <class Needs, bool kReference>
struct GroupsMark {
  [[gnu::always_inline]] void Mark(uint8_t* d, const D3dLayout& l) const {
    if constexpr (kReference) PutReference<Needs::kDirty>(d, l);
    else PutGroups<Needs::kDirty>(d, l);
  }
};
// A setter's `body(host device, mark)` run on the device: base + device for a device below the GPU's register window or
// between it and the physical view at 0xE0000000, or in that view (IsPlainMemory's ranges). A plan's high half puts the
// end past them all. Declined: false.
template <class Needs, class Plans, class Body>
[[gnu::always_inline]] inline bool OnDevice(const Memory& m, const D3dLayout& l, uint32_t device, Body&& body) {
  const SetterPlan& plan = Plans::template Of<Needs>(l);
  const auto low = [device](uint64_t end) __attribute__((always_inline)) {
    return end <= 0x7F000000ull || (device >= 0x80000000u && end <= 0xE0000000ull);
  };
  const uint64_t end = device + plan.bytes;
  uint8_t* d = m.base + device;
  if constexpr (Needs::kGroups == 1) {
    if (!low(end)) [[unlikely]] {
      if (device < 0xE0000000u || end > 0x100000000ull) return false;
      d += m.physical_offset;
    }
    return body(d, PlannedMark{plan});
  } else {
    if (low(end)) [[likely]] return body(d, GroupsMark<Needs, true>{});
    if (plan.bytes >= kSetterDeclined) return false;
    const uint64_t own_end = uint64_t(device) + uint32_t(plan.bytes);
    if (!low(own_end)) [[unlikely]] {
      if (device < 0xE0000000u || own_end > 0x100000000ull) return false;
      d += m.physical_offset;
    }
    if (plan.bytes >> 32) return body(d, GroupsMark<Needs, false>{});
    return body(d, GroupsMark<Needs, true>{});
  }
}

// With separate alpha off, the alpha half of the blend word follows the color half: the color fields copied up
// (source to alpha source, operation to alpha operation, destination to alpha destination) and two bits cleared.
inline uint32_t BlendAlphaFromColor(uint32_t control) {
  const uint32_t color = control & 0xFFFFu;
  const uint32_t alpha = (((color << 4) | (color & 0x1010u)) << 12) & 0xFFFF0000u & ~0x00100000u & ~0x10000000u;
  return alpha | color;
}
// Big-endian words at a host pointer (the device's fields, under the one host pointer IsPlainMemory guarantees).
inline uint32_t At32(const uint8_t* p) { return std::byteswap(Load32(p)); }
inline void Set32(uint8_t* p, uint32_t v) { Store32(p, std::byteswap(v)); }
// The blend word sent: into each render target's, and the four dirty bits of the flush that sends them.
template <class Mark>
[[gnu::always_inline]] inline void StoreTargetBlend(uint8_t* d, const D3dLayout& l, uint32_t word, const Mark& mark) {
  const uint32_t be = std::byteswap(word);
  for (uint32_t target : l.target_blend) Store32(d + target, be);
  mark.Mark(d, l);
}
inline void InsertBits(uint8_t* word, uint32_t mask, uint32_t bits) { Set32(word, (At32(word) & ~mask) | (bits & mask)); }
inline bool Overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size) { return !Disjoint(a, a_size, b, b_size); }

}  // namespace detail

// SetRenderState for one field of the blend word: color source (bits 0-4), operation (5-7), destination (8-12),
// alpha source (16-20), operation (21-23), destination (24-28). The word as set is kept; with blending on it is
// sent (a color field: with its alpha copy unless separate alpha is on; an alpha field: only with separate alpha on).
enum class D3dBlendField : uint32_t { kColorSource, kColorOperation, kColorDestination, kAlphaSource, kAlphaOperation, kAlphaDestination };
struct D3dBlendFieldBits {
  uint32_t shift, mask;
  bool alpha;
};
inline constexpr D3dBlendFieldBits kD3dBlendFields[6] = {{0, 0x1Fu, false},       {5, 0xE0u, false},
                                                          {8, 0x1F00u, false},     {16, 0x1F0000u, true},
                                                          {21, 0xE00000u, true},   {24, 0x1F000000u, true}};

inline bool D3dBlendAccepts(const D3dLayout& l, uint32_t device) {
  return detail::LayoutHas<kD3dBlendDirty>(l, l.blend_extent, l.blend_control, l.blend_flags, l.target_blend[0],
                           l.target_blend[1], l.target_blend[2], l.target_blend[3]) &&
         IsPlainMemory(device, l.blend_extent);
}

using D3dBlendNeeds =
    detail::SetterNeeds<kD3dBlendDirty, &D3dLayout::blend_extent, &D3dLayout::blend_control, &D3dLayout::blend_flags,
                        &D3dLayout::target_blend>;

template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetBlendField(const Memory& m, const D3dLayout& l, uint32_t device, D3dBlendField field, uint32_t value) {
  return detail::OnDevice<D3dBlendNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    const D3dBlendFieldBits bits = kD3dBlendFields[uint32_t(field)];
    const uint32_t flags = detail::At32(d + l.blend_flags);
    const uint32_t control = (detail::At32(d + l.blend_control) & ~bits.mask) | ((value << bits.shift) & bits.mask);
    detail::Set32(d + l.blend_control, control);
    if (!(flags & 0x80000000u)) return true;
    const bool separate = (flags & 0x40000000u) != 0;
    if (bits.alpha) {
      if (separate) detail::StoreTargetBlend(d, l, control, mark);
    } else {
      detail::StoreTargetBlend(d, l, separate ? control : detail::BlendAlphaFromColor(control), mark);
    }
    return true;
  });
}

// SetRenderState_ViewportEnable (Crackdown sub_826B0AA0): PA_CL_VTE_CNTL 0x43F (the viewport's scale and offset
// applied) or, with `value` 0, 0x400 and PA_CL_CLIP_CNTL's clip_disable (bit 16) set; the state's dirty bits 0x20 and
// 0x80. Declined: the device's fields not plain memory.
inline bool D3dSetViewportEnable(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  if (!detail::LayoutHas<kD3dViewportEnableDirty>(l, l.vte_control, l.clip_control) ||
      !IsPlainMemory(device, l.device_bytes))
    return false;
  uint8_t* d = m.Host(device);
  detail::Set32(d + l.vte_control, value ? 0x43Fu : 0x400u);
  detail::Set32(d + l.clip_control, (detail::At32(d + l.clip_control) & ~0x10000u) | (value ? 0u : 0x10000u));
  detail::MarkDirty<kD3dViewportEnableDirty>(d, l);
  return true;
}

// SetRenderState_DepthBias (Crackdown sub_826B0488): `value` a float's bits, kept in the caller's parameter area
// (`stack_word`, the caller's r1 + 28) as the runtime does, then as the front and back polygon offsets (its lfs / stfs
// copy every bit, a signalling NaN's too); PA_SU_SC_MODE_CNTL's poly_offset_front_enable (bit 11) and back_enable (bit 12) set unless
// that side's scale and the offset both equal the runtime's 0.0f (a float comparison: -0 is 0, NaN never equal); the
// dirty bits 42 and 44 of the word at constant_dirty and 0x40 of the state's. The caller runs it with the host's
// denormals kept (the runtime's code turns their flush off first). Declined: memory not plain, or the parameter area
// over the device's fields or the 0.0f.
inline bool D3dSetDepthBias(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value, uint32_t stack_word) {
  if (!detail::LayoutHas<kD3dDepthBiasDirty>(l, l.poly_offset, l.mode_control, l.zero_float) ||
      !IsPlainMemory(device, l.device_bytes) || !IsPlainMemory(stack_word, 4) || !IsPlainMemory(l.zero_float, 4) ||
      detail::Overlap(stack_word, 4, device, l.device_bytes) || detail::Overlap(stack_word, 4, l.zero_float, 4)) {
    return false;
  }
  detail::Put32(m, stack_word, value);
  uint8_t* d = m.Host(device);
  const double zero = double(std::bit_cast<float>(detail::Get32(m, l.zero_float)));
  const double front_scale = double(std::bit_cast<float>(detail::At32(d + l.poly_offset)));
  const double bias = double(std::bit_cast<float>(value));
  detail::Set32(d + l.poly_offset + 4, value);
  detail::Set32(d + l.poly_offset + 12, value);
  const double back_scale = double(std::bit_cast<float>(detail::At32(d + l.poly_offset + 8)));
  const bool front = !(front_scale == zero) || !(bias == zero);
  const bool back = !(back_scale == zero) || !(bias == zero);
  detail::Set32(d + l.mode_control,
                (detail::At32(d + l.mode_control) & ~0x1800u) | (front ? 0x800u : 0u) | (back ? 0x1000u : 0u));
  detail::MarkDirty<kD3dDepthBiasDirty>(d, l);
  return true;
}

// The render state fields set and read as the runtime keeps them in the device's mirror (Crackdown's runtime from
// sub_826AF8B8 to sub_826B03C0, sub_826B3A98, sub_826B2698): each setter writes its register's bits and its dirty
// bits; each getter reads them back. Declined: the device's fields not plain memory, a field the layout leaves
// unknown (0xFFFFFFFF) (and what each one says).
namespace detail {
// fctidz as the recompiled code runs it: NaN to the most negative integer, past the largest to it, and the host's
// truncating conversion otherwise (the most negative integer for what it cannot hold).
inline int64_t ConvertToInt64Truncated(double v) {
  if (v != v) return INT64_MIN;
  if (v > 9223372036854775807.0) return INT64_MAX;
  if (!(v < 9223372036854775808.0) || !(v >= -9223372036854775808.0)) return INT64_MIN;
  return int64_t(v);
}
}  // namespace detail

// The device bytes the command buffer's segment and ring natives read (D6: the host's d3d_draw.h): past the last of
// their fields; 0 when the layout leaves one of their fields or values unknown (0xFFFFFFFF: they decline).
inline uint32_t D3dRingExtent(const D3dLayout& l) {
  const uint32_t last = std::max({l.command_cursor, l.command_end, l.query_flags, l.tiling_flags, l.gpu_done_frame,
                                  l.segment_counter, l.segment_start, l.segment_word, l.segment_saved, l.tiled_recording,
                                  l.pending_segments, l.segment_chain, l.ring_write, l.capture_interface,
                                  l.ring_callback, l.segment_top});
  const uint32_t values = std::max({l.direct_scratch_mask, l.no_segment_mask, l.top_round_mask, l.segment_tag_mask,
                                    l.recording_mask});
  if (last == 0xFFFFFFFFu || values == 0xFFFFFFFFu) return 0;
  return std::max(last, l.segment_saved + 4) + 4;
}

namespace detail {
struct DeviceSpan {
  uint32_t offset, bytes;
};
// Past the last byte of the spans; 0xFFFFFFFF (no device is plain memory that far) when one is unknown.
inline uint32_t ExtentOf(std::initializer_list<DeviceSpan> spans) {
  uint32_t end = 0;
  for (const DeviceSpan& s : spans) {
    if (s.offset == 0xFFFFFFFFu) return 0xFFFFFFFFu;
    end = std::max(end, s.offset + s.bytes);
  }
  return end;
}
}  // namespace detail

// The device bytes the swap packet reads (the host's d3d_draw.h SwapPacket).
inline uint32_t D3dSwapExtent(const D3dLayout& l) {
  return detail::ExtentOf({{l.command_cursor, 4}, {l.command_limit, 4}, {l.command_end, 4}, {l.query_flags, 1},
                           {l.fence_scratch, 4}, {l.present_mode, 4}, {l.mark_ring, 4}, {l.mark_mode, 4},
                           {l.mark_read, 4}, {l.mark_write, 4}});
}

// The device bytes the resource lock reads (the host's d3d_draw.h ResourceLock), the device whole.
inline uint32_t D3dLockExtent(const D3dLayout& l) {
  return detail::ExtentOf({{l.device_bytes, 0}, {l.owner_thread, 4}, {l.pending_range, 8}, {l.command_cursor, 4},
                           {l.command_limit, 4}, {l.command_end, 4}});
}

// The device bytes the tiling's natives read (the host's d3d_draw.h: TileSelect, the tiled recording's brackets,
// BeginTiling, EndTiling).
inline uint32_t D3dTilingExtent(const D3dLayout& l) {
  return detail::ExtentOf(
      {{l.state_dirty, 8},         {l.state_busy, 8},           {l.command_cursor, 4},     {l.command_limit, 4},
       {l.command_end, 4},         {l.surface_info, 4},         {l.blend_flags, 4},        {l.query_flags, 1},
       {l.tiling_flags, 1},        {l.tiling_options, 1},       {l.fence_shift, 4},        {l.surfaces, 20},
       {l.tile_bins, 8},           {l.bin_mask_set, 4},         {l.tiled_depth_state, 4},  {l.tiled_depth, 4},
       {l.tiled_surfaces, 20},     {l.tile_count, 4},           {l.tile_rects, 16 * 15},   {l.tile_offsets, 8 * 15},
       {l.tile_values, 4 * 15},    {l.tiling_hiz_pitch, 4},     {l.tiling_hiz_height, 4},  {l.tiled_size, 8},
       {l.tiling_begin_flags, 4},  {l.clear_color, 16},         {l.clear_depth, 4},        {l.clear_stencil, 4},
       {l.tiled_recording, 8},     {l.segment_saved, 8},        {l.tile_lists[0], 16},     {l.tile_lists[1], 16},
       {l.segment_chain, 20},      {l.saved_chain, 20},         {l.saved_command, 24},     {l.ring_write, 4},
       {l.ring_base, 4},           {l.ring_wrap, 4},            {l.segment_top, 4},        {l.segment_word, 8},
       {l.segment_start, 4},       {l.capture_interface, 4},    {l.ring_callback, 4}});
}

// SetRenderState_CullMode (sub_826AF8B8): PA_SU_SC_MODE_CNTL bits 0-2 from `value`; dirty 0x40.
using D3dCullModeNeeds =
    detail::SetterNeeds<kD3dCullModeDirty, &D3dLayout::device_bytes, &D3dLayout::mode_control>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetCullMode(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  return detail::OnDevice<D3dCullModeNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    detail::InsertBits(d + l.mode_control, 7u, value);
    mark.Mark(d, l);
    return true;
  });
}
// SetRenderState_AlphaTestEnable (sub_826AF918): RB_COLORCONTROL bit 3 from `value` bit 0; dirty 0x200 and 0x40000.
using D3dAlphaTestEnableNeeds =
    detail::SetterNeeds<kD3dAlphaTestDirty, &D3dLayout::device_bytes, &D3dLayout::color_control>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetAlphaTestEnable(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  return detail::OnDevice<D3dAlphaTestEnableNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    detail::InsertBits(d + l.color_control, 8u, value << 3);
    mark.Mark(d, l);
    return true;
  });
}
// SetRenderState_AlphaFunc (sub_826AFDE0): RB_COLORCONTROL bits 0-2 from `value`; dirty 0x200.
using D3dAlphaFuncNeeds =
    detail::SetterNeeds<kD3dAlphaFuncDirty, &D3dLayout::device_bytes, &D3dLayout::color_control>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetAlphaFunc(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  return detail::OnDevice<D3dAlphaFuncNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    detail::InsertBits(d + l.color_control, 7u, value);
    mark.Mark(d, l);
    return true;
  });
}
// SetRenderState_BlendFactor (sub_826AFE10): a D3DCOLOR (A8R8G8B8) into RB_BLEND_RED-ALPHA, each byte times the
// runtime's scale as a float (through a double, as its fcfid/frsp/fmuls); dirty bits 33-36. The caller runs it with
// the host's denormals kept (the runtime's code turns their flush off).
using D3dBlendFactorNeeds =
    detail::SetterNeeds<kD3dBlendFactorDirty, &D3dLayout::device_bytes, &D3dLayout::blend_byte_scale,
                        &D3dLayout::blend_color>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetBlendFactor(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t color) {
  if (!IsPlainMemory(l.blend_byte_scale, 4)) return false;
  return detail::OnDevice<D3dBlendFactorNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    const double scale = double(std::bit_cast<float>(detail::Get32(m, l.blend_byte_scale)));
    const uint32_t shifts[4] = {16, 8, 0, 24};  // red, green, blue, alpha
    for (uint32_t k = 0; k < 4; ++k) {
      const double channel = double(float(double((color >> shifts[k]) & 0xFFu)));
      detail::Set32(d + l.blend_color + 4 * k, std::bit_cast<uint32_t>(float(channel * scale)));
    }
    mark.Mark(d, l);
    return true;
  });
}
// SetRenderState_ZEnable (sub_826AFFD8): `value` kept as the title set it; RB_DEPTHCONTROL bit 1 from its bit 0 with a
// depth surface bound, else 0; dirty 0x800 and 0x20000.
using D3dZEnableNeeds =
    detail::SetterNeeds<kD3dZEnableDirty, &D3dLayout::device_bytes, &D3dLayout::depth_enable_set,
                        &D3dLayout::surfaces, &D3dLayout::depth_control>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetZEnable(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  return detail::OnDevice<D3dZEnableNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    detail::Set32(d + l.depth_enable_set, value);
    const uint32_t z = detail::At32(d + l.surfaces + 16) ? value : 0u;
    detail::InsertBits(d + l.depth_control, 2u, z << 1);
    mark.Mark(d, l);
    return true;
  });
}
// SetRenderState_ZWriteEnable (sub_826B0018): RB_DEPTHCONTROL bit 2 from `value` bit 0; dirty 0x800.
using D3dZWriteEnableNeeds =
    detail::SetterNeeds<kD3dZWriteDirty, &D3dLayout::device_bytes, &D3dLayout::depth_control>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetZWriteEnable(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  return detail::OnDevice<D3dZWriteEnableNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    detail::InsertBits(d + l.depth_control, 4u, value << 2);
    mark.Mark(d, l);
    return true;
  });
}
// SetRenderState_ClipPlaneEnable (sub_826B0358): the clip plane word 0x1000 with any plane on (`value` not 0), and
// PA_CL_CLIP_CNTL's low 6 bits cleared and `value` ORed in (all of it, as the runtime does); dirty 0x80 and bit 44.
using D3dClipPlaneEnableNeeds =
    detail::SetterNeeds<kD3dClipPlaneEnableDirty, &D3dLayout::device_bytes, &D3dLayout::clip_plane_flag,
                        &D3dLayout::clip_control>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetClipPlaneEnable(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  return detail::OnDevice<D3dClipPlaneEnableNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    detail::Set32(d + l.clip_plane_flag, value ? 0x1000u : 0u);
    detail::Set32(d + l.clip_control, (detail::At32(d + l.clip_control) & 0xFFFFFFC0u) | value);
    mark.Mark(d, l);
    return true;
  });
}
// SetRenderState_SlopeScaleDepthBias (sub_826B03C0): `value` a float's bits, kept in the caller's parameter area
// (`stack_word`) as the runtime does; times the runtime's factor (a float product through a double) into both
// polygon offset scales; PA_SU_SC_MODE_CNTL's poly offset enables (bits 11, 12) set unless the scale and that side's
// offset both equal the runtime's 0.0f; dirty bits 45 and 43 of the constants' word and 0x40. The caller runs it with
// the host's denormals kept. Declined as DepthBias is, and with the factor not plain or under the parameter area.
inline bool D3dSetSlopeScaleDepthBias(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value,
                                      uint32_t stack_word) {
  if (!detail::LayoutHas<kD3dSlopeScaleDirty>(l, l.poly_offset, l.mode_control, l.zero_float, l.slope_scale_factor)) [[unlikely]] return false;
  if (!detail::DeviceAccepts(l, device) || !IsPlainMemory(stack_word, 4) || !IsPlainMemory(l.zero_float, 4) ||
      !IsPlainMemory(l.slope_scale_factor, 4) || detail::Overlap(stack_word, 4, device, l.device_bytes) ||
      detail::Overlap(stack_word, 4, l.zero_float, 4) || detail::Overlap(stack_word, 4, l.slope_scale_factor, 4)) {
    return false;
  }
  detail::Put32(m, stack_word, value);
  uint8_t* d = m.Host(device);
  const double factor = double(std::bit_cast<float>(detail::Get32(m, l.slope_scale_factor)));
  const double scale = double(float(double(std::bit_cast<float>(value)) * factor));
  const double zero = double(std::bit_cast<float>(detail::Get32(m, l.zero_float)));
  const uint32_t stored = std::bit_cast<uint32_t>(float(scale));
  detail::Set32(d + l.poly_offset, stored);
  detail::Set32(d + l.poly_offset + 8, stored);
  const double front_offset = double(std::bit_cast<float>(detail::At32(d + l.poly_offset + 4)));
  const double back_offset = double(std::bit_cast<float>(detail::At32(d + l.poly_offset + 12)));
  const bool front = !(scale == zero) || !(front_offset == zero);
  const bool back = !(scale == zero) || !(back_offset == zero);
  detail::InsertBits(d + l.mode_control, 0x1800u, (front ? 0x800u : 0u) | (back ? 0x1000u : 0u));
  detail::MarkDirty<kD3dSlopeScaleDirty>(d, l);
  return true;
}
// SetIndices (sub_826B3A98): the index buffer bound; dirty 0x80000.
using D3dIndicesNeeds =
    detail::SetterNeeds<kD3dIndicesDirty, &D3dLayout::device_bytes, &D3dLayout::index_buffer>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetIndices(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t buffer) {
  return detail::OnDevice<D3dIndicesNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    detail::Set32(d + l.index_buffer, buffer);
    mark.Mark(d, l);
    return true;
  });
}
// SetClipPlane (sub_826B2698): plane `index` (0-5) from the 16 bytes at `plane`; its dirty bit (54 - index) in the
// constants' word. Declined: another index (the runtime would write past the planes), the plane over the device.
using D3dClipPlaneNeeds =
    detail::SetterNeeds<kD3dClipPlanesDirty, &D3dLayout::device_bytes, &D3dLayout::clip_planes>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetClipPlane(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t index, uint32_t plane) {
  if (index > 5 || !IsPlainMemory(plane, 16) || detail::Overlap(plane, 16, device, l.device_bytes)) return false;
  return detail::OnDevice<D3dClipPlaneNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    std::memcpy(d + l.clip_planes + 16 * index, m.Host(plane), 16);
    mark.MarkNth(d, l, index);
    return true;
  });
}

// The getters (r3 the value): GetRenderState_CullMode (sub_826AF8D8), AlphaTestEnable (sub_826AF940), BlendEnable
// (sub_826AF9D0, the blend flags' bit 31), SrcBlend (sub_826AFAF0) and DestBlend (sub_826AFB80, the blend word as set),
// AlphaFunc (sub_826AFE00), ZWriteEnable (sub_826B0038).
enum class D3dRenderStateRead : uint32_t {
  kCullMode, kAlphaTestEnable, kBlendEnable, kSrcBlend, kDestBlend, kAlphaFunc, kZWriteEnable
};
inline bool D3dGetRenderState(const Memory& m, const D3dLayout& l, uint32_t device, D3dRenderStateRead state,
                              uint32_t& value) {
  const uint32_t field = state == D3dRenderStateRead::kCullMode                                            ? l.mode_control
                         : state == D3dRenderStateRead::kZWriteEnable                                      ? l.depth_control
                         : state == D3dRenderStateRead::kBlendEnable                                       ? l.blend_flags
                         : state == D3dRenderStateRead::kSrcBlend || state == D3dRenderStateRead::kDestBlend ? l.blend_control
                                                                                                           : l.color_control;
  if (!detail::LayoutHas<D3dDirty{}>(l, field)) [[unlikely]] return false;
  const uint8_t* d = detail::DeviceHost(m, l, device);
  if (!d) return false;
  switch (state) {
    case D3dRenderStateRead::kCullMode: value = detail::At32(d + l.mode_control) & 7u; break;
    case D3dRenderStateRead::kAlphaTestEnable: value = (detail::At32(d + l.color_control) >> 3) & 1u; break;
    case D3dRenderStateRead::kBlendEnable: value = detail::At32(d + l.blend_flags) >> 31; break;
    case D3dRenderStateRead::kSrcBlend: value = detail::At32(d + l.blend_control) & 0x1Fu; break;
    case D3dRenderStateRead::kDestBlend: value = (detail::At32(d + l.blend_control) >> 8) & 0x1Fu; break;
    case D3dRenderStateRead::kAlphaFunc: value = detail::At32(d + l.color_control) & 7u; break;
    case D3dRenderStateRead::kZWriteEnable: value = (detail::At32(d + l.depth_control) >> 2) & 1u; break;
  }
  return true;
}
// GetRenderState_BlendFactor (sub_826AFEB0): RB_BLEND_RED-ALPHA back to a D3DCOLOR, each float times the runtime's
// scale plus its rounding term (a fused multiply-add rounded to a float), converted as fctidz does, its low byte
// kept. The caller runs it with the host's denormals kept.
inline bool D3dGetBlendFactor(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t& color) {
  if (!detail::LayoutHas<D3dDirty{}>(l, l.blend_color, l.blend_float_scale, l.blend_rounding) ||
      !detail::DeviceAccepts(l, device) || !IsPlainMemory(l.blend_float_scale, 4) || !IsPlainMemory(l.blend_rounding, 4))
    return false;
  const double scale = double(std::bit_cast<float>(detail::Get32(m, l.blend_float_scale)));
  const double rounding = double(std::bit_cast<float>(detail::Get32(m, l.blend_rounding)));
  const uint8_t* d = m.Host(device + l.blend_color);
  auto byte = [&](uint32_t k) {
    const double v = double(std::bit_cast<float>(detail::At32(d + 4 * k)));
    return uint32_t(uint64_t(detail::ConvertToInt64Truncated(double(float(std::fma(v, scale, rounding)))))) & 0xFFu;
  };
  color = byte(3) << 24 | byte(0) << 16 | byte(1) << 8 | byte(2);
  return true;
}

// SetSamplerState for a stage's anisotropy (sub_826B1580): r5 an index into the runtime's table of anisotropic bits,
// kept in the stage's byte; when the fetch constant's word 4 has a filter flag (bit 10 or 11), word 3's bits 25-27 from
// the table's entry and the stage's fetch dirty bit. Declined: stage past 31, the table's entry not plain or in the
// device.
using D3dSamplerAnisotropyNeeds =
    detail::SetterNeeds<kD3dAnyStageDirty, &D3dLayout::device_bytes, &D3dLayout::fetch_constants,
                        &D3dLayout::sampler_filter_table, &D3dLayout::stage_filter_index>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetSamplerAnisotropy(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t stage, uint32_t index) {
  if (stage >= 32) return false;
  return detail::OnDevice<D3dSamplerAnisotropyNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    uint8_t* f = d + l.fetch_constants + 24 * stage;
    if (detail::At32(f + 16) & 0xC00u) {
      const uint32_t table_at = l.sampler_filter_table + ((index << 2) & 0xFFFFFFFCu);
      if (!IsPlainMemory(table_at, 4) || detail::Overlap(table_at, 4, device, l.device_bytes)) return false;
      detail::InsertBits(f + 12, 0x0E000000u, std::rotl(detail::Get32(m, table_at), 25));
      mark.MarkNth(d, l, stage);
    }
    d[l.stage_filter_index + stage] = uint8_t(index);
    return true;
  });
}
// SetSamplerState for one of the stage's LOD byte's flags (sub_826B1270: bit 1, from r5 << 1; sub_826B13F8: bit 0, from
// r5; all of r5 ORed in, as the runtime does): the byte kept, word 4's low two bits recomputed from word 3 and that
// value (the 32 bits the runtime holds, not the byte), the stage's fetch dirty bit. Declined: stage past 31.
using D3dSamplerLodFlagNeeds =
    detail::SetterNeeds<kD3dAnyStageDirty, &D3dLayout::device_bytes, &D3dLayout::fetch_constants,
                        &D3dLayout::stage_lod_limit>;
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetSamplerLodFlag(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t stage, uint32_t value,
                                 uint32_t bit) {
  if (stage >= 32) return false;
  return detail::OnDevice<D3dSamplerLodFlagNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    uint8_t* f = d + l.fetch_constants + 24 * stage;
    const uint32_t limit = (uint32_t(d[l.stage_lod_limit + stage]) & ~(1u << bit)) | (value << bit);
    const uint32_t f3 = detail::At32(f + 12);
    const uint32_t mixed = (f3 & 0x80080000u) | (std::rotr(f3, 1) & 0x7FF7FFFFu);
    const uint32_t mask = (limit >> 2) - 1u;
    const uint32_t low = (((mixed >> 19) & 0xFFFu) & mask) + (limit & ~mask);
    detail::InsertBits(f + 16, 3u, low);
    d[l.stage_lod_limit + stage] = uint8_t(limit);
    mark.MarkNth(d, l, stage);
    return true;
  });
}

namespace detail {
// The tiling's surfaces as the runtime checks them: flags' tiled_mask, or tiled_match_mask with each bound surface the recorded one
// (or none bound there).
inline bool SurfacesTiled(const uint8_t* d, const D3dLayout& l) {
  const uint8_t flags = d[l.tiling_flags];
  if (flags & l.tiled_mask) return true;
  if (!(flags & l.tiled_match_mask)) return false;
  for (uint32_t k = 0; k < 5; ++k) {
    const uint32_t bound = At32(d + l.surfaces + 4 * k);
    if (At32(d + l.tiled_surfaces + 4 * k) != bound && bound != 0) return false;
  }
  return true;
}
// The draws' predicated-query variant (tiling flags' query_mask): no bin mask set, the surfaces tiled, no_query_mask's
// flags off, and query_options_mask's option on or the pending bytes it needs 0 (query_pending of them).
inline bool QueryPendingClear(const uint8_t* d, const D3dLayout& l) {
  return l.query_pending == 0 || (d[l.tiling_pending[1]] == 0 && (l.query_pending == 1 || d[l.tiling_pending[0]] == 0));
}
inline void SetTilingQuery(uint8_t* d, const D3dLayout& l) {
  const bool query = At32(d + l.bin_mask_set) == 0 && SurfacesTiled(d, l) && !(d[l.tiling_flags] & l.no_query_mask) &&
                     ((l.query_options_mask && (d[l.tiling_options] & l.query_options_mask)) || QueryPendingClear(d, l));
  d[l.tiling_flags] = uint8_t((d[l.tiling_flags] & ~l.query_mask) | (query ? l.query_mask : 0));
}
// The device's fields the surface setters touch, and the surface's words they read (24-39, the helper's too).
inline bool SurfaceSetterAccepts(const D3dLayout& l, const D3dDirty& dirty, uint32_t device, uint32_t surface) {
  return LayoutHas(l, dirty, l.surfaces, l.color_info, l.tiling_flags, l.tiled_surfaces, l.bin_mask_set, l.tiling_options,
                   l.tiled_mask, l.tiled_match_mask, l.query_mask, l.no_query_mask, l.query_options_mask, l.query_pending) &&
         (l.query_pending == 0 || l.tiling_pending[1] != kD3dUnread) &&
         (l.query_pending < 2 || l.tiling_pending[0] != kD3dUnread) &&
         IsPlainMemory(device, l.device_bytes) &&
         (surface == 0 || (IsPlainMemory(surface, 40) && !Overlap(surface, 40, device, l.device_bytes)));
}
}  // namespace detail

// SetRenderTarget (Crackdown sub_826B1EE0): target `index` (0-3) bound to `surface` (0: none). A surface's word 28
// becomes the target's COLOR_INFO with dirty bit 56 (index 0) or 55 - index; a 2_10_10_10 format (2, 3, 10, 12)
// whose _AS_ bit (19) is not what the target's word says is switched to the other variant in the surface and the
// mirror. Target 0 then has the viewport and scissor set to its surface, or to the depth surface without one:
// `viewport_of(surface)`, the runtime's function (it writes the device), and the predicated-query flag set again.
// Last the target's color write mask (0 with no surface bound) and dirty bit 37. Declined: index past 3, memory not
// plain, the surface over the device, a runtime that also keeps a bit for the target's format (target_format_mask).
template <class ViewportOf>
inline bool D3dSetRenderTarget(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t index, uint32_t surface,
                               ViewportOf&& viewport_of) {
  if (index > 3 || !detail::SurfaceSetterAccepts(l, kD3dRenderTargetDirty, device, surface) ||
      !detail::LayoutHas<D3dDirty{}>(l, l.target_as_wide, l.color_mask, l.color_mask_set) || l.target_format_mask != 0)
    return false;
  uint8_t* d = m.Host(device);
  detail::Set32(d + l.surfaces + 4 * index, surface);
  if (surface) {
    uint8_t* s = m.Host(surface);
    const uint32_t slot = index ? index + 1 : 0;
    const uint64_t dirty = (uint64_t(1) << 63) >> (7 + slot);
    uint8_t* info = d + l.color_info + 4 * slot;
    const uint32_t word = detail::At32(s + 28);
    detail::Set32(info, word);
    detail::MarkDirtyIn<kD3dSurfaceGroup>(d, l, dirty);
    const uint32_t wide = detail::At32(d + l.target_as_wide + 4 * index);
    const uint32_t format = (word >> 16) & 0xF;
    if ((format == 2 || format == 3 || format == 10 || format == 12) && ((word >> 19) & 1) != wide) {
      const uint32_t keep = wide - 1;  // all ones for 0: the narrow format; 0 for 1: the wide one
      const uint32_t other = ((((format >> 1) - 3) & keep) | (((format + 3) << 1) & ~keep)) & 0xF;
      detail::Set32(s + 28, (word & ~0xF0000u) | other << 16);
      detail::Set32(info, (detail::At32(info) & ~0xF0000u) | other << 16);
    }
  }
  if (index == 0) {
    const uint32_t target = surface ? surface : detail::At32(d + l.surfaces + 16);
    if (target) viewport_of(target);
    detail::SetTilingQuery(d, l);
  }
  const uint32_t mask = detail::At32(d + l.surfaces + 4 * index) ? detail::At32(d + l.color_mask_set + 4 * index) : 0;
  const uint32_t shift = 4 * index;
  detail::Set32(d + l.color_mask, (detail::At32(d + l.color_mask) & ~(0xFu << shift)) | (mask & 0xF) << shift);
  detail::MarkDirty<D3dDirty{.state = uint64_t(1) << 37}>(d, l);
  return true;
}

// SetDepthStencilSurface (Crackdown sub_826B2218): the depth surface bound (0: none). A surface: with no render
// target 0, the viewport and scissor set to it first (`viewport_of(surface)`, the runtime's function); its word 28
// to DEPTH_INFO, word 32 to 0x2203's word and its bit 0 to the depth flags' depth_word_mask; when tiled (tiling_options_mask and the
// surfaces tiled) SURFACE_INFO's hi-z pitch (bits 18-31) from the tiling's; dirty bits 55, 8 and 17. None: 0x2203's
// low 4 bits and the depth flags' bit cleared, dirty bit 8. Then the predicated-query flag, DEPTHCONTROL's z and
// stencil enables as the title set them (0 with no surface bound), dirty bits 11 and 17. Declined: memory not plain,
// the surface over the device.
template <class ViewportOf>
inline bool D3dSetDepthStencilSurface(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t surface,
                                      ViewportOf&& viewport_of) {
  if (!detail::SurfaceSetterAccepts(l, kD3dDepthSurfaceDirty, device, surface) ||
      !detail::LayoutHas<D3dDirty{}>(l, l.depth_word, l.depth_flags, l.surface_info, l.tiling_hiz_pitch, l.depth_control,
                         l.depth_enable_set, l.stencil_enable_set, l.tiling_options_mask, l.depth_word_mask))
    return false;
  uint8_t* d = m.Host(device);
  detail::Set32(d + l.surfaces + 16, surface);
  if (surface) {
    if (detail::At32(d + l.surfaces) == 0) viewport_of(surface);
    const uint8_t* s = m.Host(surface);
    const bool tiled = (d[l.tiling_options] & l.tiling_options_mask) != 0;
    detail::Set32(d + l.color_info + 4, detail::At32(s + 28));
    const uint32_t word = detail::At32(s + 32);
    detail::Set32(d + l.depth_word, word);
    d[l.depth_flags] = uint8_t((d[l.depth_flags] & ~l.depth_word_mask) | (word & 1 ? l.depth_word_mask : 0));
    if (tiled && detail::SurfacesTiled(d, l)) {
      detail::Set32(d + l.surface_info,
                    (detail::At32(d + l.surface_info) & 0x3FFFFu) | detail::At32(d + l.tiling_hiz_pitch) << 18);
    }
    detail::MarkDirty<D3dDirty{.state = (uint64_t(1) << 55) | 0x100 | 0x20000}>(d, l);
  } else {
    detail::Set32(d + l.depth_word, detail::At32(d + l.depth_word) & ~0xFu);
    d[l.depth_flags] &= uint8_t(~l.depth_word_mask);
    detail::MarkDirty<D3dDirty{.state = 0x100}>(d, l);
  }
  detail::SetTilingQuery(d, l);
  const bool bound = detail::At32(d + l.surfaces + 16) != 0;
  const uint32_t z = bound ? detail::At32(d + l.depth_enable_set) : 0;
  detail::Set32(d + l.depth_control, (detail::At32(d + l.depth_control) & ~2u) | (z & 1) << 1);
  const uint32_t stencil = detail::At32(d + l.surfaces + 16) != 0 ? detail::At32(d + l.stencil_enable_set) : 0;
  detail::Set32(d + l.depth_control, (detail::At32(d + l.depth_control) & ~1u) | (stencil & 1));
  detail::MarkDirty<D3dDirty{.state = 0x800 | 0x20000}>(d, l);
  return true;
}

// SetRenderState for blending on or off (`value` bit 0): kept in the flags; the word sent is ONE/ZERO (0x00010001)
// when off.
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetBlendEnable(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  return detail::OnDevice<D3dBlendNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    const uint32_t flags = (detail::At32(d + l.blend_flags) & 0x7FFFFFFFu) | (value << 31);
    detail::Set32(d + l.blend_flags, flags);
    const uint32_t control = detail::At32(d + l.blend_control);
    uint32_t word = (flags & 0x40000000u) ? control : detail::BlendAlphaFromColor(control);
    if (value == 0) word = 0x00010001u;
    detail::StoreTargetBlend(d, l, word, mark);
    return true;
  });
}

// SetRenderState for separate alpha blending (`value` bit 0): kept in the flags; the word sent with the alpha half
// copied from the color half when off, ONE/ZERO when blending is off.
template <class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetSeparateAlphaBlend(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t value) {
  return detail::OnDevice<D3dBlendNeeds, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    const uint32_t flags = (detail::At32(d + l.blend_flags) & ~0x40000000u) | ((value & 1u) << 30);
    detail::Set32(d + l.blend_flags, flags);
    uint32_t word = detail::At32(d + l.blend_control);
    if (value == 0) word = detail::BlendAlphaFromColor(word);
    if (!(flags & 0x80000000u)) word = 0x00010001u;
    detail::StoreTargetBlend(d, l, word, mark);
    return true;
  });
}

// SetVertexShaderConstantB / SetPixelShaderConstantB (`pixel`): `count` registers from `first`, bit 0 of each word
// at `source` into the device's bits, and the constants' dirty bit. The runtime loops 2^32 times on a count of 0:
// declined, as are counts past 256, a register past 2^32 and a source that overlaps the device's words.
inline bool D3dBoolConstantsAccepts(const D3dLayout& l, uint32_t device, bool pixel, uint32_t first, uint32_t source,
                                    uint32_t count, Range& words) {
  if (!detail::LayoutHas<kD3dConstantsDirty>(l, l.bool_constants[pixel])) return false;
  if (count == 0 || count > 256 || uint64_t(first) + count > 0x100000000ull) return false;
  const uint32_t first_word = uint32_t(device + ((((first >> 5) + l.bool_constants[pixel] / 4) << 2)));
  const uint32_t last_word = uint32_t(device + (((((first + count - 1) >> 5) + l.bool_constants[pixel] / 4) << 2)));
  if (last_word < first_word) return false;
  const uint32_t dirty_at = detail::DirtyWordOf(l, kD3dConstantGroup);
  words = {first_word, last_word - first_word + 4};
  return IsPlainMemory(words.at, words.size) && IsPlainMemory(source, 4 * count) &&
         IsPlainMemory(device + dirty_at, 8) && !detail::Overlap(words.at, words.size, source, 4 * count) &&
         !detail::Overlap(device + dirty_at, 8, source, 4 * count) &&
         !detail::Overlap(device + dirty_at, 8, words.at, words.size);
}
inline bool D3dSetBoolConstants(const Memory& m, const D3dLayout& l, uint32_t device, bool pixel, uint32_t first,
                                uint32_t source, uint32_t count) {
  Range words;
  if (!D3dBoolConstantsAccepts(l, device, pixel, first, source, count, words)) return false;
  // A word at a time: the bits of its registers gathered, then one read and one write of the device's word.
  uint32_t i = 0;
  while (i < count) {
    const uint32_t reg = first + i;
    const uint32_t address = words.at + 4 * ((reg >> 5) - (first >> 5));
    const uint32_t in_word = std::min(32 - (reg & 31), count - i);
    uint32_t set = 0, mask = 0;
    for (uint32_t k = 0; k < in_word; ++k) {
      const uint32_t bit = (reg + k) & 31;
      set |= (detail::Get32(m, source + 4 * (i + k)) & 1u) << bit;
      mask |= 1u << bit;
    }
    detail::Put32(m, address, (detail::Get32(m, address) & ~mask) | set);
    i += in_word;
  }
  detail::MarkDirty<kD3dConstantsDirty>(m.Host(device), l);
  return true;
}

// SetVertexShaderConstantI / SetPixelShaderConstantI (`pixel`): `count` registers from `first`, each 16 bytes at
// `source` (four integers, of which the runtime keeps the low bytes of the first three: count, start, step) packed
// into the device's word, and the constants' dirty bit. Declined as the bool constants are.
inline bool D3dIntConstantsAccepts(const D3dLayout& l, uint32_t device, bool pixel, uint32_t first, uint32_t source,
                                   uint32_t count, Range& words) {
  if (!detail::LayoutHas<kD3dConstantsDirty>(l, l.int_constants[pixel])) return false;
  if (count == 0 || count > 256) return false;
  const uint32_t at = uint32_t(device + (((first + l.int_constants[pixel] / 4) << 2) & 0xFFFFFFFCu));
  const uint32_t dirty_at = detail::DirtyWordOf(l, kD3dConstantGroup);
  words = {at, 4 * count};
  return IsPlainMemory(words.at, words.size) && IsPlainMemory(source, 16 * count) &&
         IsPlainMemory(device + dirty_at, 8) && !detail::Overlap(words.at, words.size, source, 16 * count) &&
         !detail::Overlap(device + dirty_at, 8, source, 16 * count) &&
         !detail::Overlap(device + dirty_at, 8, words.at, words.size);
}
inline bool D3dSetIntConstants(const Memory& m, const D3dLayout& l, uint32_t device, bool pixel, uint32_t first,
                               uint32_t source, uint32_t count) {
  Range words;
  if (!D3dIntConstantsAccepts(l, device, pixel, first, source, count, words)) return false;
  const uint8_t* in = m.Host(source);
  uint8_t* out = m.Host(words.at);
  for (uint32_t i = 0; i < count; ++i, in += 16, out += 4) {
    out[0] = 0, out[1] = in[11], out[2] = in[7], out[3] = in[3];
  }
  detail::MarkDirty<kD3dConstantsDirty>(m.Host(device), l);
  return true;
}

// The resource binders (SetTexture, SetStreamSource). Binding a resource in a slot replaces the one there: the old
// one is marked as used by the GPU until the commands so far are done, by one of two means. With a fence pending
// (the device's word at resource_fence), that fence goes into the resource (its word at +8). Otherwise, when the
// resource's first word has a bit of the device's busy mask, the resource goes into the device's release list: a
// record of two words (the resource's address >> 2, then 0xFFFFFFFF) at the list's cursor. The record's first word
// keeps the top bit of the function's own stack word it builds the record in, which the function never sets (its
// value is whatever an earlier call left there, below the caller's stack pointer: `stack_word`, read and written
// the same way here). A list block that is full makes the runtime take a new one from the command buffer: declined.
namespace detail {
struct Release {
  enum Kind { kNone, kFence, kRecord } kind = kNone;
  uint32_t old = 0, fence = 0, record = 0;
};
inline bool PlanRelease(const Memory& m, const D3dLayout& l, const uint8_t* d, uint32_t device, uint32_t old,
                        uint32_t stack_word, Release& r) {
  r = {};
  r.old = old;
  if (!old) return true;
  if (!IsPlainMemory(old, 12) || Overlap(old, 12, device, l.device_bytes)) return false;
  r.fence = At32(d + l.resource_fence);
  if (r.fence) {
    r.kind = Release::kFence;
    return true;
  }
  if (!(At32(d + l.resource_busy_mask) & At32(m.Host(old)))) return true;
  const uint32_t cursor = At32(d + l.release_cursor), end = At32(d + l.release_end);
  if (cursor >= end) return false;  // a new block: the runtime's own code
  if (!IsPlainMemory(cursor, 8) || Overlap(cursor, 8, device, l.device_bytes) || Overlap(cursor, 8, old, 12) ||
      !IsPlainMemory(stack_word, 8) || Overlap(stack_word, 8, device, l.device_bytes) || Overlap(stack_word, 8, old, 12) ||
      Overlap(stack_word, 8, cursor, 8))
    return false;
  r.kind = Release::kRecord;
  r.record = cursor;
  return true;
}
inline void DoRelease(const Memory& m, const D3dLayout& l, uint8_t* d, const Release& r, uint32_t stack_word) {
  if (r.kind == Release::kFence) {
    Set32(m.Host(r.old + 8), r.fence);
  } else if (r.kind == Release::kRecord) {
    const uint32_t first = (At32(m.Host(stack_word)) & 0x80000000u) | (r.old >> 2);
    Set32(m.Host(stack_word), first);
    Set32(m.Host(stack_word + 4), 0xFFFFFFFFu);
    Set32(m.Host(r.record), first);
    Set32(m.Host(r.record + 4), 0xFFFFFFFFu);
    Set32(d + l.release_cursor, r.record + 8);
  }
}
// A GPU address from a CPU one, as the runtime makes it: the low 29 bits, plus 4 KB when the top 12 bits + 512
// carry into bit 12 (the physical view's pages at 0xE0000000 and up start 4 KB further).
inline uint32_t GpuAddress(uint32_t cpu, uint32_t low_mask) { return (((cpu >> 20) + 512) & 0x1000u) + (cpu & low_mask); }
}  // namespace detail

// SetTexture: r4 the stage, r5 the texture (its fetch constant's six words at +28, as built at its creation) or 0,
// r6 the fetch constants' dirty bits; r1 the caller's stack pointer (the function's own record word at r1 less the
// layout's texture_record).
// The stage's fetch constant takes the texture's, keeping some of the slot's own bits (the sampler state's), the
// mip range clamped by the stage's limits; the slot's pointer takes the texture, the old one is released.
inline bool D3dSetTexture(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t stage, uint32_t texture,
                          uint64_t dirty, uint32_t stack_pointer) {
  if (!detail::LayoutHas<kD3dAnyStageDirty>(l, l.fetch_constants, l.texture_bound, l.texture_mip_floor,
                         l.texture_mip_ceiling, l.resource_fence, l.resource_busy_mask, l.release_cursor, l.release_end,
                         l.texture_record))
    return false;
  if (stage >= 32 || !IsPlainMemory(device, l.device_bytes)) return false;
  if (texture && (!IsPlainMemory(texture + 28, 24) || detail::Overlap(texture + 28, 24, device, l.device_bytes)))
    return false;
  uint8_t* d = m.Host(device);
  const uint32_t stack_word = stack_pointer - l.texture_record;
  const uint32_t slot = l.texture_bound + 4 * stage;
  detail::Release release;
  if (!detail::PlanRelease(m, l, d, device, detail::At32(d + slot), stack_word, release)) return false;
  if (texture) {
    using detail::At32;
    const uint8_t* t = m.Host(texture + 28);
    uint8_t* f = d + l.fetch_constants + 24 * stage;
    const uint32_t t0 = At32(t), t1 = At32(t + 4), t2 = At32(t + 8), t3 = At32(t + 12), t4 = At32(t + 16),
                   t5 = At32(t + 20);
    const uint32_t f0 = At32(f), f1 = At32(f + 4), f3 = At32(f + 12), f4 = At32(f + 16), f5 = At32(f + 20);
    const uint32_t low = std::max((t4 >> 2) & 0xFu, uint32_t(d[l.texture_mip_floor + stage]));
    const uint32_t high = std::min((t4 >> 6) & 0xFu, uint32_t(d[l.texture_mip_ceiling + stage]));
    detail::Set32(f, (t0 & ~0x003FFC00u) | (f0 & 0x003FFC00u));
    detail::Set32(f + 4, (detail::GpuAddress(t1, 0x1FFFFFFFu) & ~0x800u) | (f1 & 0x800u));
    detail::Set32(f + 8, t2);
    detail::Set32(f + 12, (t3 & ~0x7FF80000u) | (f3 & 0x7FF80000u));
    // The texture's mip bits (0x3FC) give way to its range clamped by the stage's limits.
    detail::Set32(f + 16, (f4 & 0xFFFFFC03u) | ((low << 2) & 0x3Cu) | ((high << 6) & 0x3C0u));
    detail::Set32(f + 20, (detail::GpuAddress(t5, 0x1FFFFE00u) & ~0x1FFu) | (f5 & 0x1FFu));
    detail::Or64(d + detail::DirtyWordOf(l, kD3dStageGroup), dirty);
  }
  detail::Set32(d + slot, texture);
  detail::DoRelease(m, l, d, release, stack_word);
  return true;
}

// SetStreamSource: r4 the stream (0-15), r5 the vertex buffer (its address and size at +24 and +28) or 0, r6 the
// offset into it, r7 the stride, r8 the fetch constants' dirty bits; r1 the caller's stack pointer (record word at
// r1 less the layout's stream_record). The stream's vertex fetch constant (two words, the last stream's first) takes
// the buffer's GPU address from the offset and the size left (the address and the size as they are where the
// layout's stream_offset is 0); the stream's stride in words is kept (and the vertex shader's stride bit of
// the render state's dirty bits set when it differs from the shader's); the old buffer is released.
inline bool D3dSetStreamSource(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t stream, uint32_t buffer,
                               uint32_t offset, uint32_t stride, uint64_t dirty, uint32_t stack_pointer) {
  if (!detail::LayoutHas<kD3dStreamDirty>(l, l.vertex_fetch_last, l.stream_bound, l.stream_stride,
                         l.shader_stream_stride, l.resource_fence, l.resource_busy_mask, l.release_cursor, l.release_end,
                         l.stream_record, l.stream_offset))
    return false;
  if (stream > 15 || !IsPlainMemory(device, l.device_bytes)) return false;
  if (buffer && (!IsPlainMemory(buffer + 24, 8) || detail::Overlap(buffer + 24, 8, device, l.device_bytes))) return false;
  uint8_t* d = m.Host(device);
  const uint32_t stack_word = stack_pointer - l.stream_record;
  if (!l.stream_offset) offset = 0;
  const uint32_t slot = l.stream_bound + 4 * stream;
  detail::Release release;
  if (!detail::PlanRelease(m, l, d, device, detail::At32(d + slot), stack_word, release)) return false;
  if (buffer) {
    const uint8_t* b = m.Host(buffer + 24);
    uint8_t* f = d + l.vertex_fetch_last - 8 * stream;
    detail::Set32(f + 4, detail::At32(b + 4) - offset);
    detail::Set32(f, detail::GpuAddress(detail::At32(b) + offset, 0x1FFFFFFFu));
    detail::Or64(d + detail::DirtyWordOf(l, kD3dStageGroup), dirty);
  }
  detail::DoRelease(m, l, d, release, stack_word);
  detail::Set32(d + slot, buffer);
  const uint32_t words = stride >> 2;
  d[l.stream_stride + stream] = uint8_t(words);
  if (words && words != d[l.shader_stream_stride + stream]) {
    detail::MarkDirty<kD3dVertexShaderDirty>(d, l);
  }
  return true;
}

// SetSamplerState for a texture stage's minification (`magnification` false) or magnification filter: r4 the stage,
// r5 the filter. The filter goes into the stage's fetch constant (word 3, with the anisotropic bits from the
// runtime's table, indexed by the stage's byte at stage_filter_index, when the filter or the word 4 flag asks for
// it); word 4 keeps the filter's flag and its low two bits are recomputed from word 3 and the stage's byte at
// stage_lod_limit. Sets the stage's fetch dirty bit (bit 31 - stage).
inline bool D3dSetSamplerFilter(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t stage, uint32_t filter,
                                bool magnification) {
  if (!detail::LayoutHas<kD3dAnyStageDirty>(l, l.fetch_constants, l.sampler_filter_table, l.stage_filter_index,
                         l.stage_lod_limit) ||
      stage >= 32 || !IsPlainMemory(device, l.device_bytes))
    return false;
  uint8_t* d = m.Host(device);
  const uint32_t table_at = l.sampler_filter_table + 4 * uint32_t(d[l.stage_filter_index + stage]);
  if (!IsPlainMemory(table_at, 4) || detail::Overlap(table_at, 4, device, l.device_bytes)) return false;
  uint8_t* f = d + l.fetch_constants + 24 * stage;
  const uint32_t table = detail::At32(m.Host(table_at));
  const uint32_t v = filter >> 2;
  uint32_t f4 = detail::At32(f + 16);
  const uint32_t flag = (f4 >> (magnification ? 11 : 10)) & 1u;
  f4 = magnification ? (f4 & ~0x400u) | ((v & 1u) << 10) : (f4 & ~0x800u) | ((v & 1u) << 11);
  const uint32_t aniso = table & ~((flag | v) - 1u);
  const uint32_t bits = (magnification ? aniso << 6 : aniso << 4) | v | filter;
  const uint32_t field = magnification ? 0x0E180000u : 0x0E600000u;
  const uint32_t f3 = (detail::At32(f + 12) & ~field) | (std::rotl(bits, magnification ? 19 : 21) & field);
  detail::Set32(f + 12, f3);
  const uint32_t mixed = (f3 & 0x80080000u) | (std::rotr(f3, 1) & 0x7FF7FFFFu);
  const uint32_t limit = d[l.stage_lod_limit + stage];
  const uint32_t mask = (limit >> 2) - 1u;
  const uint32_t low = (((mixed >> 19) & 0xFFFu) & mask) + (limit & ~mask);
  detail::Set32(f + 16, (f4 & 0xFFFFFFFCu) | (low & 3u));
  detail::MarkStageDirty(d, l, stage);
  return true;
}

// SetVertexDeclaration: r4 the declaration; the old one released as the binders do (record word at r1 - 48).
inline bool D3dSetVertexDeclaration(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t declaration,
                                    uint32_t stack_pointer) {
  if (!detail::LayoutHas<D3dDirty{}>(l, l.vertex_declaration, l.resource_fence, l.resource_busy_mask, l.release_cursor,
                         l.release_end))
    return false;
  if (!IsPlainMemory(device, l.device_bytes)) return false;
  uint8_t* d = m.Host(device);
  const uint32_t stack_word = stack_pointer - 48;
  detail::Release release;
  if (!detail::PlanRelease(m, l, d, device, detail::At32(d + l.vertex_declaration), stack_word, release)) return false;
  detail::DoRelease(m, l, d, release, stack_word);
  detail::Set32(d + l.vertex_declaration, declaration);
  return true;
}

// The constant program a shader carries (at `header`: +0 the bits of the float constants it sets itself, cleared
// from the shader's dirty bits; +8 nonzero when it sets bool or integer constants; +16 the program's size; +20 the
// program): entries of a half-word place in the fetch constants (from fetch_constants) and a half-word count.
// First entries of 8 bytes to skip until one of count 0; then copies (count words follow) until one of count 0;
// then masked writes (count / 2 pairs of AND and OR words follow) until one of count 0 or the program's end.
namespace detail {
struct ShaderProgram {
  uint32_t header = 0, program = 0, end = 0, highest = 0;  // highest: the last byte read
  uint32_t write_low = ~0u, write_high = 0;  // the fetch constant bytes written, from fetch_constants
  // The writes the walk found, in order (the run replays them without walking again); more than kOps: walked again.
  struct Op {
    uint32_t source;
    uint16_t place, count;
    bool masked;
  };
  static constexpr uint32_t kOps = 16;
  Op ops[kOps];
  uint32_t op_count = 0;
  bool ops_overflow = false;
  void Note(uint32_t source, uint32_t place, uint32_t count, bool masked) {
    if (op_count < kOps) {
      ops[op_count++] = {source, uint16_t(place), uint16_t(count), masked};
    } else {
      ops_overflow = true;
    }
  }
};
// Walks the program as the runtime does, reading only; false when it would read past `limit` bytes, write outside
// the device, loop for ever (an odd count) or read the device.
inline bool PlanShaderProgram(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t header, ShaderProgram& p) {
  if (!IsPlainMemory(header, 20) || Overlap(header, 20, device, l.device_bytes)) return false;
  const uint32_t size = At32(m.Host(header + 16));
  if (size > 0x10000) return false;
  p.header = header, p.program = header + 20, p.end = header + 20 + size;
  const uint32_t limit = size + 0x40000;  // the masked writes may run past the end, as the runtime reads them
  if (!IsPlainMemory(p.program, limit)) return false;
  const auto half = [&](uint32_t at) { return uint32_t(m.Host(at)[0]) << 8 | m.Host(at)[1]; };
  const auto in = [&](uint32_t at, uint32_t bytes) { return at - p.program + bytes <= limit; };
  uint32_t at = p.program;
  while (at < p.end) {
    if (!in(at, 4)) return false;
    const uint32_t count = half(at + 2);
    at += 4;
    if (count == 0) break;
    at += 4;
  }
  if (at < p.end) {
    for (;;) {
      if (!in(at, 4)) return false;
      const uint32_t place = half(at), words = half(at + 2);
      at += 4;
      if (words == 0) break;
      if (!in(at, 4 * words) || place + 4 * words > l.device_bytes - l.fetch_constants) return false;
      p.write_low = std::min(p.write_low, place), p.write_high = std::max(p.write_high, place + 4 * words);
      p.Note(at, place, words, false);
      at += 4 * words;
      if (at >= p.end) break;
    }
    while (at < p.end) {
      if (!in(at, 4)) return false;
      const uint32_t place = half(at), count = half(at + 2);
      at += 4;
      if (count == 0) break;
      if (count & 1u) return false;
      if (!in(at, 4 * count) || place + 2 * count > l.device_bytes - l.fetch_constants) return false;
      p.write_low = std::min(p.write_low, place), p.write_high = std::max(p.write_high, place + 2 * count);
      p.Note(at, place, count, true);
      at += 4 * count;
    }
  }
  // What the walk read (the entry read last ends at `at`), apart from the device it writes.
  p.highest = std::max(at, p.end);
  return !Overlap(p.program, p.highest - p.program, device, l.device_bytes);
}
inline void RunShaderProgram(const Memory& m, const D3dLayout& l, uint8_t* d, const ShaderProgram& p) {
  const auto half = [&](uint32_t at) { return uint32_t(m.Host(at)[0]) << 8 | m.Host(at)[1]; };
  uint8_t* constants = d + l.fetch_constants;
  if (!p.ops_overflow) {
    for (uint32_t i = 0; i < p.op_count; ++i) {
      const ShaderProgram::Op& op = p.ops[i];
      if (!op.masked) {
        std::memcpy(constants + op.place, m.Host(op.source), 4 * size_t(op.count));
        continue;
      }
      uint8_t* word = constants + op.place;
      const uint8_t* pairs = m.Host(op.source);
      for (uint32_t k = 0; k < op.count / 2u; ++k, word += 4, pairs += 8) {
        Store32(word, (Load32(word) & Load32(pairs)) | Load32(pairs + 4));  // byte order kept: AND and OR are bytewise
      }
    }
    return;
  }
  uint32_t at = p.program;
  while (at < p.end) {
    const uint32_t count = half(at + 2);
    at += 4;
    if (count == 0) break;
    at += 4;
  }
  if (at >= p.end) return;
  for (;;) {
    const uint32_t place = half(at), words = half(at + 2);
    at += 4;
    if (words == 0) break;
    std::memcpy(constants + place, m.Host(at), 4 * words);
    at += 4 * words;
    if (at >= p.end) break;
  }
  while (at < p.end) {
    const uint32_t place = half(at), count = half(at + 2);
    at += 4;
    if (count == 0) return;
    uint8_t* word = constants + place;
    const uint8_t* pairs = m.Host(at);
    for (uint32_t i = 0; i < count / 2; ++i, word += 4, pairs += 8) {
      Store32(word, (Load32(word) & Load32(pairs)) | Load32(pairs + 4));  // byte order kept: AND and OR are bytewise
    }
    at += 4 * count;
  }
}
}  // namespace detail

// What D3dSetShader may write besides the release (verify): false when it declines. `program` is set when the
// shader has one.
inline bool D3dShaderProgramOf(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t shader, bool vertex,
                               detail::ShaderProgram& program, bool& has_program) {
  has_program = false;
  if (!shader) return true;
  const uint32_t block = shader + (vertex ? 872u : 40u);
  if ((vertex && block == 0) || !IsPlainMemory(block + 20, 4) || detail::Overlap(block + 20, 4, device, l.device_bytes))
    return false;
  const uint32_t offset = detail::At32(m.Host(block + 20));
  if (!offset) return true;
  has_program = detail::PlanShaderProgram(m, l, device, block + offset, program);
  return has_program;
}

// SetPixelShader (`vertex` false) / SetVertexShader: r4 the shader or 0. The old one released (record word at
// r1 - 48), the shader kept, the render state's dirty bits (pixel: 0x120000; vertex: 0x80000 when a shader is set,
// and shader_flag_mask of the flags byte cleared), then the shader's constant program (its header at the shader's +40 / +872
// plus the offset there at +20, when nonzero): the float constants' dirty bits it sets itself cleared, the bool and
// integer constants' dirty bit set when it has any, its fetch constant writes done.
inline bool D3dSetShader(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t shader, bool vertex,
                         uint32_t stack_pointer) {
  if (!detail::LayoutHas(l, vertex ? kD3dVertexShaderDirty : kD3dPixelShaderDirty,
                         vertex ? l.vertex_shader : l.pixel_shader, l.shader_flags, l.float_dirty[vertex ? 0 : 1],
                         l.fetch_constants, l.resource_fence, l.resource_busy_mask, l.release_cursor, l.release_end))
    return false;
  if (!IsPlainMemory(device, l.device_bytes)) return false;
  uint8_t* d = m.Host(device);
  const uint32_t stack_word = stack_pointer - 48;
  const uint32_t slot = vertex ? l.vertex_shader : l.pixel_shader;
  const uint32_t block = shader + (vertex ? 872u : 40u);
  (void)block;
  detail::ShaderProgram program;
  bool has_program = false;
  if (vertex && l.shader_flag_mask == kD3dUnread) return false;
  if (!D3dShaderProgramOf(m, l, device, shader, vertex, program, has_program)) return false;  // (the runtime's
  // addic. test of the block's address declined there)
  if (has_program && detail::Load64(m.Host(program.header) + 8) && !detail::DirtyRead(l, kD3dConstantsDirty)) return false;
  detail::Release release;
  if (!detail::PlanRelease(m, l, d, device, detail::At32(d + slot), stack_word, release)) return false;
  if (has_program && (detail::Overlap(program.header, 24, stack_word, 8) ||
                      (release.kind == detail::Release::kRecord && detail::Overlap(program.header, 24, release.record, 8)) ||
                      (release.kind == detail::Release::kFence && detail::Overlap(program.header, 24, release.old + 8, 4))))
    return false;
  if (has_program) {  // the release writes the program the run reads after it: walked again, not replayed
    const uint32_t from = program.program, bytes = program.highest - program.program;
    if (detail::Overlap(from, bytes, stack_word, 8) ||
        (release.kind == detail::Release::kRecord && detail::Overlap(from, bytes, release.record, 8)) ||
        (release.kind == detail::Release::kFence && detail::Overlap(from, bytes, release.old + 8, 4)))
      program.ops_overflow = true;
  }
  if (vertex && shader) detail::MarkDirty<kD3dVertexShaderDirty>(d, l);
  detail::DoRelease(m, l, d, release, stack_word);
  detail::Set32(d + slot, shader);
  if (vertex) d[l.shader_flags] &= uint8_t(~l.shader_flag_mask);
  else detail::MarkDirty<kD3dPixelShaderDirty>(d, l);
  if (!has_program) return true;
  const uint8_t* h = m.Host(program.header);
  uint8_t* floats = d + l.float_dirty[vertex ? 0 : 1];
  detail::Store64(floats, detail::ByteSwap64(detail::ByteSwap64(detail::Load64(floats)) & ~detail::ByteSwap64(detail::Load64(h))));
  if (detail::Load64(h + 8)) {
    detail::MarkDirty<kD3dConstantsDirty>(d, l);
  }
  detail::RunShaderProgram(m, l, d, program);
  return true;
}

// The runtime's write-back of a CPU range for the GPU (dcbf over its lines, then sync): both are no-ops in recompiled
// code, so the function leaves nothing but its scratch registers and the stack below the caller's. Nothing to do.
inline bool D3dFlushCpuRange() { return true; }

// SetPixelShaderConstantF: D3dSetShaderConstants (d3d.h) at the pixel registers and their dirty bits.
inline bool D3dSetPixelShaderConstants(const Memory& m, const D3dLayout& l, uint64_t device, uint64_t first,
                                       uint32_t source, uint32_t count, uint64_t dirty, uint32_t stack_pointer) {
  if (!detail::LayoutHas<D3dDirty{}>(l, l.float_constant_base[1], l.float_dirty[1])) return false;
  return D3dSetShaderConstants(m, device, first, source, count, dirty, stack_pointer, l.float_constant_base[1],
                               l.float_dirty[1]);
}

// The viewport and scissor (Crackdown: SetViewport sub_826B1C60 on a D3DVIEWPORT9, sub_826AF650 on its floats, the
// scissor sub_826B1B60, the window scissor's packets sub_826AF370, a surface's viewport sub_826AF2D8). The packets are
// the runtime's PM4 or, with `records`, Any360's records of the same register writes and bin masks (d3d_records.h).
// The viewport functions reach the packets through `packets(left, top, right, bottom)` (the runtime's function, or a
// replacement of it: the caller's choice).
namespace detail {
// fctiwz on a double as the recompiled code does it: NaN to 0x80000000, INT_MAX and above to INT_MAX, else truncated
// (0x80000000 below INT_MIN).
inline int32_t ToInt32Truncated(double v) {
  if (std::isnan(v)) return int32_t(0x80000000u);
  if (v >= 2147483647.0) return 2147483647;
  if (v < -2147483648.0) return int32_t(0x80000000u);
  return int32_t(v);
}
inline float AtFloat(const uint8_t* p) { return std::bit_cast<float>(At32(p)); }
inline void SetFloat(uint8_t* p, float f) { Set32(p, std::bit_cast<uint32_t>(f)); }
// Packets written after a command buffer's cursor: a call a packet, PM4 or records.
struct CommandWriter {
  uint8_t* at;
  bool records;
  void Word(uint32_t v) { Set32(at, v), at += 4; }
  void Host(uint32_t v) { Store32(at, v), at += 4; }
  // Registers from `first` (a type-0 packet, or a register record).
  void Registers(uint32_t first, std::initializer_list<uint32_t> values) {
    const uint32_t n = uint32_t(values.size());
    if (records) {
      Word(record::Header(record::RegistersWords(n))), Host(record::KindWord(record::kRegisters, first));
      for (uint32_t v : values) Host(v);
    } else {
      Word(((n - 1) << 16) | first);
      for (uint32_t v : values) Word(v);
    }
  }
  // SET_CONSTANT (predicated) of context registers from 0x2000 + `index`, or a predicated register record.
  void ContextConstants(uint32_t index, std::initializer_list<uint32_t> values) {
    const uint32_t n = uint32_t(values.size());
    if (records) {
      Word(record::Header(record::RegistersWords(n), true)), Host(record::KindWord(record::kRegisters, 0x2000 + index));
      for (uint32_t v : values) Host(v);
    } else {
      Word(0xC0002D01u | (n << 16)), Word(0x00040000u | index);
      for (uint32_t v : values) Word(v);
    }
  }
  // SET_BIN_MASK_LO (0) or _HI (1), or a bins record.
  void Bins(uint32_t which, uint32_t value) {
    if (records) {
      Word(record::Header(record::kBinsWords)), Host(record::KindWord(record::kBins, which)), Host(value);
    } else {
      Word(0xC0006000u + (which << 8)), Word(value);
    }
  }
};
// The tiles the scissor's packets handle (the device's tile rects and offsets have room for 15).
inline constexpr uint32_t kMaxScissorTiles = 15;
// The words of the scissor's packets: one register packet untiled; tiled, the high bin mask, a bin mask and the
// window registers a tile, the bin mask and the scissor registers when the options and flags have bit 6, the two bin
// masks put back.
inline uint32_t WindowScissorWords(bool tiled, uint32_t tiles, bool whole, bool records) {
  const uint32_t bins = records ? 3 : 2;
  if (!tiled) return records ? 5 : 4;
  return bins + tiles * (bins + 5) + (whole ? bins + 4 : 0) + 2 * bins;
}
// A corner as the window registers hold it: 14 bits of x low, 14 bits of y from bit 16.
inline uint32_t WindowCorner(uint32_t x, uint32_t y) { return ((y << 16) & 0x3FFF0000u) | (x & 0x3FFFu); }
}  // namespace detail

// The window scissor's packets' size in words, PM4 or records (the device plain).
inline uint32_t D3dWindowScissorWords(const Memory& m, const D3dLayout& l, uint32_t device, bool records) {
  const uint8_t* d = m.Host(device);
  const bool whole = (d[l.tiling_options] & l.tiling_options_mask) && (d[l.tiling_flags] & l.tiling_whole_mask);
  return detail::WindowScissorWords(detail::SurfacesTiled(d, l), detail::At32(d + l.tile_count), whole, records);
}
// Whether the window scissor's packets fit before the command buffer's end (the point past which the runtime makes
// room: declined there, as for a tiling past 15 tiles, memory not plain or the packets over the device). `words`: their
// size.
inline bool D3dWindowScissorFits(const Memory& m, const D3dLayout& l, uint32_t device, bool records, uint32_t& words) {
  if (!detail::LayoutHas<D3dDirty{}>(l, l.command_cursor, l.command_end, l.surfaces, l.tiled_surfaces, l.tiling_flags,
                         l.tiling_options, l.tile_count, l.tile_rects, l.tile_offsets, l.tile_bins, l.tiled_mask, l.tiled_match_mask,
                         l.tiling_options_mask, l.tiling_whole_mask))
    return false;
  if (!IsPlainMemory(device, l.device_bytes)) return false;
  const uint8_t* d = m.Host(device);
  const uint32_t cursor = detail::At32(d + l.command_cursor), end = detail::At32(d + l.command_end);
  const bool tiled = detail::SurfacesTiled(d, l);
  const uint32_t tiles = detail::At32(d + l.tile_count);
  if (tiled && tiles > detail::kMaxScissorTiles) return false;
  words = D3dWindowScissorWords(m, l, device, records);
  if (uint64_t(cursor) + 4ull * words > end) return false;
  return IsPlainMemory(cursor + 4, 4 * words) && !detail::Overlap(cursor + 4, 4 * words, device, l.device_bytes);
}

// The window scissor's packets (Crackdown sub_826AF370): the rect's corners into the window scissor registers
// (0x2080-0x2082: the window offset 0, then the corners). Tiled, a tile at a time: its bin mask (3 << 2 * tile), then
// the window offset (minus the tile's offset) and the rect within the tile's (0 where they do not meet), the bin masks
// off before and put back after (+12428, +12432); with tiling_options_mask and tiling_whole_mask, the whole rect into 0x2081-0x2082 for
// bin mask 1. The cursor moved past them. Declined where D3dWindowScissorFits is.
inline bool D3dWindowScissorPackets(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t left, uint32_t top,
                                    uint32_t right, uint32_t bottom, bool records) {
  uint32_t words = 0;
  if (!D3dWindowScissorFits(m, l, device, records, words)) return false;
  uint8_t* d = m.Host(device);
  const uint32_t cursor = detail::At32(d + l.command_cursor);
  detail::CommandWriter out{m.Host(cursor + 4), records};
  using detail::At32;
  using detail::WindowCorner;
  if (!detail::SurfacesTiled(d, l)) {
    out.Registers(0x2080, {0, WindowCorner(left, top), WindowCorner(right, bottom)});
  } else {
    out.Bins(1, 0);
    const uint32_t tiles = At32(d + l.tile_count);
    for (uint32_t k = 0; k < tiles; ++k) {
      const uint8_t* rect = d + l.tile_rects + 16 * k;
      const uint8_t* offset = d + l.tile_offsets + 8 * k;
      int32_t x0 = std::max(int32_t(left), int32_t(At32(rect))), y0 = std::max(int32_t(top), int32_t(At32(rect + 4)));
      int32_t x1 = std::min(int32_t(right), int32_t(At32(rect + 8)));
      int32_t y1 = std::min(int32_t(bottom), int32_t(At32(rect + 12)));
      if (!(x0 < x1 && y0 < y1)) x0 = y0 = x1 = y1 = 0;
      const uint32_t window = ((0u - At32(offset + 4)) << 16 & 0x7FFF0000u) | ((0u - At32(offset)) & 0x7FFFu);
      out.Bins(0, 3u << (2 * k));
      out.ContextConstants(0x80, {window, WindowCorner(uint32_t(x0), uint32_t(y0)), WindowCorner(uint32_t(x1), uint32_t(y1))});
    }
    if ((d[l.tiling_options] & l.tiling_options_mask) && (d[l.tiling_flags] & l.tiling_whole_mask)) {
      out.Bins(0, 1);
      out.ContextConstants(0x81, {WindowCorner(left, top), WindowCorner(right, bottom)});
    }
    out.Bins(0, At32(d + l.tile_bins)), out.Bins(1, At32(d + l.tile_bins + 4));
  }
  detail::Set32(d + l.command_cursor, cursor + 4 * words);
  return true;
}

namespace detail {
// The scissor (sub_826B1B60) on fields already checked: the rect (read first) kept as set; the viewport as set
// (truncated to integers) clipped to it when the scissor is on; the window scissor's mirror; the packets.
template <class Packets>
inline void ApplyScissor(const D3dLayout& l, uint8_t* d, const uint8_t* rect, Packets& packets) {
  const uint8_t* v = d + l.viewport_set;
  const int32_t x = ToInt32Truncated(AtFloat(v)), y = ToInt32Truncated(AtFloat(v + 4));
  const int32_t w = ToInt32Truncated(AtFloat(v + 8)), h = ToInt32Truncated(AtFloat(v + 12));
  const uint32_t left = At32(rect), top = At32(rect + 4), right = At32(rect + 8), bottom = At32(rect + 12);
  uint8_t* set = d + l.scissor_set;
  Set32(set, left), Set32(set + 4, top), Set32(set + 8, right), Set32(set + 12, bottom);
  uint32_t r4 = uint32_t(x), r5 = uint32_t(y), r6 = uint32_t(x) + uint32_t(w), r7 = uint32_t(y) + uint32_t(h);
  if (At32(d + l.scissor_enable) != 0) {
    if (!(int32_t(r4) > int32_t(left))) r4 = left;
    if (!(int32_t(r5) > int32_t(top))) r5 = top;
    if (!(int32_t(r6) < int32_t(right))) r6 = right;
    if (!(int32_t(r7) < int32_t(bottom))) r7 = bottom;
  }
  uint8_t* window = d + l.window_scissor;
  Set32(window, (At32(window) & 0x80008000u) | ((r5 << 16) & 0x7FFF0000u) | (r4 & 0x7FFFu));
  Set32(window + 4, (At32(window + 4) & 0x80008000u) | ((r7 << 16) & 0x7FFF0000u) | (r6 & 0x7FFFu));
  packets(r4, r5, r6, r7);
}
// What the viewport function reads before it writes: the device, the runtime's 0.5, and the bound surface's word 36
// (target 0's, else the depth's) when it is not tiled.
inline bool ViewportAccepts(const Memory& m, const D3dLayout& l, uint32_t device) {
  if (!LayoutHas<kD3dViewportDirty>(l, l.surfaces, l.tiled_surfaces, l.tiling_flags, l.tiled_size, l.viewport_set,
                 l.scissor_set, l.scissor_enable, l.window_scissor, l.viewport_scale, l.blend_rounding,
                 l.tiled_mask, l.tiled_match_mask))
    return false;
  if (!IsPlainMemory(device, l.device_bytes) || !IsPlainMemory(l.blend_rounding, 4)) return false;
  const uint8_t* d = m.Host(device);
  uint32_t surface = At32(d + l.surfaces);
  if (!surface) surface = At32(d + l.surfaces + 16);
  return !surface || SurfacesTiled(d, l) || IsPlainMemory(surface + 36, 4);
}
// The viewport function (sub_826AF650) on fields already checked.
template <class Packets>
inline void SetViewportFloats(const Memory& m, const D3dLayout& l, uint32_t device, double x, double y, double w,
                              double h, double min_z, double max_z, Packets& packets) {
  uint8_t* d = m.Host(device);
  uint32_t surface = At32(d + l.surfaces);
  if (!surface) surface = At32(d + l.surfaces + 16);
  if (!surface) return;
  int32_t limit_x, limit_y;
  if (SurfacesTiled(d, l)) {
    limit_x = int32_t(At32(d + l.tiled_size)), limit_y = int32_t(At32(d + l.tiled_size + 4));
  } else {
    const uint32_t word = At32(m.Host(surface + 36));
    limit_x = int32_t(((word >> 18) & 0x3FFFu) + 1), limit_y = int32_t(((word >> 3) & 0x7FFFu) + 1);
  }
  const int32_t ix = ToInt32Truncated(x), iy = ToInt32Truncated(y);
  const int32_t right = int32_t(uint32_t(ToInt32Truncated(w)) + uint32_t(ix));
  const int32_t bottom = int32_t(uint32_t(ToInt32Truncated(h)) + uint32_t(iy));
  int32_t width = int32_t(uint32_t(right < limit_x ? right : limit_x) - uint32_t(ix));
  int32_t height = int32_t(uint32_t(bottom < limit_y ? bottom : limit_y) - uint32_t(iy));
  if (width < 0 || height < 0) width = height = 0;
  uint8_t* v = d + l.viewport_set;
  SetFloat(v, float(x)), SetFloat(v + 4, float(y)), SetFloat(v + 16, float(min_z)), SetFloat(v + 20, float(max_z));
  Set32(v + 24, 0);
  const float fw = float(double(width)), fh = float(double(height));
  SetFloat(v + 8, fw), SetFloat(v + 12, fh);
  ApplyScissor(l, d, d + l.scissor_set, packets);
  uint8_t* s = d + l.viewport_scale;
  SetFloat(s + 20, float(min_z));
  SetFloat(s + 16, float(max_z - min_z));
  const double half = double(AtFloat(m.Host(l.blend_rounding)));
  const double x_scale = double(float(double(fw) * half)), y_scale = double(float(double(fh) * half));
  SetFloat(s, float(x_scale));
  SetFloat(s + 4, float(x_scale + x));
  SetFloat(s + 8, float(-y_scale));
  SetFloat(s + 12, float(y_scale + y));
  MarkDirty<kD3dViewportDirty>(d, l);
}
}  // namespace detail

// The scissor (Crackdown sub_826B1B60): `rect` (left, top, right, bottom) kept as set; the viewport as set, truncated,
// clipped to it when the scissor is on (+11576), into the window scissor's mirror (+10308); then its packets. Declined:
// memory not plain.
template <class Packets>
inline bool D3dApplyScissor(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t rect, Packets&& packets) {
  if (!detail::LayoutHas<D3dDirty{}>(l, l.viewport_set, l.scissor_set, l.scissor_enable, l.window_scissor)) return false;
  if (!IsPlainMemory(device, l.device_bytes) || !IsPlainMemory(rect, 16)) return false;
  detail::ApplyScissor(l, m.Host(device), m.Host(rect), packets);
  return true;
}

// The viewport (Crackdown sub_826AF650: x, y, width, height, min z, max z as doubles): with a surface bound (target
// 0's, else the depth's; none: nothing done), the width and height clamped to it (the tiling's size when tiled, else
// the surface's from its word 36) and to 0 when either is negative; the viewport as set, the scissor applied, the
// viewport's scale and offset (z: max - min and min), the state's dirty bits 21-26. Declined: memory not plain.
template <class Packets>
inline bool D3dSetViewportFloats(const Memory& m, const D3dLayout& l, uint32_t device, double x, double y, double w,
                                 double h, double min_z, double max_z, Packets&& packets) {
  if (!detail::ViewportAccepts(m, l, device)) return false;
  detail::SetViewportFloats(m, l, device, x, y, w, h, min_z, max_z, packets);
  return true;
}

// SetViewport (Crackdown sub_826B1C60): `viewport` a D3DVIEWPORT9 (x, y, width, height words, min z, max z floats),
// the words as floats (unsigned, rounded to single), then the viewport function. Declined: memory not plain.
template <class Packets>
inline bool D3dSetViewport(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t viewport, Packets&& packets) {
  if (!IsPlainMemory(viewport, 24) || !detail::ViewportAccepts(m, l, device)) return false;
  const uint8_t* v = m.Host(viewport);
  const auto word = [&](uint32_t at) { return double(float(double(detail::At32(v + at)))); };
  const double x = word(0), y = word(4), w = word(8), h = word(12);
  const double min_z = double(detail::AtFloat(v + 16)), max_z = double(detail::AtFloat(v + 20));
  detail::SetViewportFloats(m, l, device, x, y, w, h, min_z, max_z, packets);
  return true;
}

// A surface's viewport (Crackdown sub_826AF2D8, SetRenderTarget's and SetDepthStencilSurface's): the surface's word
// 24 into SURFACE_INFO's mirror and its sample count (bits 16-17) into the multisample word (0, 0x8001, 0xC003), the
// state's dirty bit 57 and the constants' 36; the scissor as set from the runtime's rect, then SetViewport of the
// runtime's viewport. Declined: memory not plain, the runtime's viewport or rect over the device.
template <class Packets>
inline bool D3dViewportOfSurface(const Memory& m, const D3dLayout& l, uint32_t device, uint32_t surface, Packets&& packets) {
  if (!detail::LayoutHas<kD3dSurfaceInfoDirty>(l, l.surface_scissor, l.surface_viewport, l.sample_control, l.surface_info))
    return false;
  if (!IsPlainMemory(surface + 24, 4) || !IsPlainMemory(l.surface_scissor, 16) || !IsPlainMemory(l.surface_viewport, 24) ||
      !detail::ViewportAccepts(m, l, device) || detail::Overlap(l.surface_scissor, 16, device, l.device_bytes) ||
      detail::Overlap(l.surface_viewport, 24, device, l.device_bytes))
    return false;
  uint8_t* d = m.Host(device);
  const uint32_t word = detail::At32(m.Host(surface + 24));
  const uint32_t samples = (word >> 16) & 3;
  detail::Set32(d + l.sample_control, samples == 0 ? 0u : samples == 1 ? 0x8001u : 0xC003u);
  detail::Set32(d + l.surface_info, word);
  detail::MarkDirty<kD3dSurfaceInfoDirty>(d, l);
  std::memcpy(d + l.scissor_set, m.Host(l.surface_scissor), 16);
  return D3dSetViewport(m, l, device, l.surface_viewport, packets);
}

// The queries.
namespace detail {
// A query block's address as the runtime reads it: its physical address in the view at 0xC0000000.
inline uint32_t QueryBlockAddress(uint32_t physical) {
  return (((physical >> 20) + 512) & 0x1000u) + (physical & 0x1FFFFFFFu) + 0xC0000000u;
}
// What Issue leaves in a block the GPU has not written yet.
inline constexpr uint32_t kQueryUnwritten = 0xFFFFFEEDu;
// The extent query's depth with float depth (a 16-bit word of the block; + 1 for the far one) as the runtime's bits
// make a float of it: its 11 bits at 13-23; with any of bits 20-23 set, exponent 127 - (the four bits' complement)
// over the bits shifted up 3; else the bits shifted to their leading one, over an exponent word built as the runtime
// builds it (113 less the shift, rotated left 8: its own bits, kept).
inline uint32_t QueryDepthBits(uint32_t h) {
  const uint32_t v = (h << 13) & 0x00FFE000u;
  if (!v) return 0;
  if (v & 0x00F00000u) return (((127u - (std::rotl(~v, 12) & 0xFu)) << 23) & 0xFF800000u) | ((v << 3) & 0x007FFFF8u);
  const uint32_t lead = uint32_t(std::countl_zero(v << 12)) + 1, shift = lead + 3;
  const uint32_t exponent = std::rotl(113u - lead, 8) & 0xFFFFFF00u;
  return exponent | ((shift & 0x20u ? 0u : v << shift) & 0x007FFFFFu);
}
}  // namespace detail

// What GetData would do, without doing it: false when it declines; else the bytes it may write at the data (0 for a
// type it ignores) and whether it would kick the command buffer (from the GPU's frame as read now: the GPU may move
// it before the call).
inline bool D3dQueryGetDataPlan(const Memory& m, const D3dLayout& l, uint32_t query, uint32_t data, uint32_t size,
                                uint32_t& written, bool& kicks) {
  written = 0, kicks = false;
  if (!detail::LayoutHas<D3dDirty{}>(l, l.query_device, l.query_type, l.query_state, l.query_frame, l.query_blocks,
                         l.query_block_count, l.query_bytes, l.gpu_done_frame, l.query_flags, l.resource_fence, l.depth_info,
                         l.direct_scratch_mask))
    return false;
  using namespace detail;
  if (!IsPlainMemory(query, l.query_bytes)) return false;
  const uint8_t* q = m.Host(query);
  const uint32_t device = At32(q + l.query_device), type = At32(q + l.query_type);
  if (type < 8 || type > 10) return true;
  written = type == 10 ? 24 : type == 9 && size >= 16 ? 16 : 4;
  if (!IsPlainMemory(device, l.device_bytes) || !IsPlainMemory(data, written) ||
      Overlap(data, written, device, l.device_bytes) || Overlap(data, written, query, l.query_bytes))
    return false;
  const uint8_t* d = m.Host(device);
  if (type != 8 && (d[l.query_flags] & l.direct_scratch_mask)) return true;
  const uint32_t stamp = At32(q + l.query_frame), now = At32(d + l.resource_fence);
  bool flight = false;
  if (type != 9 || stamp != 0) {
    const uint32_t done_at = At32(d + l.gpu_done_frame);
    if (!IsPlainMemory(done_at, 4)) return false;
    flight = now - stamp < now - At32(m.Host(done_at));
  }
  if (flight) {
    kicks = stamp == now;
    return true;
  }
  if (type == 8) return true;
  const uint32_t count = type == 9 ? At32(q + l.query_block_count) : 1;
  if (count > 30) return false;
  const uint32_t read = type == 9 ? 64 : 12;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t block = QueryBlockAddress(At32(q + l.query_blocks + 4 * i));
    if (!IsPlainMemory(block, read) || Overlap(block, read, data, written)) return false;
  }
  return true;
}

// IDirect3DQuery9::GetData (Crackdown sub_826C0D38): `query` (its device, type, issued frame, blocks), `data`, `size`
// -> `result` S_OK (0) or S_FALSE (1: not done). A query in flight (the frame now less the query's below the frame now
// less the GPU's) answers 1, the command buffer kicked first (`make_room()`, the runtime's make_room on the query's
// device) when it was issued this frame. Event (8): TRUE (data's first word 1), in flight or not. Occlusion (9): with
// the flags' bit 2, TRUE at once; issued (frame not 0) and in flight: TRUE, 0, 0, TRUE (the last three when `size` is
// 16 or more); else the counters summed over its blocks (16 words each, little-endian as the GPU writes them: words 4
// + 5 - 12 - 13 into the first, 2 + 3 - 10 - 11, 6 + 7 - 14 - 15, 0 + 1 - 8 - 9 into the next three), or as in
// flight when a block is still unwritten (its first four words 0xFFFFFEED). Extent (10): with the flags' bit 2, 24
// zero bytes; in flight or unwritten: nothing written; else the block's x and y (min, max + 1, in eighths) and its
// depth (min, max + 1) as floats (from RB_DEPTH_INFO's float-depth bit, the runtime's bits; else the 24-bit value).
// Any other type: 0. Declined, before any write: memory not plain, more than 30 blocks, the data over the query, the
// device or a block it reads after writing.
template <class MakeRoom>
inline bool D3dQueryGetData(const Memory& m, const D3dLayout& l, uint32_t query, uint32_t data, uint32_t size,
                            uint32_t& result, MakeRoom&& make_room) {
  using namespace detail;
  if (!LayoutHas<D3dDirty{}>(l, l.query_device, l.query_type, l.query_state, l.query_frame, l.query_blocks, l.query_block_count,
                 l.query_bytes, l.gpu_done_frame, l.query_flags, l.resource_fence, l.depth_info,
                         l.direct_scratch_mask))
    return false;
  if (!IsPlainMemory(query, l.query_bytes)) return false;
  const uint8_t* q = m.Host(query);
  const uint32_t device = At32(q + l.query_device), type = At32(q + l.query_type);
  if (type < 8 || type > 10) {
    result = 0;
    return true;
  }
  const uint32_t written = type == 10 ? 24 : type == 9 && size >= 16 ? 16 : 4;
  if (!IsPlainMemory(device, l.device_bytes) || !IsPlainMemory(data, written) ||
      Overlap(data, written, device, l.device_bytes) || Overlap(data, written, query, l.query_bytes))
    return false;
  const uint8_t* d = m.Host(device);
  uint8_t* out = m.Host(data);
  if (type != 8 && (d[l.query_flags] & l.direct_scratch_mask)) {
    if (type == 9) Set32(out, 1);
    else std::memset(out, 0, 24);
    result = 0;
    return true;
  }
  const uint32_t stamp = At32(q + l.query_frame), now = At32(d + l.resource_fence);
  bool flight = false;
  if (type != 9 || stamp != 0) {
    const uint32_t done_at = At32(d + l.gpu_done_frame);
    if (!IsPlainMemory(done_at, 4)) return false;
    flight = now - stamp < now - At32(m.Host(done_at));
  }
  const uint32_t count = type == 9 ? At32(q + l.query_block_count) : 1;
  if (!flight && type != 8) {
    if (count > 30) return false;
    const uint32_t read = type == 9 ? 64 : 12;
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t block = QueryBlockAddress(At32(q + l.query_blocks + 4 * i));
      if (!IsPlainMemory(block, read) || Overlap(block, read, data, written)) return false;
    }
  }
  const bool wide = size >= 16;
  const auto busy = [&] {
    Set32(out, 1);
    if (wide) Set32(out + 4, 0), Set32(out + 8, 0), Set32(out + 12, 1);
  };
  if (type == 8) Set32(out, 1);
  if (flight) {
    if (stamp == now) make_room();
    if (type == 9) busy();
    result = 1;
    return true;
  }
  result = 0;
  if (type == 9) {
    uint32_t sum[4] = {};
    for (uint32_t i = 0; i < count; ++i) {
      const uint8_t* b = m.Host(QueryBlockAddress(At32(q + l.query_blocks + 4 * i)));
      if (At32(b) == kQueryUnwritten && At32(b + 4) == kQueryUnwritten && At32(b + 8) == kQueryUnwritten &&
          At32(b + 12) == kQueryUnwritten) {
        busy();
        result = 1;
        return true;
      }
      const auto le = [&](uint32_t word) { return Load32(b + 4 * word); };
      sum[0] += le(4) + le(5) - le(12) - le(13);
      sum[1] += le(2) + le(3) - le(10) - le(11);
      sum[2] += le(6) + le(7) - le(14) - le(15);
      sum[3] += le(0) + le(1) - le(8) - le(9);
    }
    Set32(out, sum[0]);
    if (wide) Set32(out + 4, sum[1]), Set32(out + 8, sum[2]), Set32(out + 12, sum[3]);
  } else if (type == 10) {
    const uint8_t* b = m.Host(QueryBlockAddress(At32(q + l.query_blocks)));
    if (At32(b) == kQueryUnwritten) {
      result = 1;
      return true;
    }
    const auto half = [&](uint32_t at) { return uint32_t(b[at]) << 8 | b[at + 1]; };
    Set32(out, half(0) << 3), Set32(out + 4, (half(2) + 1) << 3);
    Set32(out + 8, half(4) << 3), Set32(out + 12, (half(6) + 1) << 3);
    if ((uint32_t(d[l.depth_info]) << 8 | d[l.depth_info + 1]) & 1) {
      Set32(out + 16, QueryDepthBits(half(8))), Set32(out + 20, QueryDepthBits(half(10) + 1));
    } else {
      SetFloat(out + 16, float(double(int32_t(half(8) << 13))));
      SetFloat(out + 20, float(double(int32_t(((half(10) + 1) << 13) & 0xFFFFE000u))));
    }
  }
  return true;
}

// The render and sampler state fields: SetRenderState / SetSamplerState of one register field and their getters
// (Crackdown sub_826AF8E8-sub_826B1AA8, 94 of them), each a descriptor named after its state in `d3d_fields`: the
// field of the device's register mirror it writes or reads (from the register definitions: RB_DEPTHCONTROL,
// RB_COLORCONTROL, RB_HIZCONTROL, PA_SU_SC_MODE_CNTL, SQ_WRAPPING_0/1, RB_STENCILREFMASK(_BF),
// VGT_MULTI_PRIM_IB_RESET_INDX, a stage's texture fetch constant), the dirty bits the runtime sets for it, or the
// device's word the state was kept in as the title set it.
//  kSet: word = (word & keep) | (rotl(value, rotate) & take), the state dirty bits ORed in (the wraps OR the value's
//    bits above their nibble in too, as the runtime does; a store keeps nothing).
//  kSetByte: the value's low byte at the field + offset; the dirty bits.
//  kStageSet, kStageBorder: r4 the stage (past 31: declined), r5 the value, in the stage's fetch constant word
//    (border: its low two bits cleared, bit 0 the value not 0); the stage's fetch dirty bit.
//  kGet: (word >> rotate) & take, zero-extended. kStageGet: a stage's. kStageGetAll: all 64 bits set when the stage's
//    word has a bit of take, else 0. kStageByte: the byte at the field + the stage.
// Declined (false): the device not plain, a stage past 31.
struct D3dField {
  enum class Op : uint8_t { kSet, kSetByte, kStageSet, kStageBorder, kGet, kStageGet, kStageGetAll, kStageByte };
  Op op;
  uint32_t D3dLayout::*field;
  uint32_t offset;  // bytes past the field: a word's or a byte's; a stage's word (4 x its index)
  uint32_t keep, take, rotate;
  uint64_t dirty;
  constexpr bool Reads() const { return op >= Op::kGet; }
  // What a setter marks (a stage's: every stage's bit).
  constexpr D3dDirty Dirty() const {
    return Reads() ? D3dDirty{} : Staged() ? kD3dAnyStageDirty : D3dDirty{.state = dirty};
  }
  constexpr bool Staged() const { return op != Op::kSet && op != Op::kSetByte && op != Op::kGet; }
};
namespace d3d_fields {
constexpr uint32_t Bits(uint32_t width) { return width >= 32 ? ~0u : (1u << width) - 1u; }
constexpr D3dField Set(uint32_t D3dLayout::*f, uint32_t lsb, uint32_t width, uint64_t dirty) {
  return {D3dField::Op::kSet, f, 0, ~(Bits(width) << lsb), Bits(width) << lsb, lsb, dirty};
}
// D3DRS_WRAPk: SQ_WRAPPING_0/1's nibble k % 8, the value ORed in from that nibble up; both words dirty as 0x2000.
constexpr D3dField Wrap(uint32_t k) {
  const uint32_t n = 4 * (k % 8);
  return {D3dField::Op::kSet, &D3dLayout::wrapping, 4 * (k / 8), ~(0xFu << n), ~0u << n, n, 0x2000};
}
constexpr D3dField Store(uint32_t D3dLayout::*f, uint64_t dirty) { return {D3dField::Op::kSet, f, 0, 0, ~0u, 0, dirty}; }
constexpr D3dField Byte(uint32_t D3dLayout::*f, uint32_t byte, uint64_t dirty) {
  return {D3dField::Op::kSetByte, f, byte, 0, 0xFF, 0, dirty};
}
constexpr D3dField Get(uint32_t D3dLayout::*f, uint32_t lsb, uint32_t width) {
  return {D3dField::Op::kGet, f, 0, 0, Bits(width), lsb, 0};
}
constexpr D3dField Word(uint32_t D3dLayout::*f, uint32_t offset) { return {D3dField::Op::kGet, f, offset, 0, ~0u, 0, 0}; }
constexpr D3dField StageSet(uint32_t word, uint32_t lsb, uint32_t width) {
  return {D3dField::Op::kStageSet, &D3dLayout::fetch_constants, 4 * word, ~(Bits(width) << lsb), Bits(width) << lsb, lsb, 0};
}
constexpr D3dField StageBorder() { return {D3dField::Op::kStageBorder, &D3dLayout::fetch_constants, 20, ~3u, 1, 0, 0}; }
constexpr D3dField StageGet(uint32_t word, uint32_t lsb, uint32_t width) {
  return {D3dField::Op::kStageGet, &D3dLayout::fetch_constants, 4 * word, 0, Bits(width), lsb, 0};
}
constexpr D3dField StageGetAll(uint32_t word, uint32_t lsb, uint32_t width) {
  return {D3dField::Op::kStageGetAll, &D3dLayout::fetch_constants, 4 * word, 0, Bits(width) << lsb, 0, 0};
}
constexpr D3dField StageByte(uint32_t D3dLayout::*f) { return {D3dField::Op::kStageByte, f, 0, 0, 0xFF, 0, 0}; }
inline constexpr D3dField kPrimitiveResetEnable = Set(&D3dLayout::mode_control, 21, 1, 0x40);  // SetRenderState_PrimitiveResetEnable (sub_826B0E90): MULTI_PRIM_IB_ENA
inline constexpr D3dField kFillMode = Set(&D3dLayout::mode_control, 3, 8, 0x40);  // SetRenderState_FillMode (sub_826AF8E8): POLYMODE, FRONT_PTYPE, BACK_PTYPE
inline constexpr D3dField kMultiSampleAntiAlias = Set(&D3dLayout::mode_control, 15, 1, 0x40);  // SetRenderState_MultiSampleAntiAlias (sub_826B0530): MSAA_ENABLE
inline constexpr D3dField kGetPrimitiveResetEnable = Get(&D3dLayout::mode_control, 21, 1);  // GetRenderState_PrimitiveResetEnable (sub_826B0EB0): MULTI_PRIM_IB_ENA
inline constexpr D3dField kGetFillMode = Get(&D3dLayout::mode_control, 3, 8);  // GetRenderState_FillMode (sub_826AF908): POLYMODE, FRONT_PTYPE, BACK_PTYPE
inline constexpr D3dField kGetMultiSampleAntiAlias = Get(&D3dLayout::mode_control, 15, 1);  // GetRenderState_MultiSampleAntiAlias (sub_826B0550): MSAA_ENABLE
inline constexpr D3dField kPrimitiveResetIndex = Store(&D3dLayout::reset_index, 0x4000000000);  // SetRenderState_PrimitiveResetIndex (sub_826B0EC0): the whole register
inline constexpr D3dField kGetPrimitiveResetIndex = Word(&D3dLayout::reset_index, 0);  // GetRenderState_PrimitiveResetIndex (sub_826B0EE0): the whole register
inline constexpr D3dField kZFunc = Set(&D3dLayout::depth_control, 4, 3, 0x20800);  // SetRenderState_ZFunc (sub_826B0048): ZFUNC
inline constexpr D3dField kTwoSidedStencilMode = Set(&D3dLayout::depth_control, 7, 1, 0x20800);  // SetRenderState_TwoSidedStencilMode (sub_826B00C0): BACKFACE_ENABLE
inline constexpr D3dField kStencilFunc = Set(&D3dLayout::depth_control, 8, 3, 0x800);  // SetRenderState_StencilFunc (sub_826B00F8): STENCILFUNC
inline constexpr D3dField kStencilFail = Set(&D3dLayout::depth_control, 11, 3, 0x20800);  // SetRenderState_StencilFail (sub_826B0128): STENCILFAIL
inline constexpr D3dField kStencilPass = Set(&D3dLayout::depth_control, 14, 3, 0x800);  // SetRenderState_StencilPass (sub_826B0198): STENCILZPASS
inline constexpr D3dField kStencilZFail = Set(&D3dLayout::depth_control, 17, 3, 0x20800);  // SetRenderState_StencilZFail (sub_826B0160): STENCILZFAIL
inline constexpr D3dField kCcwStencilFunc = Set(&D3dLayout::depth_control, 20, 3, 0x800);  // SetRenderState_CCW_StencilFunc (sub_826B01C8): STENCILFUNC_BF
inline constexpr D3dField kCcwStencilFail = Set(&D3dLayout::depth_control, 23, 3, 0x20800);  // SetRenderState_CCW_StencilFail (sub_826B01F8): STENCILFAIL_BF
inline constexpr D3dField kCcwStencilPass = Set(&D3dLayout::depth_control, 26, 3, 0x800);  // SetRenderState_CCW_StencilPass (sub_826B0268): STENCILZPASS_BF
inline constexpr D3dField kCcwStencilZFail = Set(&D3dLayout::depth_control, 29, 3, 0x20800);  // SetRenderState_CCW_StencilZFail (sub_826B0230): STENCILZFAIL_BF
inline constexpr D3dField kGetZFunc = Get(&D3dLayout::depth_control, 4, 3);  // GetRenderState_ZFunc (sub_826B0070): ZFUNC
inline constexpr D3dField kGetTwoSidedStencilMode = Get(&D3dLayout::depth_control, 7, 1);  // GetRenderState_TwoSidedStencilMode (sub_826B00E8): BACKFACE_ENABLE
inline constexpr D3dField kGetStencilFunc = Get(&D3dLayout::depth_control, 8, 3);  // GetRenderState_StencilFunc (sub_826B0118): STENCILFUNC
inline constexpr D3dField kGetStencilFail = Get(&D3dLayout::depth_control, 11, 3);  // GetRenderState_StencilFail (sub_826B0150): STENCILFAIL
inline constexpr D3dField kGetStencilPass = Get(&D3dLayout::depth_control, 14, 3);  // GetRenderState_StencilPass (sub_826B01B8): STENCILZPASS
inline constexpr D3dField kGetStencilZFail = Get(&D3dLayout::depth_control, 17, 3);  // GetRenderState_StencilZFail (sub_826B0188): STENCILZFAIL
inline constexpr D3dField kGetCcwStencilFunc = Get(&D3dLayout::depth_control, 20, 3);  // GetRenderState_CCW_StencilFunc (sub_826B01E8): STENCILFUNC_BF
inline constexpr D3dField kGetCcwStencilFail = Get(&D3dLayout::depth_control, 23, 3);  // GetRenderState_CCW_StencilFail (sub_826B0220): STENCILFAIL_BF
inline constexpr D3dField kGetCcwStencilPass = Get(&D3dLayout::depth_control, 26, 3);  // GetRenderState_CCW_StencilPass (sub_826B0288): STENCILZPASS_BF
inline constexpr D3dField kGetCcwStencilZFail = Get(&D3dLayout::depth_control, 29, 3);  // GetRenderState_CCW_StencilZFail (sub_826B0258): STENCILZFAIL_BF
inline constexpr D3dField kAlphaToMaskEnable = Set(&D3dLayout::color_control, 4, 1, 0x200);  // SetRenderState_AlphaToMaskEnable (sub_826B0EE8): ALPHA_TO_MASK_ENABLE
inline constexpr D3dField kAlphaToMaskOffsets = Set(&D3dLayout::color_control, 24, 8, 0x200);  // SetRenderState_AlphaToMaskOffsets (sub_826B0F18): ALPHA_TO_MASK_OFFSET0-3
inline constexpr D3dField kGetAlphaToMaskEnable = Get(&D3dLayout::color_control, 4, 1);  // GetRenderState_AlphaToMaskEnable (sub_826B0F08): ALPHA_TO_MASK_ENABLE
inline constexpr D3dField kHiZControlBit3 = Set(&D3dLayout::depth_word, 3, 1, 0x100);  // D3D_SetHiZControlBit3 (sub_826B10A0): bit 3
inline constexpr D3dField kHiZControlBit2 = Set(&D3dLayout::depth_word, 2, 1, 0x100);  // D3D_SetHiZControlBit2 (sub_826B10D0): bit 2
inline constexpr D3dField kHiZControlBit5 = Set(&D3dLayout::depth_word, 5, 1, 0x100);  // D3D_SetHiZControlBit5 (sub_826B1100): bit 5
inline constexpr D3dField kHiZControlByte1 = Byte(&D3dLayout::depth_word, 2, 0x100);  // D3D_SetHiZControlByte1 (sub_826B1130): bits 8-15
inline constexpr D3dField kGetHiZControlBit3 = Get(&D3dLayout::depth_word, 3, 1);  // D3D_GetHiZControlBit3 (sub_826B10C0): bit 3
inline constexpr D3dField kGetHiZControlBit2 = Get(&D3dLayout::depth_word, 2, 1);  // D3D_GetHiZControlBit2 (sub_826B10F0): bit 2
inline constexpr D3dField kGetHiZControlBit5 = Get(&D3dLayout::depth_word, 5, 1);  // D3D_GetHiZControlBit5 (sub_826B1120): bit 5
inline constexpr D3dField kStencilRef = Byte(&D3dLayout::stencil_ref_mask, 3, 0x10000000);  // SetRenderState_StencilRef (sub_826B0298): STENCILREF
inline constexpr D3dField kStencilMask = Byte(&D3dLayout::stencil_ref_mask, 2, 0x10000000);  // SetRenderState_StencilMask (sub_826B02B8): STENCILMASK
inline constexpr D3dField kStencilWriteMask = Byte(&D3dLayout::stencil_ref_mask, 1, 0x10000000);  // SetRenderState_StencilWriteMask (sub_826B02D8): STENCILWRITEMASK
inline constexpr D3dField kCcwStencilRef = Byte(&D3dLayout::stencil_ref_mask_back, 3, 0x20000000);  // SetRenderState_CCW_StencilRef (sub_826B02F8): STENCILREF_BF
inline constexpr D3dField kCcwStencilMask = Byte(&D3dLayout::stencil_ref_mask_back, 2, 0x20000000);  // SetRenderState_CCW_StencilMask (sub_826B0318): STENCILMASK_BF
inline constexpr D3dField kCcwStencilWriteMask = Byte(&D3dLayout::stencil_ref_mask_back, 1, 0x20000000);  // SetRenderState_CCW_StencilWriteMask (sub_826B0338): STENCILWRITEMASK_BF
inline constexpr D3dField kGetZEnable = Word(&D3dLayout::depth_enable_set, 0);  // GetRenderState_ZEnable (sub_826B0010): as set
inline constexpr D3dField kGetStencilEnable = Word(&D3dLayout::stencil_enable_set, 0);  // GetRenderState_StencilEnable (sub_826B00B8): as set
inline constexpr D3dField kGetScissorTestEnable = Word(&D3dLayout::scissor_enable, 0);  // GetRenderState_ScissorTestEnable (sub_826B03B8): as set
inline constexpr D3dField kGetColorWriteEnable = Word(&D3dLayout::color_mask_set, 0);  // GetRenderState_ColorWriteEnable (sub_826B05B8): as set
inline constexpr D3dField kGetColorWriteEnable1 = Word(&D3dLayout::color_mask_set, 4);  // GetRenderState_ColorWriteEnable1 (sub_826B05F8): as set
inline constexpr D3dField kGetColorWriteEnable2 = Word(&D3dLayout::color_mask_set, 8);  // GetRenderState_ColorWriteEnable2 (sub_826B0638): as set
inline constexpr D3dField kGetColorWriteEnable3 = Word(&D3dLayout::color_mask_set, 12);  // GetRenderState_ColorWriteEnable3 (sub_826B0678): as set
inline constexpr D3dField kGetHighPrecisionBlendEnable = Word(&D3dLayout::target_as_wide, 0);  // GetRenderState_HighPrecisionBlendEnable (sub_826B0B98): as set
inline constexpr D3dField kGetHighPrecisionBlendEnable1 = Word(&D3dLayout::target_as_wide, 4);  // GetRenderState_HighPrecisionBlendEnable1 (sub_826B0C48): as set
inline constexpr D3dField kGetHighPrecisionBlendEnable2 = Word(&D3dLayout::target_as_wide, 8);  // GetRenderState_HighPrecisionBlendEnable2 (sub_826B0CF8): as set
inline constexpr D3dField kGetHighPrecisionBlendEnable3 = Word(&D3dLayout::target_as_wide, 12);  // GetRenderState_HighPrecisionBlendEnable3 (sub_826B0DA8): as set
inline constexpr D3dField kGetBlendOp = Get(&D3dLayout::blend_control, 5, 3);  // GetRenderState_BlendOp (sub_826AFA60): COLOR_COMB_FCN
inline constexpr D3dField kGetBlendOpAlpha = Get(&D3dLayout::blend_control, 21, 3);  // GetRenderState_BlendOpAlpha (sub_826AFBF0): ALPHA_COMB_FCN
inline constexpr D3dField kAddressU = StageSet(0, 10, 3);  // SetSamplerState_AddressU (sub_826B18B0): CLAMP_X
inline constexpr D3dField kAddressV = StageSet(0, 13, 3);  // SetSamplerState_AddressV (sub_826B1900): CLAMP_Y
inline constexpr D3dField kAddressW = StageSet(0, 16, 3);  // SetSamplerState_AddressW (sub_826B1950): CLAMP_Z
inline constexpr D3dField kMipFilter = StageSet(3, 23, 2);  // SetSamplerState_MipFilter (sub_826B1490): mip_filter
inline constexpr D3dField kHGradientExpAdjust = StageSet(4, 22, 5);  // SetSamplerState_HGradientExpAdjust (sub_826B19F8): grad_exp_adjust_h
inline constexpr D3dField kVGradientExpAdjust = StageSet(4, 27, 5);  // SetSamplerState_VGradientExpAdjust (sub_826B1A50): grad_exp_adjust_v
inline constexpr D3dField kForceBorderWToMax = StageSet(5, 2, 1);  // D3D_SetSamplerForceBorderWToMax (sub_826B1AA8): force_bc_w_to_max
inline constexpr D3dField kTrilinearThreshold = StageSet(5, 3, 2);  // SetSamplerState_TrilinearThreshold (sub_826B19A0): tri_clamp
inline constexpr D3dField kBorderColor = StageBorder();  // SetSamplerState_BorderColor (sub_826B1840): border_color
inline constexpr D3dField kGetAddressU = StageGet(0, 10, 3);  // GetSamplerState_AddressU (sub_826B18E8): CLAMP_X
inline constexpr D3dField kGetAddressV = StageGet(0, 13, 3);  // GetSamplerState_AddressV (sub_826B1938): CLAMP_Y
inline constexpr D3dField kGetAddressW = StageGet(0, 16, 3);  // GetSamplerState_AddressW (sub_826B1988): CLAMP_Z
inline constexpr D3dField kGetMipFilter = StageGet(3, 23, 2);  // GetSamplerState_MipFilter (sub_826B14D0): mip_filter
inline constexpr D3dField kGetBorderColor = StageGetAll(5, 0, 2);  // GetSamplerState_BorderColor (sub_826B1890): border_color
inline constexpr D3dField kGetMaxAnisotropy = StageByte(&D3dLayout::stage_filter_index);  // GetSamplerState_MaxAnisotropy (sub_826B15E8): the stage's index
inline constexpr D3dField kGetMaxMipLevel = StageByte(&D3dLayout::texture_mip_floor);  // GetSamplerState_MaxMipLevel (sub_826B17B0): the stage's floor
inline constexpr D3dField kWrap0 = Wrap(0);  // SetRenderState_Wrap0 (sub_826B07A0): PARAM_WRAP_0
inline constexpr D3dField kWrap1 = Wrap(1);  // SetRenderState_Wrap1 (sub_826B07C0): PARAM_WRAP_1
inline constexpr D3dField kWrap2 = Wrap(2);  // SetRenderState_Wrap2 (sub_826B07E8): PARAM_WRAP_2
inline constexpr D3dField kWrap3 = Wrap(3);  // SetRenderState_Wrap3 (sub_826B0810): PARAM_WRAP_3
inline constexpr D3dField kWrap4 = Wrap(4);  // SetRenderState_Wrap4 (sub_826B0838): PARAM_WRAP_4
inline constexpr D3dField kWrap5 = Wrap(5);  // SetRenderState_Wrap5 (sub_826B0860): PARAM_WRAP_5
inline constexpr D3dField kWrap6 = Wrap(6);  // SetRenderState_Wrap6 (sub_826B0888): PARAM_WRAP_6
inline constexpr D3dField kWrap7 = Wrap(7);  // SetRenderState_Wrap7 (sub_826B08B0): PARAM_WRAP_7
inline constexpr D3dField kWrap8 = Wrap(8);  // SetRenderState_Wrap8 (sub_826B08D0): PARAM_WRAP_8
inline constexpr D3dField kWrap9 = Wrap(9);  // SetRenderState_Wrap9 (sub_826B08F0): PARAM_WRAP_9
inline constexpr D3dField kWrap10 = Wrap(10);  // SetRenderState_Wrap10 (sub_826B0918): PARAM_WRAP_10
inline constexpr D3dField kWrap11 = Wrap(11);  // SetRenderState_Wrap11 (sub_826B0940): PARAM_WRAP_11
inline constexpr D3dField kWrap12 = Wrap(12);  // SetRenderState_Wrap12 (sub_826B0968): PARAM_WRAP_12
inline constexpr D3dField kWrap13 = Wrap(13);  // SetRenderState_Wrap13 (sub_826B0990): PARAM_WRAP_13
inline constexpr D3dField kWrap14 = Wrap(14);  // SetRenderState_Wrap14 (sub_826B09B8): PARAM_WRAP_14
inline constexpr D3dField kWrap15 = Wrap(15);  // SetRenderState_Wrap15 (sub_826B09E0): PARAM_WRAP_15
inline constexpr D3dField kGetWrap1 = Get(&D3dLayout::wrapping, 4, 4);  // GetRenderState_Wrap1 (sub_826B0A10): PARAM_WRAP_1
inline constexpr D3dField kGetWrap2 = Get(&D3dLayout::wrapping, 8, 4);  // GetRenderState_Wrap2 (sub_826B0A20): PARAM_WRAP_2
inline constexpr D3dField kGetWrap3 = Get(&D3dLayout::wrapping, 12, 4);  // GetRenderState_Wrap3 (sub_826B0A30): PARAM_WRAP_3
inline constexpr D3dField kGetWrap5 = Get(&D3dLayout::wrapping, 20, 4);  // GetRenderState_Wrap5 (sub_826B0A50): PARAM_WRAP_5
inline constexpr D3dField kGetWrap7 = Get(&D3dLayout::wrapping, 28, 4);  // GetRenderState_Wrap7 (sub_826B0A70): PARAM_WRAP_7
}  // namespace d3d_fields

template <const D3dField& F, class Plans = detail::PlanFromLayout>
[[gnu::always_inline]] inline bool D3dSetField(const Memory& m, const D3dLayout& l, uint32_t device, uint64_t r4, uint64_t r5) {
  using Op = D3dField::Op;
  if constexpr (F.Staged()) {
    static_assert(F.op == Op::kStageSet || F.op == Op::kStageBorder);
    if (r4 >= 32) [[unlikely]] return false;
  }
  using Needs = detail::SetterNeeds<F.Dirty(), &D3dLayout::device_bytes, F.field>;
  return detail::OnDevice<Needs, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY {
    if constexpr (F.op == Op::kSet) {
      uint8_t* w = d + l.*F.field + F.offset;
      detail::Set32(w, (detail::At32(w) & F.keep) | (std::rotl(uint32_t(r4), int(F.rotate)) & F.take));
      mark.Mark(d, l);
    } else if constexpr (F.op == Op::kSetByte) {
      d[l.*F.field + F.offset] = uint8_t(r4);
      mark.Mark(d, l);
    } else {
      const uint32_t stage = uint32_t(r4);
      uint8_t* w = d + l.*F.field + 24 * stage + F.offset;
      if constexpr (F.op == Op::kStageSet)
        detail::Set32(w, (detail::At32(w) & F.keep) | (std::rotl(uint32_t(r5), int(F.rotate)) & F.take));
      else
        detail::Set32(w, (detail::At32(w) & F.keep) | (uint32_t(r5) != 0 ? 1u : 0u));
      mark.MarkNth(d, l, stage);
    }
    return true;
  });
}
template <const D3dField& F>
inline bool D3dGetField(const Memory& m, const D3dLayout& l, uint32_t device, uint64_t r4, uint64_t& value) {
  using Op = D3dField::Op;
  if (!detail::LayoutHas<D3dDirty{}>(l, l.*F.field)) [[unlikely]] return false;
  const uint8_t* d = detail::DeviceHost(m, l, device);
  if (!d) [[unlikely]] return false;
  if constexpr (F.op == Op::kGet) {
    value = (detail::At32(d + l.*F.field + F.offset) >> F.rotate) & F.take;
  } else {
    if (r4 >= 32) [[unlikely]] return false;
    const uint32_t stage = uint32_t(r4);
    if constexpr (F.op == Op::kStageByte) {
      value = d[l.*F.field + stage];
    } else {
      const uint32_t w = detail::At32(d + l.*F.field + 24 * stage + F.offset);
      if constexpr (F.op == Op::kStageGet) value = (w >> F.rotate) & F.take;
      else value = (w & F.take) ? ~uint64_t(0) : 0;
    }
  }
  return true;
}

}  // namespace any360::xdk
