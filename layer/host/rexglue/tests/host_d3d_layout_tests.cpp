// The D3D draw natives (d3d_draw.h) read every device field through the title's D3dLayout (d3d_state.h).
//
// - Gate: no numeric device offset is left in d3d_draw.h or d3d_cases.h (`d + N`, `device + N`, `d[N]`, a list of
//   offsets, a plain-memory check of the device by a number).
// - Relocated layout: each case of the self-test (d3d_cases.h) builds a call on Crackdown's layout; the native runs
//   on it, then on a copy of the same device whose fields all moved (each field with the bytes up to the next field,
//   the windows placed in reverse order, 16-byte alignment kept) under a layout giving the new offsets. Mapped back,
//   the two runs must leave the same device, the same memory everywhere else, the same registers and the same calls
//   to the runtime's functions (stand-ins logging their arguments, device addresses mapped back), and neither
//   may allocate.
// - A field moved alone: the device stays, one field of the layout points elsewhere. Some case must then leave
//   something different, for every field d3d_draw.h reads: a native that reads another field in its place, or a
//   number, is caught there or in the relocated run.
// Neither can see a field named consistently wrong (the same wrong name in the natives and in the cases): the
// renames' round trip against the code before and the Crackdown self-test (the natives against the title's own code
// on Crackdown's layout) cover that.
// Guest memory is a reserved 4 GB range whose pages are committed when first touched, so that random device words
// read as pointers land in memory; the pages a run touched are its result.
// Run: host_d3d_layout_tests
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "any360/host/d3d_cases.h"
#include "any360/host/d3d_draw.h"
#include "any360/sys/alloc_meter.h"
#include "any360/sys/graphics.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 40) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

namespace draw = any360::host::rexglue::d3d_draw;
namespace hx = any360::host::rexglue::xdk;
namespace cases = any360::host::rexglue::d3d;
using any360::xdk::D3dLayout;

// ---------------------------------------------------------------------------------------------------------------
// Guest memory: 4 GB reserved, pages committed on first touch (zero), the touched pages listed.

constexpr uint64_t kGuestBytes = 1ull << 32;
constexpr uint32_t kPage = 4096;
uint8_t* g_base = nullptr;
std::vector<uint32_t> g_touched;  // page numbers, in the order first touched
std::vector<uint8_t> g_is_touched(kGuestBytes / kPage);
constexpr size_t kMaxPages = 32768;  // 128 MB: a run touching more is a runaway (a size read from random words)
const char* g_kind = "";

#ifdef _WIN32
LONG CALLBACK CommitOnTouch(EXCEPTION_POINTERS* e) {
  if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  const auto at = reinterpret_cast<uint8_t*>(e->ExceptionRecord->ExceptionInformation[1]);
  if (at < g_base || at >= g_base + kGuestBytes) return EXCEPTION_CONTINUE_SEARCH;
  const uint32_t page = uint32_t((at - g_base) / kPage);
  if (g_touched.size() >= kMaxPages) {
    std::fprintf(stderr, "%s: more than %zu pages touched (at %08X)\n", g_kind, kMaxPages, page * kPage);
    std::_Exit(3);
  }
  if (!VirtualAlloc(g_base + uint64_t(page) * kPage, kPage, MEM_COMMIT, PAGE_READWRITE)) return EXCEPTION_CONTINUE_SEARCH;
  if (!g_is_touched[page]) g_is_touched[page] = 1, g_touched.push_back(page);
  return EXCEPTION_CONTINUE_EXECUTION;
}
void ReserveGuest() {
  g_touched.reserve(kMaxPages);
  g_base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kGuestBytes, MEM_RESERVE, PAGE_READWRITE));
  AddVectoredExceptionHandler(1, &CommitOnTouch);
}
void ForgetPages() {
  for (uint32_t page : g_touched) {
    VirtualFree(g_base + uint64_t(page) * kPage, kPage, MEM_DECOMMIT);
    g_is_touched[page] = 0;
  }
  g_touched.clear();
}
void CollectTouched() {}
#else
void ReserveGuest() {
  g_touched.reserve(kMaxPages);
  g_base = static_cast<uint8_t*>(
      mmap(nullptr, kGuestBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
}
void CollectTouched() {
  std::vector<unsigned char> resident(kGuestBytes / kPage);
  mincore(g_base, kGuestBytes, resident.data());
  for (uint32_t page = 0; page < resident.size(); ++page)
    if ((resident[page] & 1) && !g_is_touched[page]) g_is_touched[page] = 1, g_touched.push_back(page);
}
void ForgetPages() {
  CollectTouched();
  for (uint32_t page : g_touched) {
    madvise(g_base + uint64_t(page) * kPage, kPage, MADV_DONTNEED);
    g_is_touched[page] = 0;
  }
  g_touched.clear();
}
#endif

uint8_t* Host(uint32_t a) { return g_base + a; }
uint32_t Get(uint32_t a) { return draw::detail::At32(Host(a)); }
void Put(uint32_t a, uint32_t v) { draw::detail::Set32(Host(a), v); }

// A run's result: the touched pages' bytes.
using Pages = std::map<uint32_t, std::vector<uint8_t>>;
Pages TakePages() {
  CollectTouched();
  Pages pages;
  for (uint32_t page : g_touched) {
    const uint8_t* p = g_base + uint64_t(page) * kPage;
    pages[page].assign(p, p + kPage);
  }
  return pages;
}
// Memory as `pages` hold it: the pages it does not hold given back (zero when touched again), its own rewritten.
void PutPages(const Pages& pages) {
  CollectTouched();
  std::vector<uint32_t> kept;
  kept.reserve(std::max<size_t>(g_touched.capacity(), kMaxPages));
  for (uint32_t page : g_touched) {
    if (pages.count(page)) {
      kept.push_back(page);
      continue;
    }
#ifdef _WIN32
    VirtualFree(g_base + uint64_t(page) * kPage, kPage, MEM_DECOMMIT);
#else
    madvise(g_base + uint64_t(page) * kPage, kPage, MADV_DONTNEED);
#endif
    g_is_touched[page] = 0;
  }
  g_touched.swap(kept);
  for (const auto& [page, bytes] : pages) std::memcpy(g_base + uint64_t(page) * kPage, bytes.data(), kPage);
}
uint8_t ByteOf(const Pages& pages, uint32_t a) {
  const auto it = pages.find(a / kPage);
  return it == pages.end() ? 0 : it->second[a % kPage];
}

// ---------------------------------------------------------------------------------------------------------------
// The layout's words: device offsets (relocated) and the others (values, guest addresses, sizes, the query's own
// offsets). Every word of D3dLayout is in exactly one list (checked).

struct Word {
  const char* name;
  std::function<uint32_t&(D3dLayout&)> at;
  uint32_t scale = 1;  // float_constant_base: a register index, the device offset 16 times it
};
#define OFFSET(x) Word{#x, [](D3dLayout& l) -> uint32_t& { return l.x; }}
#define OTHER(x) Word{#x, [](D3dLayout& l) -> uint32_t& { return l.x; }}
const std::vector<Word>& Offsets() {
  static const std::vector<Word> words = {
      OFFSET(state_dirty), OFFSET(constant_dirty), OFFSET(blend_control), OFFSET(blend_flags), OFFSET(target_blend[0]),
      OFFSET(target_blend[1]), OFFSET(target_blend[2]), OFFSET(target_blend[3]), OFFSET(bool_constants[0]),
      OFFSET(bool_constants[1]), OFFSET(int_constants[0]), OFFSET(int_constants[1]),
      Word{"float_constant_base[0]", [](D3dLayout& l) -> uint32_t& { return l.float_constant_base[0]; }, 16},
      Word{"float_constant_base[1]", [](D3dLayout& l) -> uint32_t& { return l.float_constant_base[1]; }, 16},
      OFFSET(float_dirty[0]), OFFSET(float_dirty[1]), OFFSET(fetch_constants), OFFSET(vertex_fetch_last),
      OFFSET(fetch_dirty), OFFSET(texture_bound), OFFSET(stream_bound), OFFSET(texture_mip_floor),
      OFFSET(texture_mip_ceiling), OFFSET(stream_stride), OFFSET(shader_stream_stride), OFFSET(resource_fence),
      OFFSET(resource_busy_mask), OFFSET(release_cursor), OFFSET(release_end), OFFSET(stage_filter_index),
      OFFSET(stage_lod_limit), OFFSET(vertex_declaration), OFFSET(pixel_shader), OFFSET(vertex_shader),
      OFFSET(shader_flags), OFFSET(clip_control), OFFSET(mode_control), OFFSET(vte_control), OFFSET(poly_offset),
      OFFSET(surfaces), OFFSET(tiled_surfaces), OFFSET(surface_info), OFFSET(color_info), OFFSET(color_mask),
      OFFSET(depth_control), OFFSET(depth_word), OFFSET(color_mask_set), OFFSET(depth_enable_set),
      OFFSET(stencil_enable_set), OFFSET(target_as_wide), OFFSET(bin_mask_set), OFFSET(tiling_flags),
      OFFSET(depth_flags), OFFSET(tiling_options), OFFSET(tiling_pending[0]), OFFSET(tiling_pending[1]),
      OFFSET(tiling_hiz_pitch), OFFSET(command_cursor), OFFSET(command_end), OFFSET(command_limit), OFFSET(begin_end),
      OFFSET(segment), OFFSET(segment_top), OFFSET(color_control), OFFSET(blend_color), OFFSET(clip_planes),
      OFFSET(clip_plane_flag), OFFSET(index_buffer), OFFSET(viewport_set), OFFSET(scissor_set), OFFSET(window_scissor),
      OFFSET(viewport_scale), OFFSET(scissor_enable), OFFSET(tiled_size), OFFSET(tile_count), OFFSET(tile_rects),
      OFFSET(tile_offsets), OFFSET(tile_bins), OFFSET(sample_control), OFFSET(reset_index), OFFSET(wrapping),
      OFFSET(stencil_ref_mask), OFFSET(stencil_ref_mask_back), OFFSET(gpu_done_frame), OFFSET(query_flags),
      OFFSET(depth_info), OFFSET(viz_ids), OFFSET(viz_depth), OFFSET(viz_used), OFFSET(viz_control),
      OFFSET(segment_counter), OFFSET(segment_start), OFFSET(segment_word), OFFSET(segment_saved),
      OFFSET(tiled_recording), OFFSET(pending_segments), OFFSET(segment_chain), OFFSET(ring_write),
      OFFSET(capture_interface), OFFSET(ring_callback), OFFSET(state_busy), OFFSET(mirror_2100), OFFSET(mirror_2180),
      OFFSET(mirror_2280), OFFSET(mirror_2300), OFFSET(shader_interpolation), OFFSET(owner_thread),
      OFFSET(pending_range), OFFSET(fence_scratch), OFFSET(fence_shift), OFFSET(begin_counts), OFFSET(present_mode),
      OFFSET(mark_ring), OFFSET(mark_mode), OFFSET(mark_read), OFFSET(mark_write), OFFSET(ring_base), OFFSET(ring_wrap),
      OFFSET(tiling_bins_set), OFFSET(tile_values), OFFSET(tiling_hiz_height), OFFSET(tiling_begin_flags),
      OFFSET(clear_color), OFFSET(clear_depth), OFFSET(clear_stencil), OFFSET(tiled_depth), OFFSET(tiled_depth_state),
      OFFSET(tile_lists[0]), OFFSET(tile_lists[1]), OFFSET(saved_chain), OFFSET(saved_command)};
  return words;
}
const std::vector<Word>& Others() {
  static const std::vector<Word> words = {
      OTHER(variant),
      OTHER(dirty_word[0]), OTHER(dirty_word[1]), OTHER(dirty_word[2]), OTHER(dirty_word[3]), OTHER(dirty_word[4]), OTHER(dirty_word[5]),
      OTHER(dirty_word[6]), OTHER(dirty_word[7]), OTHER(dirty_word[8]), OTHER(dirty_word[9]), OTHER(dirty_word[10]),
      OTHER(dirty_top[0]), OTHER(dirty_top[1]), OTHER(dirty_top[2]), OTHER(dirty_top[3]), OTHER(dirty_top[4]), OTHER(dirty_top[5]),
      OTHER(dirty_top[6]), OTHER(dirty_top[7]), OTHER(dirty_top[8]), OTHER(dirty_top[9]), OTHER(dirty_top[10]),
      OTHER(blend_extent), OTHER(device_bytes), OTHER(sampler_filter_table), OTHER(zero_float),
      OTHER(blend_byte_scale), OTHER(blend_float_scale), OTHER(blend_rounding), OTHER(slope_scale_factor),
      OTHER(surface_viewport), OTHER(surface_scissor), OTHER(query_device), OTHER(query_type), OTHER(query_state),
      OTHER(query_frame), OTHER(query_blocks), OTHER(query_block_count), OTHER(query_bytes),
      OTHER(tiled_mask), OTHER(tiled_match_mask), OTHER(recording_mask), OTHER(query_mask), OTHER(no_query_mask),
      OTHER(query_options_mask), OTHER(query_pending), OTHER(tiling_options_mask), OTHER(tiling_whole_mask),
      OTHER(target_format_mask), OTHER(depth_word_mask), OTHER(shader_flag_mask),
      OTHER(direct_scratch_mask), OTHER(no_segment_mask), OTHER(top_round_mask), OTHER(segment_tag_mask),
      OTHER(texture_record), OTHER(stream_record), OTHER(stream_offset)};
  return words;
}

void TestWordsListed() {
  D3dLayout l;
  std::vector<int> seen(sizeof(D3dLayout) / 4);
  static_assert(sizeof(D3dLayout) % 4 == 0);
  for (const auto* list : {&Offsets(), &Others()})
    for (const Word& w : *list) {
      const size_t at = size_t(reinterpret_cast<uint8_t*>(&w.at(l)) - reinterpret_cast<uint8_t*>(&l)) / 4;
      CHECK(at < seen.size());
      if (at < seen.size()) ++seen[at];
    }
  for (size_t i = 0; i < seen.size(); ++i) {
    if (seen[i] != 1) std::printf("  D3dLayout word %zu listed %d times\n", i, seen[i]);
    CHECK(seen[i] == 1);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The relocation: windows (a field's offset to the next field's), each placed anew.

constexpr uint32_t kDevice = 0x40010000u, kDeviceSpan = 0x8000u;
constexpr uint32_t kScratch = 0x40100000u, kStack = 0x40200000u, kTables = 0x40300000u, kThread = 0x40400000u;
constexpr uint32_t kSlot = 0x40500000u;
uint32_t g_device_used = kDeviceSpan;  // the device bytes the layout's windows cover (filled; the rest zero)

struct Window {
  uint32_t start, end, moved;
};
struct Relocation {
  std::vector<Window> windows;
  // An offset of the first layout to the second's (UINT32_MAX: in no window).
  uint32_t Forward(uint32_t o) const {
    for (const Window& w : windows)
      if (o >= w.start && o < w.end) return w.moved + (o - w.start);
    return UINT32_MAX;
  }
  uint32_t Back(uint32_t o) const {
    for (const Window& w : windows)
      if (o >= w.moved && o < w.moved + (w.end - w.start)) return w.start + (o - w.moved);
    return UINT32_MAX;
  }
};

bool Known(uint32_t v) { return v != 0xFFFFFFFFu; }

// Windows: from each field to the next one's start, a field inside another's extent (the words the code reads past
// it, `extents`: a register mirror, a list) kept in that field's window.
Relocation Relocate(const D3dLayout& base, D3dLayout& moved, const std::map<std::string, uint32_t>& extents) {
  D3dLayout b = base;
  std::map<uint32_t, uint32_t> ends;  // field start -> the end of what the code reads from it
  for (const Word& w : Offsets()) {
    if (!Known(w.at(b))) continue;
    const uint32_t start = w.at(b) * w.scale;
    const auto e = extents.find(w.name);
    ends[start] = std::max(ends[start], start + (e == extents.end() ? 0u : e->second));
  }
  Relocation r;
  for (auto it = ends.begin(); it != ends.end();) {
    const uint32_t start = it->first;
    uint32_t end = it->second;
    for (++it; it != ends.end() && it->first < end; ++it) end = std::max(end, it->second);
    r.windows.push_back({start, it != ends.end() ? it->first : std::max(end, start + 64), 0});
  }
  uint32_t at = 16;
  for (auto it = r.windows.rbegin(); it != r.windows.rend(); ++it) {
    at = ((at + 15) & ~15u) + (it->start & 15u);
    it->moved = at;
    at += (it->end - it->start) + 16;
  }
  CHECK(at <= kDeviceSpan);
  moved = base;
  for (const Word& w : Offsets()) {
    const uint32_t v = w.at(b);
    if (!Known(v)) continue;
    const uint32_t to = r.Forward(v * w.scale);
    CHECK(to != UINT32_MAX && to % w.scale == 0);
    w.at(moved) = to / w.scale;
  }
  return r;
}

// ---------------------------------------------------------------------------------------------------------------
// The runtime's functions: stand-ins that log their arguments (device addresses as offsets of the first layout).

struct Call {
  std::array<uint64_t, 10> words;
  bool operator==(const Call&) const = default;
};
std::vector<Call> g_calls;
const Relocation* g_mapping = nullptr;  // set while the relocated layout runs

uint64_t MapBack(uint64_t v) {
  if (v >= kDevice && v < kDevice + kDeviceSpan) {
    const uint32_t o = uint32_t(v - kDevice);
    const uint32_t back = g_mapping && o != 0 ? g_mapping->Back(o) : o;
    return back == UINT32_MAX ? 0xBAD00000u | o : kDevice + back;
  }
  return v;
}

template <int kId>
void StandIn(PPCContext& c, uint8_t*) {
  uint64_t f1;
  std::memcpy(&f1, &c.f1.f64, 8);
  g_calls.push_back({{uint64_t(kId), MapBack(c.r3.u64), MapBack(c.r4.u64), MapBack(c.r5.u64), MapBack(c.r6.u64),
                      MapBack(c.r7.u64), MapBack(c.r8.u64), MapBack(c.r9.u64), MapBack(c.r10.u64), f1}});
  const D3dLayout& l = hx::g_d3d_layout;
  if constexpr (kId == 1) {  // make_room: the cursor
    c.r3.u64 = c.r3.u32 >= kDevice && c.r3.u32 < kDevice + kDeviceSpan ? Get(c.r3.u32 + l.command_cursor) : 0;
  } else if constexpr (kId == 9 || kId == 18) {  // allocate, list_block: a block in the scratch
    c.r3.u64 = kScratch + (kId == 9 ? 0x3E000u : 0x3F000u);
  } else {
    c.r3.u64 = 0;
  }
}

struct Backend : any360::sys::GpuBackend {
  void InitializeRingBuffer(any360::sys::Guest, uint32_t, uint32_t) override {}
  void EnableReadPointerWriteBack(any360::sys::Guest, uint32_t, uint32_t) override {}
  bool SubmitIndirect(uint32_t position, uint32_t address, uint32_t dwords) override {
    g_calls.push_back({{100, position, MapBack(address), dwords, 0, 0, 0, 0, 0, 0}});
    return true;
  }
};
Backend g_backend;

void SetRuntime() {
  draw::Runtime& rt = draw::g_runtime;
  rt.make_room = &StandIn<1>, rt.upload_constants = &StandIn<2>, rt.upload_words = &StandIn<3>;
  rt.flush_shaders = &StandIn<4>, rt.flush_state = &StandIn<5>, rt.flush_misc = &StandIn<6>;
  rt.flush_waits = &StandIn<7>, rt.query_occlusion = &StandIn<8>, rt.allocate = &StandIn<9>;
  rt.clear_target = &StandIn<10>, rt.restore_viewport = &StandIn<11>, rt.surface_level = &StandIn<12>;
  rt.resolve_clear_color = &StandIn<13>, rt.resolve_clear_depth = &StandIn<14>, rt.release_block = &StandIn<15>;
  rt.constant_list = &StandIn<16>, rt.clear_color_pack = &StandIn<17>, rt.list_block = &StandIn<18>;
  rt.block_on_fence = &StandIn<19>, rt.ring_space = &StandIn<20>, rt.ring_submit = &StandIn<21>;
  rt.segment_submit = &StandIn<22>, rt.segment_room = &StandIn<23>, rt.pending_segment = &StandIn<24>;
  rt.fence = &StandIn<25>, rt.set_predication = &StandIn<26>, rt.tile_samples = &StandIn<27>;
  rt.resolve = &StandIn<28>, rt.viewport_of = &StandIn<29>, rt.scissor_of = &StandIn<30>;
  rt.set_viewport = &StandIn<31>, rt.clear = &StandIn<32>, rt.tiling_failed = &StandIn<33>;
  rt.begin_tiled_recording = &StandIn<34>, rt.end_tiled_recording = &StandIn<35>, rt.tile_select = &StandIn<36>;
  rt.tile_resources = &StandIn<37>, rt.tile_wait = &StandIn<38>, rt.lock_l2 = &StandIn<39>;
  rt.unlock_l2 = &StandIn<40>, rt.destroy_resource = &StandIn<41>;
  // The runtime's data: tables in guest memory (small non-zero words: divisors, sizes), the profiler's slots empty,
  // the device's slot leading to the device.
  uint32_t at = kTables;
  const auto table = [&](uint32_t bytes) {
    const uint32_t t = at;
    at += (bytes + 255) & ~255u;
    return t;
  };
  rt.fetch_swizzles = table(16), rt.fetch_sizes = table(64), rt.swap_word = table(4), rt.tiled_callback = table(4);
  rt.tiling_surface = table(64), rt.tiling_rect = table(16), rt.pix_slot = table(4), rt.pix_slot_2 = table(4);
  rt.clear_depth_offset = table(8), rt.clear_depth_scale = table(8), rt.resolve_format_table = table(256);
  rt.resolve_default_point = table(8), rt.resolve_pixel_shader = table(64), rt.resolve_offset_float = table(4);
  rt.primitive_table = table(256), rt.clear_vertex_shader = table(128), rt.clear_pixel_shader = table(64);
  rt.clear_default_color = table(4);
  rt.device_slot = kSlot;
}
void PutRuntimeData(std::mt19937_64& rng) {
  for (uint32_t a = kTables; a < kTables + 0x2000; a += 4) Put(a, 1 + uint32_t(rng() % 4));
  const draw::Runtime& rt = draw::g_runtime;
  Put(rt.pix_slot, kTables + 0x3000), Put(rt.pix_slot_2, kTables + 0x3000), Put(kTables + 0x3000, 0);
  Put(kSlot, kSlot + 16), Put(kSlot + 16, kDevice);
}

// ---------------------------------------------------------------------------------------------------------------
// The cases.

struct Kind {
  const char* name;
  bool (*native)(PPCContext&, uint8_t*);
  void (*setup)(cases::CallSetup&, PPCContext&);
};
#define KIND(...) Kind{#__VA_ARGS__, &cases::state::__VA_ARGS__::Native, &cases::state::__VA_ARGS__::Setup}

// The natives no self-test case runs: their registers drawn here (pointers into the scratch, counts in range).
uint32_t InScratch(std::mt19937_64& rng, uint32_t bytes) {
  return kScratch + 0x1000u + 16u * uint32_t(rng() % ((cases::kScratchBytes - 0x8000u - bytes) / 16));
}
void TilingDevice(cases::CallSetup& s, std::mt19937_64& rng) {
  const D3dLayout& l = hx::g_d3d_layout;
  Put(s.device + l.tile_count, uint32_t(rng() % 16));
  for (const uint32_t list : {l.segment_chain, l.tile_lists[0], l.tile_lists[1]}) {
    const uint32_t block = InScratch(rng, 0x400);
    Put(s.device + list + 8, block), Put(s.device + list + 12, block + (rng() % 2 ? 0x400u : 8u));
  }
  Put(s.device + l.command_cursor, InScratch(rng, 0x2000));
  Put(s.device + l.command_limit, Get(s.device + l.command_cursor) + 0x1800u);
  Put(s.device + l.command_end, Get(s.device + l.command_cursor) + 0x1700u);
  Put(s.device + l.capture_interface, rng() % 4 ? 0 : uint32_t(rng()));
  Put(s.device + l.ring_callback, rng() % 4 ? 0 : uint32_t(rng()));
}
void ResourceLockSetup(cases::CallSetup& s, PPCContext& ctx) {
  std::mt19937_64& rng = *s.rng;
  const uint32_t resource = InScratch(rng, 64);
  ctx.r3.u64 = resource, ctx.r4.u64 = rng() % 2, ctx.r5.u64 = rng() % 2;
  ctx.r6.u64 = InScratch(rng, 0x1000), ctx.r7.u64 = InScratch(rng, 0x1000);
  ctx.r9.u64 = 1 + rng() % 0x800, ctx.r10.u64 = uint32_t(rng()) & 0x3Fu;
  Put(resource + 8, rng() % 2 ? 0 : uint32_t(rng())), Put(resource + 12, rng() % 2 ? 0 : uint32_t(rng()));
  Put(s.device + hx::g_d3d_layout.owner_thread, rng() % 2 ? 0x1234u : uint32_t(rng()));
}
void TileSelectSetup(cases::CallSetup& s, PPCContext& ctx) {
  std::mt19937_64& rng = *s.rng;
  ctx.r3.u64 = InScratch(rng, 368);
  TilingDevice(s, rng);
  Put(s.device + hx::g_d3d_layout.ring_wrap, 0x3FFu);
  Put(s.device + hx::g_d3d_layout.ring_base, InScratch(rng, 0x1000));
}
void RecordingSetup(cases::CallSetup& s, PPCContext& ctx) {
  std::mt19937_64& rng = *s.rng;
  ctx.r3.u64 = s.device, ctx.r5.u64 = uint32_t(rng()) & 0x3F000003u;
  TilingDevice(s, rng);
}
void BeginTilingSetup(cases::CallSetup& s, PPCContext& ctx) {
  std::mt19937_64& rng = *s.rng;
  const uint32_t count = 1 + uint32_t(rng() % 15), rects = InScratch(rng, 16 * 16);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t x = uint32_t(rng() % 1280), y = uint32_t(rng() % 720);
    Put(rects + 16 * i, x), Put(rects + 16 * i + 4, y);
    Put(rects + 16 * i + 8, x + 1 + uint32_t(rng() % 640)), Put(rects + 16 * i + 12, y + 1 + uint32_t(rng() % 360));
  }
  ctx.r3.u64 = s.device, ctx.r4.u64 = uint32_t(rng() % 8), ctx.r5.u64 = count, ctx.r6.u64 = rects;
  ctx.r7.u64 = rng() % 2 ? InScratch(rng, 16) : 0, ctx.r9.u64 = uint32_t(rng() % 256);
  ctx.f1.f64 = double(rng() % 1000) / 1000.0;
  TilingDevice(s, rng);
}
void EndTilingSetup(cases::CallSetup& s, PPCContext& ctx) {
  std::mt19937_64& rng = *s.rng;
  ctx.r3.u64 = s.device, ctx.r4.u64 = uint32_t(rng() % 8), ctx.r5.u64 = rng() % 2 ? InScratch(rng, 256) : 0;
  ctx.r6.u64 = rng() % 2 ? InScratch(rng, 64) : 0, ctx.r7.u64 = rng() % 2 ? InScratch(rng, 16) : 0;
  ctx.r9.u64 = uint32_t(rng() % 256), ctx.r10.u64 = uint32_t(rng() % 4), ctx.f1.f64 = 0.5;
  TilingDevice(s, rng);
}
void RingSetup(cases::CallSetup& s, PPCContext& ctx) {
  std::mt19937_64& rng = *s.rng;
  const D3dLayout& l = hx::g_d3d_layout;
  ctx.r3.u64 = s.device, ctx.r4.u64 = InScratch(rng, 64), ctx.r5.u64 = rng() % 4 ? 1 : uint32_t(rng() % 3);
  ctx.r6.u64 = uint32_t(rng() % 0x1000), ctx.r7.u64 = uint32_t(rng() % 3), ctx.r8.u64 = InScratch(rng, 64);
  TilingDevice(s, rng);
  Put(s.device + l.segment_start, Get(s.device + l.command_cursor) - 0x40u);
  Put(s.device + l.pending_segments, rng() % 2 ? 0 : uint32_t(rng() % 4));
  Put(s.device + l.gpu_done_frame, InScratch(rng, 16));
}
bool ResourceLockNative(PPCContext& c, uint8_t* b) { return draw::ResourceLock(c, b, hx::g_memory, true); }
bool TileSelectNative(PPCContext& c, uint8_t* b) { return draw::TileSelect(c, b, hx::g_memory); }
bool BeginRecordingNative(PPCContext& c, uint8_t* b) { return draw::BeginTiledRecording(c, b, hx::g_memory); }
bool EndRecordingNative(PPCContext& c, uint8_t* b) { return draw::EndTiledRecording(c, b, hx::g_memory); }
template <bool kRecords>
bool BeginTilingNative(PPCContext& c, uint8_t* b) { return draw::BeginTiling(c, b, hx::g_memory, kRecords); }
bool EndTilingNative(PPCContext& c, uint8_t* b) { return draw::EndTiling(c, b, hx::g_memory); }
bool RingSubmitNative(PPCContext& c, uint8_t*) {
  const D3dLayout& l = hx::g_d3d_layout;
  return draw::RingSubmit(c, hx::g_memory, l, any360::xdk::D3dRingExtent(l));
}
bool SegmentSubmitNative(PPCContext& c, uint8_t* b) {
  const D3dLayout& l = hx::g_d3d_layout;
  return draw::SegmentSubmit(c, b, hx::g_memory, l, any360::xdk::D3dRingExtent(l));
}
bool SegmentCloseNative(PPCContext& c, uint8_t* b) {
  const D3dLayout& l = hx::g_d3d_layout;
  return draw::SegmentClose(c, b, hx::g_memory, l, any360::xdk::D3dRingExtent(l));
}

const std::vector<Kind>& Kinds() {
  static const std::vector<Kind> kinds = {
      KIND(WindowScissor<false>), KIND(WindowScissor<true>), KIND(ResourceRefCountCase<false>),
      KIND(ResourceRefCountCase<true>), KIND(DrawIndexed<false>), KIND(DrawIndexed<true>),
      KIND(DrawIndexed<false, true>), KIND(DrawIndexed<false, true, false>), KIND(DrawIndexed<true, true, false>),
      KIND(Begin<false, false>), KIND(Begin<false, true>), KIND(Begin<true, false>), KIND(Begin<true, true>),
      KIND(Predication<false>), KIND(Predication<true>), KIND(Query<false>), KIND(Query<true>), KIND(ClearCase<false>),
      KIND(ClearCase<true>), KIND(ClearTargetCase<false>), KIND(SwapPacketCase<false>), KIND(FenceCase<false>),
      KIND(FenceCase<true>), KIND(SegmentEndCase<false>), KIND(ChainSegmentCase), KIND(ReplayCase<false>),
      KIND(ResolveCase<false>), KIND(ResolveCase<true>), KIND(GroupHelper<false, false>),
      KIND(GroupHelper<false, true>), KIND(GroupHelper<true, false>), KIND(GroupHelper<true, true>),
      KIND(StateHelper<false>), KIND(OcclusionHelper<false>), KIND(OcclusionHelper<true>), KIND(ShaderLink),
      KIND(ShaderLinkWith<3, draw::kNoLinkByteUnread, 20, 9>), KIND(ShaderLinkWith<4, 8, 20, 9>),
      KIND(ShaderLinkWith<3, 0, 16, 10>), KIND(ShaderLinkWith<4, 0, 16, 10>),
      KIND(FetchPatch), KIND(ShaderHelper<false>), KIND(ConstantListCase<false>),
      Kind{"ResourceLock", &ResourceLockNative, &ResourceLockSetup},
      Kind{"TileSelect", &TileSelectNative, &TileSelectSetup},
      Kind{"BeginTiledRecording", &BeginRecordingNative, &RecordingSetup},
      Kind{"EndTiledRecording", &EndRecordingNative, &RecordingSetup},
      Kind{"BeginTiling (PM4)", &BeginTilingNative<false>, &BeginTilingSetup},
      Kind{"BeginTiling (records)", &BeginTilingNative<true>, &BeginTilingSetup},
      Kind{"EndTiling", &EndTilingNative, &EndTilingSetup},
      Kind{"RingSubmit", &RingSubmitNative, &RingSetup},
      Kind{"SegmentSubmit", &SegmentSubmitNative, &RingSetup},
      Kind{"SegmentClose", &SegmentCloseNative, &RingSetup}};
  return kinds;
}

// One call's starting point, built on Crackdown's layout: the device (random words, none pointing into it), the
// scratch (random), the runtime's data, then the case's own setup.
struct Start {
  Pages pages;
  PPCContext ctx;
};
Start Build(const Kind& k, uint64_t seed) {
  g_kind = k.name;
  hx::UseD3dLayout(D3dLayout{});
  ForgetPages();
  std::mt19937_64 rng(seed);
  for (uint32_t a = kDevice; a < kDevice + g_device_used; a += 4) {
    uint32_t v = uint32_t(rng());
    if (v >= kDevice && v < kDevice + kDeviceSpan + 0x100000u) v ^= 0x80000000u;
    const uint32_t kind = uint32_t(rng() % 8);  // an eighth 0, a quarter small, the rest any value
    Put(a, kind == 0 ? 0 : kind < 3 ? uint32_t(rng() % 256) : v);
  }
  Put(kDevice + D3dLayout{}.tile_count, 1 + uint32_t(rng() % 4));  // a device's tiles: 1 to 4, as the games set them
  for (uint32_t a = kScratch; a < kScratch + cases::kScratchBytes; a += 4) Put(a, uint32_t(rng()));
  for (uint32_t a = kStack - 0x2000; a < kStack + 0x1000; a += 4) Put(a, uint32_t(rng()));
  Put(kThread + 256, kThread + 0x400), Put(kThread + 0x400 + 332, 0x1234);
  PutRuntimeData(rng);
  Start s{};
  s.ctx.r1.u64 = kStack, s.ctx.r13.u64 = kThread;
  cases::CallSetup cs;
  cs.base = g_base, cs.device = kDevice, cs.scratch = kScratch, cs.stack = kStack, cs.rng = &rng;
  k.setup(cs, s.ctx);
  s.pages = TakePages();
  return s;
}

struct Outcome {
  bool taken = false;
  Pages pages;
  PPCContext ctx;
  std::vector<Call> calls;
  int64_t allocs = 0;
};
Outcome Run(const Kind& k, const Pages& start, const PPCContext& ctx, const D3dLayout& layout,
            const Relocation* mapping) {
  PutPages(start);
  hx::UseD3dLayout(layout);
  g_mapping = mapping;
  g_calls.clear();
  Outcome o;
  o.ctx = ctx;
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  o.taken = k.native(o.ctx, g_base);
  o.allocs = int64_t((any360::sys::ThreadAllocations() - before).count);
  o.calls = g_calls;
  o.pages = TakePages();
  g_mapping = nullptr;
  hx::UseD3dLayout(D3dLayout{});
  return o;
}

// The arguments as the relocated layout's: a device address past its base (a field's) moved with its window.
PPCContext MovedContext(PPCContext c, const Relocation& r) {
  for (decltype(c.r3)* reg : {&c.r3, &c.r4, &c.r5, &c.r6, &c.r7, &c.r8, &c.r9, &c.r10}) {
    const uint64_t v = reg->u64;
    if (v > kDevice && v < kDevice + kDeviceSpan)
      if (const uint32_t to = r.Forward(uint32_t(v - kDevice)); to != UINT32_MAX) reg->u64 = kDevice + to;
  }
  return c;
}

// The relocated run's pages as the first layout's: the device's windows moved back.
Pages MovedBack(const Pages& pages, const Relocation& r) {
  Pages back;
  for (const auto& [page, bytes] : pages) {
    const uint32_t a = page * kPage;
    if (a >= kDevice && a < kDevice + kDeviceSpan) continue;
    back[page] = bytes;
  }
  for (const Window& w : r.windows)
    for (uint32_t k = 0; k < w.end - w.start; ++k) {
      const uint32_t to = kDevice + w.start + k;
      auto& p = back[to / kPage];
      if (p.empty()) p.assign(kPage, 0);
      p[to % kPage] = ByteOf(pages, kDevice + w.moved + k);
    }
  return back;
}

// The first address two page sets differ at, or 0.
uint32_t FirstDifference(const Pages& a, const Pages& b) {
  static const std::vector<uint8_t> zero(kPage);
  auto ia = a.begin(), ib = b.begin();
  while (ia != a.end() || ib != b.end()) {
    uint32_t page;
    const uint8_t *pa = zero.data(), *pb = zero.data();
    if (ib == b.end() || (ia != a.end() && ia->first < ib->first)) {
      page = ia->first, pa = ia->second.data(), ++ia;
    } else if (ia == a.end() || ib->first < ia->first) {
      page = ib->first, pb = ib->second.data(), ++ib;
    } else {
      page = ia->first, pa = ia->second.data(), pb = ib->second.data(), ++ia, ++ib;
    }
    if (std::memcmp(pa, pb, kPage) != 0)
      for (uint32_t k = 0; k < kPage; ++k)
        if (pa[k] != pb[k]) return page * kPage + k;
  }
  return 0;
}
// The first `max` addresses two page sets differ at, with their bytes.
void PrintDifferences(const Pages& a, const Pages& b, int max) {
  std::set<uint32_t> pages;
  for (const auto& [page, bytes] : a) pages.insert(page);
  for (const auto& [page, bytes] : b) pages.insert(page);
  for (uint32_t page : pages)
    for (uint32_t k = 0; k < kPage && max > 0; ++k) {
      const uint32_t at = page * kPage + k;
      if (ByteOf(a, at) != ByteOf(b, at))
        std::printf("    %08X (device %+d): %02X / %02X\n", at, int(at - kDevice), ByteOf(a, at), ByteOf(b, at)), --max;
    }
}
bool SameRegisters(const PPCContext& a, const PPCContext& b, const Relocation* r) {
  g_mapping = r;
  const bool same = a.r1.u64 == b.r1.u64 && a.r3.u64 == MapBack(b.r3.u64) && a.r4.u64 == MapBack(b.r4.u64) &&
                    a.r5.u64 == MapBack(b.r5.u64);
  g_mapping = nullptr;
  return same;
}

// The device bytes the relocated layout holds in no window (the gaps between windows) stay as they were.
bool GapsKept(const Pages& start, const Pages& after, const Relocation& r) {
  std::vector<uint8_t> in(kDeviceSpan);
  for (const Window& w : r.windows)
    for (uint32_t k = w.moved; k < w.moved + (w.end - w.start) && k < kDeviceSpan; ++k) in[k] = 1;
  for (uint32_t k = 0; k < kDeviceSpan; ++k)
    if (!in[k] && ByteOf(start, kDevice + k) != ByteOf(after, kDevice + k)) return false;
  return true;
}

Pages RelocatedStart(const Pages& start, const Relocation& r) {
  Pages moved = start;
  for (const Window& w : r.windows)
    for (uint32_t k = 0; k < w.end - w.start; ++k) {
      const uint32_t to = kDevice + w.moved + k;
      auto& p = moved[to / kPage];
      if (p.empty()) p.assign(kPage, 0);
      p[to % kPage] = ByteOf(start, kDevice + w.start + k);
    }
  return moved;
}

constexpr int kCalls = 150;

void TestRelocated(const D3dLayout& relocated, const Relocation& r) {
  for (size_t ki = 0; ki < Kinds().size(); ++ki) {
    const Kind& k = Kinds()[ki];
    int taken = 0, failed = 0;
    {
      const Start s = Build(k, 1000003ull * ki + kCalls);  // a first call: the natives' one-time setup
      Run(k, s.pages, s.ctx, D3dLayout{}, nullptr);
    }
    for (int call = 0; call < kCalls; ++call) {
      const Start s = Build(k, 1000003ull * ki + uint64_t(call));
      const Outcome a = Run(k, s.pages, s.ctx, D3dLayout{}, nullptr);
      const Pages moved_start = RelocatedStart(s.pages, r);
      const Outcome b = Run(k, moved_start, MovedContext(s.ctx, r), relocated, &r);
      taken += a.taken;
      const uint32_t diff = FirstDifference(a.pages, MovedBack(b.pages, r));
      const bool same = a.taken == b.taken && diff == 0 && a.calls == b.calls && SameRegisters(a.ctx, b.ctx, &r) &&
                        GapsKept(moved_start, b.pages, r) && a.allocs == 0 && b.allocs == 0;
      if (!same && failed++ < 2) {
        std::printf("  %s call %d: taken %d/%d, first difference %08X (device +%u), calls %zu/%zu same %d, "
                    "registers %d, gaps %d, allocations %lld/%lld\n",
                    k.name, call, a.taken, b.taken, diff, diff >= kDevice ? diff - kDevice : 0, a.calls.size(),
                    b.calls.size(), a.calls == b.calls, SameRegisters(a.ctx, b.ctx, &r), GapsKept(moved_start, b.pages, r),
                    (long long)a.allocs, (long long)b.allocs);
        PrintDifferences(a.pages, MovedBack(b.pages, r), 8);
        for (size_t c = 0; c < std::max(a.calls.size(), b.calls.size()); ++c)
          if (c >= a.calls.size() || c >= b.calls.size() || !(a.calls[c] == b.calls[c])) {
            const Call none{};
            const Call &x = c < a.calls.size() ? a.calls[c] : none, &y = c < b.calls.size() ? b.calls[c] : none;
            std::printf("    call %zu: id %llu/%llu r3 %llX/%llX r4 %llX/%llX r5 %llX/%llX\n", c, (unsigned long long)x.words[0],
                        (unsigned long long)y.words[0], (unsigned long long)x.words[1], (unsigned long long)y.words[1],
                        (unsigned long long)x.words[2], (unsigned long long)y.words[2], (unsigned long long)x.words[3],
                        (unsigned long long)y.words[3]);
            break;
          }
      }
      CHECK(same);
    }
    std::printf("  relocated  %-36s taken %3d of %d\n", k.name, taken, kCalls);
    CHECK(taken > 0);
  }
}

// The fields d3d_draw.h reads or writes (its code, comments left out).
std::string Code(const char* path) {
  std::ifstream in(path);
  std::stringstream text;
  text << in.rdbuf();
  std::string s = text.str(), out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s.compare(i, 2, "//") == 0) {
      while (i < s.size() && s[i] != '\n') ++i;
      out += '\n';
    } else {
      out += s[i];
    }
  }
  return out;
}
// Each field's extent: past the constant offsets the code adds to it (`l.f + 8`, `l.f + 4 * 0x23`), a word.
std::map<std::string, uint32_t> Extents() {
  std::map<std::string, uint32_t> extents;
  static const std::regex added(
      R"(\bl\.([a-z_0-9]+(?:\[\d\])?)\s*\+\s*(?:(0x[0-9A-Fa-f]+|\d+)\s*\*\s*)?(0x[0-9A-Fa-f]+|\d+)\b(?!\s*\*))");
  for (const char* path : {ANY360_D3D_DRAW_H, ANY360_D3D_CASES_H}) {
    const std::string code = Code(path);
    for (std::sregex_iterator it(code.begin(), code.end(), added), end; it != end; ++it) {
      const uint32_t scale = (*it)[2].matched ? uint32_t(std::stoul((*it)[2].str(), nullptr, 0)) : 1u;
      const uint32_t past = scale * uint32_t(std::stoul((*it)[3].str(), nullptr, 0)) + 4;
      uint32_t& e = extents[(*it)[1].str()];
      e = std::max(e, past);
    }
  }
  return extents;
}
// Every constant offset the code adds to a field stays below the next field (a field past it is read by its own
// name), the blocks and the fields in them (registers of a mirror) excepted.
void TestOffsetsInsideFields(const std::map<std::string, uint32_t>& blocks) {
  D3dLayout d{};
  std::set<uint32_t> starts;
  for (const Word& w : Offsets())
    if (Known(w.at(d))) starts.insert(w.at(d) * w.scale);
  int outside = 0;
  for (const auto& [name, past] : Extents()) {
    if (blocks.count(name)) continue;
    for (const Word& w : Offsets()) {
      if (name != w.name || w.scale != 1 || !Known(w.at(d))) continue;
      const uint32_t start = w.at(d), last = start + past - 4;
      bool in_block = false;
      for (const auto& [block, bytes] : blocks)
        for (const Word& b : Offsets())
          if (block == b.name && start >= b.at(d) * b.scale && start < b.at(d) * b.scale + bytes) in_block = true;
      if (in_block) continue;
      const auto next = starts.upper_bound(start);
      if (next != starts.end() && last >= *next) {
        std::printf("  l.%s + %u reaches the field at %u\n", name.c_str(), past - 4, *next);
        ++outside;
      }
    }
  }
  std::printf("  constant offsets past their field: %d\n", outside);
  CHECK(outside == 0);
}
std::set<std::string> FieldsRead(const std::string& code) {
  std::set<std::string> names;
  static const std::regex field(R"((?:^|[^\w.>])l\.([a-z_0-9]+)(\[(\d)\])?)");
  for (std::sregex_iterator it(code.begin(), code.end(), field), end; it != end; ++it) {
    std::string name = (*it)[1];
    if ((*it)[2].matched) {
      names.insert(name + "[" + (*it)[3].str() + "]");
    } else {
      bool array = false;
      for (const Word& w : Offsets())
        if (std::string(w.name).rfind(name + "[", 0) == 0) names.insert(w.name), array = true;
      if (!array) names.insert(name);
    }
  }
  return names;
}

void TestEachFieldNoticed() {
  const std::set<std::string> read = FieldsRead(Code(ANY360_D3D_DRAW_H));
  constexpr int kFieldCalls = 48;
  std::map<std::string, int> noticed;
  for (size_t ki = 0; ki < Kinds().size(); ++ki) {
    const Kind& k = Kinds()[ki];
    for (int call = 0; call < kFieldCalls; ++call) {
      const Start s = Build(k, 7000003ull * ki + uint64_t(call));
      const Outcome a = Run(k, s.pages, s.ctx, D3dLayout{}, nullptr);
      for (const Word& w : Offsets()) {
        if (!read.count(w.name) || noticed[w.name] >= 2) continue;
        D3dLayout one{};
        if (!Known(w.at(one))) continue;
        w.at(one) = (kDeviceSpan - 0x400u) / w.scale;
        const Outcome b = Run(k, s.pages, s.ctx, one, nullptr);
        if (a.taken != b.taken || FirstDifference(a.pages, b.pages) || !(a.calls == b.calls) ||
            !SameRegisters(a.ctx, b.ctx, nullptr))
          ++noticed[w.name];
      }
    }
  }
  int unnoticed = 0;
  for (const std::string& name : read) {
    bool offset = false;
    for (const Word& w : Offsets()) offset |= name == w.name;
    if (!offset) continue;
    D3dLayout l{};
    bool known = true;
    for (const Word& w : Offsets())
      if (name == w.name) known = Known(w.at(l));
    if (!known) continue;
    if (!noticed[name]) std::printf("  field %s: no case notices it moved\n", name.c_str()), ++unnoticed;
  }
  std::printf("  fields read by d3d_draw.h: %zu, noticed when moved: %zu, not: %d\n", read.size(),
              read.size() - size_t(unnoticed), unnoticed);
  CHECK(unnoticed == 0);
}

// The fetch constants' and the wait group's flushes and the shaders' literal constants with a field they read unread:
// declined, no byte written, no register changed; with a field they do not read unread: the same as on the whole
// layout. And with the flag bytes' bits elsewhere: the draws' natives with those bits in their code decline.
bool SameBytes(const Pages& a, const Pages& b) {
  for (const Pages* pages : {&a, &b})
    for (const auto& [page, bytes] : *pages)
      for (uint32_t k = 0; k < kPage; ++k)
        if (ByteOf(a, page * kPage + k) != ByteOf(b, page * kPage + k)) return false;
  return true;
}
// Of the readers, the one at `only`, or all of them (-1); the moved bits with the first.
void TestUnreadDeclined(int only) {
  struct Reader {
    const char* name;
    std::vector<uint32_t D3dLayout::*> fields;
  };
  using L = D3dLayout;
  const Reader readers[] = {
      {"GroupHelper<false, false>", {&L::command_cursor, &L::command_limit, &L::fetch_constants}},
      {"GroupHelper<true, false>", {&L::command_cursor, &L::command_limit, &L::fetch_constants}},
      {"GroupHelper<false, true>",
       {&L::command_cursor, &L::command_limit, &L::command_end, &L::surface_info, &L::clip_planes}},
      {"GroupHelper<true, true>",
       {&L::command_cursor, &L::command_limit, &L::command_end, &L::surface_info, &L::clip_planes}},
      {"ConstantListCase<false>", {&L::command_cursor, &L::command_end, &L::command_limit}}};
  const char* const moved[] = {"StateHelper<false>", "OcclusionHelper<false>", "BeginTiledRecording",
                               "EndTiledRecording",  "BeginTiling (PM4)",      "EndTiling"};
  for (const Reader& r : readers) {
    if (only >= 0 && &r != &readers[only]) continue;
    const auto kind = std::find_if(Kinds().begin(), Kinds().end(), [&](const Kind& k) { return k.name == std::string(r.name); });
    CHECK(kind != Kinds().end());
    if (kind == Kinds().end()) continue;
    int taken = 0;
    for (uint64_t seed = 1; seed <= 32; ++seed) {
      const Start s = Build(*kind, seed);
      const Outcome whole = Run(*kind, s.pages, s.ctx, D3dLayout{}, nullptr);
      taken += whole.taken;
      for (const Word& w : Offsets()) {
        D3dLayout l;
        l.variant = any360::xdk::kD3dVariantFields;
        w.at(l) = any360::xdk::kD3dUnread;
        const bool read = std::any_of(r.fields.begin(), r.fields.end(), [&](uint32_t L::* f) { return l.*f == any360::xdk::kD3dUnread; });
        const Outcome o = Run(*kind, s.pages, s.ctx, l, nullptr);
        CHECK(o.taken == (whole.taken && !read));
        CHECK(!whole.taken || SameBytes(o.pages, o.taken ? whole.pages : s.pages));
        if (read) CHECK(SameRegisters(s.ctx, o.ctx, nullptr));
      }
    }
    CHECK(taken > 8);
  }
  for (const char* name : moved) {
    if (only > 0) break;
    const auto kind = std::find_if(Kinds().begin(), Kinds().end(), [&](const Kind& k) { return k.name == std::string(name); });
    CHECK(kind != Kinds().end());
    if (kind == Kinds().end()) continue;
    int taken = 0;
    for (uint64_t seed = 1; seed <= 32; ++seed) {
      const Start s = Build(*kind, seed);
      taken += Run(*kind, s.pages, s.ctx, D3dLayout{}, nullptr).taken;
      D3dLayout l;
      l.variant = any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantBits | any360::xdk::kD3dVariantBitsMoved;
      l.query_mask = 1, l.no_query_mask = 0x0C;
      const Outcome o = Run(*kind, s.pages, s.ctx, l, nullptr);
      CHECK(!o.taken && SameBytes(o.pages, s.pages) && o.calls.empty());
    }
    CHECK(taken > 0);
  }
}

// A title's layout whose header gives no flag bits (made before D3dLayout held them): its fields kept, the bits unread.
// The predicated-query variant's bit where the layout gives it: at 1 and at 2 the draws are the reference's when it is
// clear and declined when it is set; without a bit, or with it unread, declined. The Begin draws and the others keep to
// the reference's bits.
void TestQueryBit() {
  const auto layout = [](uint32_t mask) {
    D3dLayout l;
    l.variant = any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantBits;
    if (mask != 2) l.variant |= any360::xdk::kD3dVariantBitsMoved;
    l.query_mask = mask;
    return l;
  };
  const char* const draws[] = {"DrawIndexed<false, true>", "DrawIndexed<true, true>", "DrawIndexed<false, true, false>",
                               "DrawIndexed<true, true, false>"};
  const char* const others[] = {"Begin<false, false>", "Begin<false, true>"};
  const auto flags = [](Start& s, uint8_t set, uint8_t clear) {
    const uint32_t at = kDevice + D3dLayout{}.tiling_flags;
    uint8_t& byte = s.pages.at(at / kPage)[at % kPage];
    byte = uint8_t((byte & ~clear) | set);
  };
  const auto declined = [](const Kind& k, const Start& s, const D3dLayout& l) {
    const Outcome o = Run(k, s.pages, s.ctx, l, nullptr);
    return !o.taken && SameBytes(o.pages, s.pages) && o.calls.empty() && SameRegisters(s.ctx, o.ctx, nullptr);
  };
  for (const Kind& k : Kinds()) {
    const auto named = [&](const char* n) { return k.name == std::string(n); };
    const bool draw = std::any_of(std::begin(draws), std::end(draws), named);
    if (!draw && std::none_of(std::begin(others), std::end(others), named)) continue;
    int taken = 0;
    for (uint64_t seed = 1; seed <= 64; ++seed) {
      Start s = Build(k, seed);
      flags(s, 0, 3);
      const Outcome whole = Run(k, s.pages, s.ctx, D3dLayout{}, nullptr);
      taken += whole.taken;
      if (!draw) {
        CHECK(declined(k, s, layout(1)));
        continue;
      }
      for (uint32_t mask : {1u, 2u}) {
        flags(s, 0, 3);
        const Outcome o = Run(k, s.pages, s.ctx, layout(mask), nullptr);
        CHECK(o.taken == whole.taken && SameBytes(o.pages, whole.pages));
        flags(s, uint8_t(mask), 0);
        CHECK(declined(k, s, layout(mask)));
      }
      flags(s, 0, 3);
      for (uint32_t mask : {0u, any360::xdk::kD3dUnread}) CHECK(declined(k, s, layout(mask)));
    }
    CHECK(taken > 8);
  }
  hx::UseD3dLayout(D3dLayout{});
}
void TestLayoutWithoutBits() {
  D3dLayout l;
  l.variant = any360::xdk::kD3dVariantFields;
  l.surfaces += 8;
  hx::TakeD3dLayout(l);
  CHECK(hx::g_d3d_layout.surfaces == l.surfaces && hx::g_d3d_layout.device_bytes == l.device_bytes);
  CHECK(!any360::xdk::D3dReferenceBits(hx::g_d3d_layout) && any360::xdk::D3dReferenceDirty(hx::g_d3d_layout));
  for (const auto bits : any360::xdk::kD3dFlagBits) CHECK(hx::g_d3d_layout.*bits == any360::xdk::kD3dUnread);
  l.variant |= any360::xdk::kD3dVariantBits;
  hx::TakeD3dLayout(l);
  CHECK(!std::memcmp(&hx::g_d3d_layout, &l, sizeof l));
  hx::UseD3dLayout(D3dLayout{});
}

// What SetRenderTarget and SetDepthStencilSurface list as written (xdk_natives.h SurfaceWrites): the reference's bytes on
// its layout, each range where the layout has its field on another, nothing (declined) with one of the fields unread.
void TestSurfaceWrites() {
  namespace ds = any360::host::rexglue::xdk::d3d_state;
  using Ranges = std::vector<any360::xdk::Range>;
  const auto saved = ds::g_surface_viewport;
  ds::g_surface_viewport = [](PPCContext&, uint8_t*) {};
  uint32_t D3dLayout::* const fields[] = {
      &D3dLayout::tile_count,     &D3dLayout::surface_info, &D3dLayout::window_scissor, &D3dLayout::viewport_scale,
      &D3dLayout::sample_control, &D3dLayout::viewport_set, &D3dLayout::scissor_set};
  const uint32_t sizes[] = {0, 4, 8, 24, 4, 28, 16};
  const auto listed = [&](const D3dLayout& l, bool depth, Ranges& w) {
    hx::UseD3dLayout(l);
    Put(kDevice + l.command_cursor, 0x1000), Put(kDevice + l.command_end, 0x3000);
    if (l.tile_count < kDeviceSpan) Put(kDevice + l.tile_count, 3);
    PPCContext ctx{};
    ctx.r3.u64 = kDevice;
    const bool ok = depth ? ds::SetDepthStencilSurface::Writes(ctx, w) : ds::SetRenderTarget::Writes(ctx, w);
    hx::UseD3dLayout(D3dLayout{});
    return ok;
  };
  const auto holds = [](const Ranges& w, uint32_t at, uint32_t size) {
    for (uint32_t a = at; a < at + size; ++a) {
      bool in = false;
      for (const auto& r : w) in |= a - r.at < r.size;
      if (!in) return false;
    }
    return true;
  };
  for (const bool depth : {false, true}) {
    Ranges w;
    CHECK(listed(D3dLayout{}, depth, w));
    for (const auto& [at, size] : {std::pair{10240u, 4u}, {10308u, 8u}, {10376u, 24u}, {10556u, 4u}, {12368u, 44u}})
      CHECK(holds(w, kDevice + at, size));
    for (size_t i = 0; i < std::size(fields); ++i) {
      D3dLayout l;
      l.variant = any360::xdk::kD3dVariantFields;
      l.*fields[i] = 0x7000;
      w.clear();
      CHECK(listed(l, depth, w));
      if (sizes[i]) CHECK(holds(w, kDevice + 0x7000, sizes[i]));
      l.*fields[i] = 0xFFFFFFFFu;
      w.clear();
      CHECK(!listed(l, depth, w));
    }
  }
  ds::g_surface_viewport = saved;
}

// The setters' prepared plans (SetterPlans): ready once the image is initialized; a call before that, or on a layout that
// leaves the setter's field or its dirty group unread, runs the title's own code and writes nothing; a moved group is
// marked where the layout has it.
int g_title_calls = 0;
void TitleCode(PPCContext&, uint8_t*) { ++g_title_calls; }
template <class Kind, class Needs>
void TestPlan(uint32_t D3dLayout::*field, uint32_t group, uint32_t r4) {
  const auto run = [&] {
    std::memset(g_base + kDevice, 0, 0x4000);
    PPCContext ctx{};
    ctx.r3.u64 = kDevice, ctx.r4.u64 = r4, ctx.r5.u64 = 1;
    g_title_calls = 0;
    hx::D3dState<Kind>(ctx, g_base, &TitleCode);
    return std::any_of(g_base + kDevice, g_base + kDevice + 0x4000, [](uint8_t b) { return b != 0; });
  };
  const auto native = [&] { return run() && g_title_calls == 0; };
  const auto title = [&] { return !run() && g_title_calls == 1; };
  CHECK(native());
  hx::g_setter_plan<Needs> = {};
  CHECK(title());
  hx::UseD3dLayout(D3dLayout{});
  CHECK(native());
  D3dLayout l;
  l.variant = any360::xdk::kD3dVariantFields;
  hx::UseD3dLayout(l);
  CHECK(native());
  l.*field = any360::xdk::kD3dUnread;
  hx::UseD3dLayout(l);
  CHECK(title());
  {
    D3dLayout moved;
    moved.variant = any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantDirty;
    moved.dirty_word[group] = 0x3F00, moved.dirty_top[group] = 60;
    hx::UseD3dLayout(moved);
    CHECK(native());
    uint64_t word = 0;
    for (uint32_t i = 0; i < 8; ++i) word = word << 8 | g_base[kDevice + 0x3F00 + i];
    const auto& at = any360::xdk::kD3dDirtyGroups[group];
    CHECK(word != 0 && (word & ~std::rotl(at.Bits(), int(60 - at.top))) == 0);
    D3dLayout unread = moved;
    unread.dirty_word[group] = any360::xdk::kD3dUnread;
    hx::UseD3dLayout(unread);
    CHECK(title());
    unread = moved;
    unread.dirty_top[group] = any360::xdk::kD3dUnread;
    hx::UseD3dLayout(unread);
    CHECK(title());
  }
  hx::UseD3dLayout(D3dLayout{});
}
template <const any360::xdk::D3dField& F>
void TestFieldPlan(uint32_t group, uint32_t r4) {
  TestPlan<hx::d3d_state::Field<F>, any360::xdk::detail::SetterNeeds<F.Dirty(), &D3dLayout::device_bytes, F.field>>(
      F.field, group, r4);
}
void TestPlans() {
  namespace x = any360::xdk;
  namespace ds = hx::d3d_state;
  const auto mode = hx::g_mode;
  hx::g_mode = hx::Mode::kNative;
  TestPlan<ds::SetIndices, x::D3dIndicesNeeds>(&D3dLayout::index_buffer, 2, 0x1234);
  TestPlan<ds::CullMode, x::D3dCullModeNeeds>(&D3dLayout::mode_control, 0, 2);
  TestPlan<ds::ZWriteEnable, x::D3dZWriteEnableNeeds>(&D3dLayout::depth_control, 0, 1);
  TestPlan<ds::BlendEnable, x::D3dBlendNeeds>(&D3dLayout::blend_control, 0, 1);
  TestFieldPlan<x::d3d_fields::kPrimitiveResetIndex>(3, 0xFFFF);
  TestFieldPlan<x::d3d_fields::kFillMode>(0, 5);
  TestFieldPlan<x::d3d_fields::kHiZControlByte1>(0, 7);
  TestFieldPlan<x::d3d_fields::kBorderColor>(x::kD3dStageGroup, 3);
  hx::g_mode = mode;
}

// No numeric device offset left.
void TestNoNumericOffsets() {
  // The cases read the layout through LayoutOf, which notes the fields the title lacks: g_d3d_layout appears there and
  // as the layout SegmentEnd is given, nowhere else.
  const std::string cases_code = Code(ANY360_D3D_CASES_H);
  int uses = 0;
  for (size_t at = cases_code.find("g_d3d_layout"); at != std::string::npos; at = cases_code.find("g_d3d_layout", at + 1)) ++uses;
  CHECK(uses == 2);
  static const std::regex patterns[] = {
      std::regex(R"(\b(?:d|device|s\.device)\s*\+\s*\d+\b)"),
      std::regex(R"(\bd\[\d+\])"),
      std::regex(R"(\b(?:memset|memcpy|memcmp)\(\s*(?:d|device)\s*,)"),
      std::regex(R"(\{\s*\d{3,}u?\s*(?:,\s*\d{3,}u?\s*)+\})"),
      std::regex(R"(IsPlainMemory\(device,\s*\d+\))"),
  };
  for (const char* path : {ANY360_D3D_DRAW_H, ANY360_D3D_CASES_H}) {
    const std::string code = Code(path);
    std::istringstream lines(code);
    std::string line;
    int number = 0, found = 0;
    while (std::getline(lines, line)) {
      ++number;
      for (const std::regex& p : patterns)
        if (std::regex_search(line, p)) {
          if (found++ < 10) std::printf("  %s:%d: %s\n", path, number, line.c_str());
          break;
        }
    }
    CHECK(found == 0);
  }
}

}  // namespace

// Run: host_d3d_layout_tests [unread <reader, 0 to 4> | rest]; without an argument, every case.
int main(int argc, char** argv) {
  const std::string part = argc > 1 ? argv[1] : "";
  const bool unread = part == "unread" && argc > 2;
  if (!part.empty() && !unread && part != "rest") return 2;
  ReserveGuest();
  g_calls.reserve(1u << 14);
  hx::g_memory.base = g_base;
  hx::g_memory.physical_offset = 0;
  cases::g_selftest_memory = hx::g_memory;
  SetRuntime();
  any360::sys::Graphics().SetBackend(&g_backend);
  if (unread) {
    TestUnreadDeclined(std::atoi(argv[2]));
    any360::sys::Graphics().SetBackend(nullptr);
    std::printf("host_d3d_layout_tests: %ld checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
  }
  TestNoNumericOffsets();
  TestWordsListed();
  TestSurfaceWrites();
  TestPlans();
  if (part.empty()) TestUnreadDeclined(-1);
  TestQueryBit();
  TestLayoutWithoutBits();
  D3dLayout relocated;
  // Blocks the code walks by an index, each moved whole: the register mirrors (a packed copy of a register range, the
  // named registers in them) and the aligned uploads' sources (64 groups, one a dirty bit: 6 dwords for the fetch
  // constants, 4 for the wait group's); the vertex fetches' state, read at a patch's offsets (under 200).
  const D3dLayout d{};
  const std::map<std::string, uint32_t> blocks = {
      {"surface_info", d.mirror_2100 - d.surface_info}, {"mirror_2100", d.mirror_2180 - d.mirror_2100},
      {"mirror_2180", d.mirror_2280 - d.mirror_2180},   {"mirror_2280", d.mirror_2300 - d.mirror_2280},
      {"mirror_2300", d.poly_offset + 16 - d.mirror_2300}, {"fetch_constants", 64 * 24},
      {"clip_planes", 64 * 16}, {"stream_stride", 200}};
  TestOffsetsInsideFields(blocks);
  const Relocation r = Relocate(D3dLayout{}, relocated, blocks);
  std::printf("  relocation: %zu windows\n", r.windows.size());
  g_device_used = r.windows.back().end & ~3u;
  TestRelocated(relocated, r);
  TestEachFieldNoticed();
  any360::sys::Graphics().SetBackend(nullptr);
  std::printf("host_d3d_layout_tests: %ld checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
