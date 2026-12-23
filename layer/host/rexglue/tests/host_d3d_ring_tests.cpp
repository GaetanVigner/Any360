// The command buffer's segment and ring natives on a title's layout (d3d_draw.h: SegmentEnd, SegmentSubmit,
// SegmentClose, RingSubmit; docs/D3D.md D6 and D7). On Crackdown's layout each must leave what D6's version left when
// its offsets were written into the code (kept below as it was); on The Simpsons Game's, what its runtime's own
// functions leave (their models below, read line by line from sub_82457210, sub_824572F8, sub_82457B40 and
// sub_82456E68); the kick, BlockOnFence and BlockUntilIdle against sub_82457CC8, sub_824574B8 and sub_82458080; the
// resource lock and unlock against sub_82441238, sub_82441470, sub_824418A0 and sub_824419A0. Random devices, cursors, flags, callbacks and pending counts; the runtime's callees are stand-ins that
// log their arguments; the command processor a stand-in that logs the buffers handed to it. A declined call must leave
// memory as it was.
// Run: host_d3d_ring_tests
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "any360/host/d3d_draw.h"
#include "any360/host/xdk_natives.h"
#include "any360/sys/graphics.h"
#include "any360/xdk/d3d_reference.h"
#include "any360/xdk/ppc_model.h"
#include "rex/cvar.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>  // last: it defines Yield()

#if defined(ANY360_QUERY_KICKS_MODELS)
// Crackdown's recompiled GetData, kick and segment close, modelled at build time by tools/ppc_model.py where its
// generated code is: query_get_data (its kick an external call), query_kicks the kick with its segment's close, and
// query_kicks_bound the kick with that close left to its binding.
namespace {
void KicksExternal(any360::xdk::ppc_model::Ctx& ctx, uint32_t address);
}
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) KicksExternal(ctx, address)
#include "query_get_data.h"
#include "query_kicks.h"
#include "query_kicks_bound.h"
#endif

REXCVAR_DECLARE(bool, any360_d3d_check_tile_lists);

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    ++g_checks;                                                   \
    if (!(condition)) {                                           \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

namespace draw = any360::host::rexglue::d3d_draw;
namespace hx = any360::host::rexglue::xdk;
using any360::xdk::D3dLayout;
using draw::detail::At32;
using draw::detail::GpuAddress;
using draw::detail::Set32;

constexpr uint32_t kDevice = 0x00400000u, kScratch = 0x00500000u, kBuffer = 0x00600000u, kStack = 0x00780000u;
constexpr uint32_t kRegion = 0x00400000u, kRegionBytes = 0x00400000u;
// Crackdown's global that makes its kick wait (sub_826BB408), at the address its recompiled code reads.
constexpr uint32_t kCrackdownWaitSwitch = 0x82DE4F44u;
// The guest's address space, with 16 MB of it and the page of that global committed.
struct Arena {
  uint8_t* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_NOACCESS));
  Arena() {
    if (!base || !VirtualAlloc(base, 16u << 20, MEM_COMMIT, PAGE_READWRITE) ||
        !VirtualAlloc(base + (kCrackdownWaitSwitch & ~4095u), 4096, MEM_COMMIT, PAGE_READWRITE)) {
      std::printf("host_d3d_ring_tests: no memory for the guest's address space\n");
      std::exit(2);
    }
  }
  uint8_t* data() const { return base; }
  uint8_t* begin() const { return base; }
} g_arena;
uint8_t* Host(uint32_t a) { return g_arena.data() + a; }
uint32_t Get(uint32_t a) { return At32(Host(a)); }
void Put(uint32_t a, uint32_t v) { Set32(Host(a), v); }

std::vector<std::array<uint64_t, 8>> g_log;
void SegmentSubmitStandIn(PPCContext& c, uint8_t*) {
  g_log.push_back({1, c.r1.u64, c.r3.u64, c.r4.u64, c.r5.u64, c.r6.u64, c.r7.u64, c.r8.u64});
  c.r3.u64 = c.r4.u32 + 0x40;
}
void SegmentRoomStandIn(PPCContext& c, uint8_t*) {
  g_log.push_back({2, c.r1.u64, c.r3.u64, c.r4.u64, 0, 0, 0, 0});
  c.r3.u64 = 0x1234;
}
void RingSubmitStandIn(PPCContext& c, uint8_t*) {
  g_log.push_back({3, c.r1.u64, c.r3.u64, c.r4.u64, c.r5.u64, Get(c.r4.u32), Get(c.r4.u32 + 4), 0});
}

struct Backend : any360::sys::GpuBackend {
  void InitializeRingBuffer(any360::sys::Guest, uint32_t, uint32_t) override {}
  void EnableReadPointerWriteBack(any360::sys::Guest, uint32_t, uint32_t) override {}
  bool SubmitIndirect(uint32_t position, uint32_t address, uint32_t dwords) override {
    g_log.push_back({4, position, address, dwords, 0, 0, 0, 0});
    return take;
  }
  bool take = true;
};
Backend g_backend;

// D6's versions, as they were with Crackdown's offsets in the code.
namespace d6 {
using namespace draw;
using namespace draw::detail;
inline bool RingSubmit(PPCContext& ctx, const any360::xdk::Memory& m) {
  const uint32_t device = ctx.r3.u32, segment = ctx.r4.u32, entry = ctx.r1.u32;
  if (!DirectSubmit() || !any360::xdk::IsPlainMemory(device, 21300) || !any360::xdk::IsPlainMemory(segment, 8) ||
      !any360::xdk::IsPlainMemory(entry - 1024, 1024))
    return false;
  uint8_t* d = m.Host(device);
  if ((d[10813] & 4) || At32(d + 21156) || At32(d + 21296)) return false;
  const uint32_t dwords = At32(m.Host(segment)), address = At32(m.Host(segment + 4));
  return any360::host::rexglue::SubmitIndirect(At32(d + 10824), address, dwords);
}
inline bool SegmentEnd(PPCContext& ctx, const any360::xdk::Memory& m) {
  const uint32_t device = ctx.r3.u32, at = ctx.r4.u32;
  if (!any360::xdk::IsPlainMemory(device, 21300) || !any360::xdk::IsPlainMemory(at, 40) ||
      any360::xdk::detail::Overlap(at, 40, device, 21300))
    return false;
  uint8_t* d = m.Host(device);
  const uint32_t scratch = At32(d + 10768);
  const bool direct = !At32(d + 21156) && (d[10813] & 4);
  if (direct && (!any360::xdk::IsPlainMemory(scratch, 8) || any360::xdk::detail::Overlap(scratch, 8, device, 21300)))
    return false;
  const uint32_t word = At32(d + 14544), cursor = At32(d + 48), counter = At32(d + 10780);
  const uint32_t end = (word & 3) | cursor;
  Set32(d + 12956, word), Set32(d + 12952, cursor);
  uint32_t w[10];
  const uint32_t n = SegmentEndWords(w, scratch, end, counter);
  std::memcpy(m.Host(at), w, 4 * size_t(n));
  if (direct) Set32(m.Host(scratch), counter), Set32(m.Host(scratch + 4), end);
  Set32(d + 10780, counter + 2);
  ctx.r3.u64 = at + 4 * n;
  return true;
}
inline bool SegmentSubmit(PPCContext& ctx, uint8_t* base, const any360::xdk::Memory& m) {
  const Runtime& rt = g_runtime;
  const uint32_t device = ctx.r3.u32, end = ctx.r4.u32, entry = ctx.r1.u32;
  if (!rt.ring_submit || !any360::xdk::IsPlainMemory(device, 21300) || !any360::xdk::IsPlainMemory(entry - 1024, 1024))
    return false;
  uint8_t* d = m.Host(device);
  if (At32(d + 10872)) return false;
  Set32(d + 10872, ctx.r7.u32);
  const uint32_t segment = entry - 96;
  Set32(m.Host(segment), ctx.r6.u32), Set32(m.Host(segment + 4), ctx.r5.u32);
  ctx.r1.u64 = entry - 176;
  Call(ctx, base, rt.ring_submit, device, segment, 1);
  ctx.r1.u64 = entry;
  ctx.r3.u64 = end;
  return true;
}
inline bool SegmentClose(PPCContext& ctx, uint8_t* base, const any360::xdk::Memory& m) {
  const Runtime& rt = g_runtime;
  const uint32_t device = ctx.r3.u32, entry = ctx.r1.u32;
  if (!rt.segment_submit || !rt.segment_room || !any360::xdk::IsPlainMemory(device, 21300) ||
      !any360::xdk::IsPlainMemory(entry - 1024, 1024))
    return false;
  uint8_t* d = m.Host(device);
  uint32_t cursor = At32(d + 48) + 4;
  if (!(d[10813] & 0x40)) {
    if ((d[10812] & 0x80) || At32(d + 12944)) return false;
    const uint32_t start = At32(d + 14552);
    ctx.r3.u64 = device, ctx.r4.u64 = cursor;
    if (!d6::SegmentEnd(ctx, m)) {
      ctx.r3.u64 = device;
      return false;
    }
    const uint32_t end = ctx.r3.u32;
    ctx.r1.u64 = entry - 128;
    ctx.r7.u64 = 0, ctx.r8.u64 = device + 13000;
    cursor = uint32_t(Call(ctx, base, rt.segment_submit, device, end, GpuAddress(start, 0x1FFFFFFFu),
                           uint32_t(int32_t(end - start) >> 2)));
    ctx.r1.u64 = entry;
  }
  const uint32_t next = (cursor + 31) & ~31u;
  if (next > At32(d + 56)) {
    Set32(d + 48, cursor - 4);
    ctx.r1.u64 = entry - 128;
    Call(ctx, base, rt.segment_room, device, 0);
    ctx.r1.u64 = entry;
    return true;
  }
  Set32(d + 14552, next), Set32(d + 48, next - 4);
  if (At32(d + 21156))
    if (const uint32_t mark = At32(d + 14540)) Set32(d + 14540, (mark + 4095) & ~4095u);
  ctx.r3.u64 = cursor;
  return true;
}
}  // namespace d6

// The Simpsons Game's functions, line by line (PM4: the runtime writes no records).
namespace simpsons {
uint32_t Phys(uint32_t a) { return ((((a >> 20) & 0xFFF) + 512) & 0x1000) + (a & 0x1FFFFFFF); }
// sub_82457210: r3 device, r4 the words' place -> r3.
uint32_t SegmentEnd(uint32_t r11, uint32_t r4) {
  uint32_t r10 = r4 - 4;
  const uint32_t r8 = Get(r11 + 14896), r7 = Get(r11 + 48), r6 = Get(r11 + 10908);
  const uint32_t r5 = (r8 & 3) | r7, r9 = Get(r11 + 10896);
  Put(r11 + 13228, r8), Put(r11 + 13224, r7);
  for (uint32_t w : {0xC0003B00u, 0x7FFFu, 0xC0025800u, 3u, Phys(r9 + 4) | 2, r5, 0xC0025800u, 3u, Phys(r9) | 2, r6})
    r10 += 4, Put(r10, w);
  if (Get(r11 + 21508) == 0 && (Host(r11 + 10941)[0] & 2)) Put(Get(r11 + 10896), r6), Put(Get(r11 + 10896) + 4, r5);
  Put(r11 + 10908, r6 + 2);
  return r10 + 4;
}
// sub_824572F8 with nothing pending (+11000 zero): its frame's segment to AddCallsToPrimaryBuffer -> r3 the end.
uint32_t KickOff(PPCContext& c, uint8_t* base) {
  const uint32_t entry = c.r1.u32, device = c.r3.u32, end = c.r4.u32, address = c.r5.u32, dwords = c.r6.u32;
  const uint32_t frame = entry - 176;
  Put(frame + 84, address);
  Put(device + 11000, Get(device + 11000) + c.r7.u32);
  Put(frame + 80, (dwords & 0x00FFFFFFu) | 0x81000000u);
  c.r1.u64 = frame;
  draw::detail::Call(c, base, draw::g_runtime.ring_submit, device, frame + 80, 1);
  c.r1.u64 = entry;
  return end;
}
// sub_82457B40 when neither recording (+10940 bit 7) nor tiled (+13216): r3 device.
void SegmentClose(PPCContext& c, uint8_t* base) {
  const uint32_t r31 = c.r3.u32, entry = c.r1.u32, r30 = Get(r31 + 14904);
  uint32_t r28 = Get(r31 + 48) + 4;
  if (!(Host(r31 + 10941)[0] & 0x20)) {
    const uint32_t r4 = SegmentEnd(r31, r28);
    c.r1.u64 = entry - 128;
    c.r7.u64 = 0, c.r8.u64 = r31 + 13352;
    r28 = uint32_t(draw::detail::Call(c, base, draw::g_runtime.segment_submit, r31, r4, Phys(r30),
                                      uint32_t(int32_t(r4 - r30) >> 2)));
    c.r1.u64 = entry;
  }
  const uint32_t r9 = (r28 + 31) & 0xFFFFFFE0u;
  if (r9 > Get(r31 + 56)) {
    Put(r31 + 48, r28 - 4);
    c.r1.u64 = entry - 128;
    draw::detail::Call(c, base, draw::g_runtime.segment_room, r31, 0);
    c.r1.u64 = entry;
    return;
  }
  Put(r31 + 14904, r9), Put(r31 + 48, r9 - 4);
}
}  // namespace simpsons

D3dLayout SimpsonsLayout() {
  D3dLayout l;
  l.query_flags = 10941, l.tiling_flags = 10940, l.gpu_done_frame = 10896, l.segment_counter = 10908;
  l.segment_start = 14904, l.segment_word = 14896, l.segment_saved = 13224, l.tiled_recording = 13216;
  l.pending_segments = 11000, l.segment_chain = 13352, l.ring_write = 10952, l.capture_interface = 21508;
  l.ring_callback = 21648, l.segment_top = 14892, l.direct_scratch_mask = 2, l.no_segment_mask = 0x20;
  l.top_round_mask = 0, l.segment_tag_mask = 0x81000000u, l.owner_thread = 10888, l.pending_range = 11816;
  return l;
}

void RandomDevice(const D3dLayout& l, std::mt19937_64& rng) {
  for (uint32_t a = kDevice; a < kDevice + 0x6000; a += 8) {
    const uint64_t v = rng();
    std::memcpy(Host(a), &v, 8);
  }
  Put(kDevice + l.gpu_done_frame, kScratch + 8 * uint32_t(rng() % 64));
  Put(kDevice + l.capture_interface, rng() % 3 == 0 ? uint32_t(rng()) : 0);
  Put(kDevice + l.ring_callback, rng() % 3 == 0 ? uint32_t(rng()) : 0);
  Host(kDevice + l.query_flags)[0] = uint8_t(rng());
  Host(kDevice + l.tiling_flags)[0] = uint8_t(rng() % 4 ? rng() & 0x7F : rng());
  Put(kDevice + l.tiled_recording, rng() % 4 == 0 ? uint32_t(rng()) : 0);
  Put(kDevice + l.pending_segments, rng() % 3 == 0 ? uint32_t(rng()) : 0);
  const uint32_t cursor = kBuffer + 0x1000 + 4 * uint32_t(rng() % 0x4000);
  Put(kDevice + l.command_cursor, cursor);
  Put(kDevice + l.command_end, rng() % 4 == 0 ? cursor - 4 * uint32_t(rng() % 64) : cursor + 4 * uint32_t(rng() % 0x400));
  Put(kDevice + l.segment_start, cursor - 4 * uint32_t(rng() % 0x400));
  Put(kDevice + l.segment_top, rng() % 2 ? uint32_t(rng()) : 0);
}

std::vector<uint8_t> Snapshot() { return {g_arena.begin() + kRegion, g_arena.begin() + kRegion + kRegionBytes}; }
void Restore(const std::vector<uint8_t>& s) { std::memcpy(Host(kRegion), s.data(), s.size()); }

struct Outcome {
  bool taken;
  uint64_t r1, r3;
  std::vector<uint8_t> memory;
  std::vector<std::array<uint64_t, 8>> log;
};
template <class F>
Outcome Run(const std::vector<uint8_t>& before, const PPCContext& entry, F f) {
  Restore(before);
  g_log.clear();
  PPCContext c = entry;
  Outcome o;
  o.taken = f(c);
  o.r1 = c.r1.u64, o.r3 = c.r3.u64, o.memory = Snapshot(), o.log = g_log;
  return o;
}

void TestSegments(const D3dLayout& l, bool crackdown, uint64_t seed) {
  const any360::xdk::Memory& m = hx::g_memory;
  const uint32_t extent = any360::xdk::D3dRingExtent(l);
  CHECK(extent == (crackdown ? 21300u : 21652u));
  std::mt19937_64 rng(seed);
  int taken[4] = {}, declined[4] = {};
  for (int round = 0; round < 6000; ++round) {
    RandomDevice(l, rng);
    const std::vector<uint8_t> before = Snapshot();
    PPCContext entry{};
    entry.r1.u64 = kStack;
    entry.r3.u64 = kDevice;
    const int which = round % 4;
    if (which == 0) entry.r4.u64 = rng() % 8 ? kBuffer + 4 * uint32_t(rng() % 0x8000) : kDevice + 4 * uint32_t(rng() % 0x1000);
    if (which == 2) {
      entry.r4.u64 = uint32_t(rng()), entry.r5.u64 = uint32_t(rng()), entry.r6.u64 = uint32_t(rng() % 3 ? rng() % 0x10000 : rng());
      entry.r7.u64 = uint32_t(rng() % 4), entry.r8.u64 = kDevice + l.segment_chain;
    }
    if (which == 3) {
      const uint32_t segment = kScratch + 0x1000 + 8 * uint32_t(rng() % 16);
      Put(segment, uint32_t(rng() % 3 ? rng() % 0x10000 : rng())), Put(segment + 4, uint32_t(rng()));
      entry.r4.u64 = segment, entry.r5.u64 = rng() % 6 ? 1 : rng() % 4;
      g_backend.take = rng() % 5 != 0;
    }
    const auto native = [&](PPCContext& c) {
      switch (which) {
        case 0: return draw::SegmentEnd(c, m, l, extent);
        case 1: return draw::SegmentClose(c, g_arena.data(), m, l, extent);
        case 2: return draw::SegmentSubmit(c, g_arena.data(), m, l, extent);
        default: return draw::RingSubmit(c, m, l, extent);
      }
    };
    const Outcome a = Run(before, entry, native);
    (a.taken ? taken : declined)[which]++;
    if (!a.taken) {
      CHECK(a.memory == before);
      if (which != 3) CHECK(a.log.empty());
    }
    if (crackdown) {
      const Outcome b = Run(before, entry, [&](PPCContext& c) {
        switch (which) {
          case 0: return d6::SegmentEnd(c, m);
          case 1: return d6::SegmentClose(c, g_arena.data(), m);
          case 2: return d6::SegmentSubmit(c, g_arena.data(), m);
          default: return d6::RingSubmit(c, m);
        }
      });
      if (which == 3 && entry.r5.u32 != 1) {
        CHECK(!a.taken && a.log.empty());
        continue;
      }
      CHECK(a.taken == b.taken);
      CHECK(a.memory == b.memory);
      CHECK(a.log == b.log);
      CHECK(a.r1 == b.r1);
      if (a.taken) CHECK(a.r3 == b.r3);
      continue;
    }
    {
      const uint8_t flags = before[kDevice - kRegion + l.query_flags];
      const auto word = [&](uint32_t offset) {
        uint32_t v;
        std::memcpy(&v, &before[kDevice - kRegion + offset], 4);
        return v;
      };
      const bool open = !(flags & 0x20);
      const bool expected =
          which == 0   ? !(entry.r4.u32 >= kDevice && entry.r4.u32 < kDevice + 0x4000)
          : which == 1 ? !open || (!(before[kDevice - kRegion + l.tiling_flags] & 0x80) && !word(l.tiled_recording))
          : which == 2 ? !word(l.pending_segments)
                       : entry.r5.u32 == 1 && !(flags & 2) && !word(l.capture_interface) && !word(l.ring_callback) &&
                             g_backend.take;
      CHECK(a.taken == expected);
    }
    if (!a.taken) continue;
    const Outcome b = Run(before, entry, [&](PPCContext& c) {
      switch (which) {
        case 0: c.r3.u64 = simpsons::SegmentEnd(c.r3.u32, c.r4.u32); return true;
        case 1: simpsons::SegmentClose(c, g_arena.data()); return true;
        case 2: c.r3.u64 = simpsons::KickOff(c, g_arena.data()); return true;
        default: {
          const uint32_t d = c.r3.u32, s = c.r4.u32;
          g_log.push_back({4, Get(d + 10952), Get(s + 4), Get(s) & 0x00FFFFFFu, 0, 0, 0, 0});
          return true;
        }
      }
    });
    CHECK(a.memory == b.memory);
    CHECK(a.log == b.log);
    CHECK(a.r1 == b.r1);
    if (which != 1) CHECK(a.r3 == b.r3);
  }
  for (int w = 0; w < 4; ++w) {
    static const char* const kNames[] = {"SegmentEnd", "SegmentClose", "SegmentSubmit", "RingSubmit"};
    std::printf("  %s %-14s taken %4d declined %4d\n", crackdown ? "crackdown" : "simpsons ", kNames[w], taken[w],
                declined[w]);
    CHECK(taken[w] > 200 && declined[w] > 50);
  }
}

// The occlusion-predicated replay's bin mask: where the tile ops write each tile's mask (big-endian, two words after
// the cursor the +12960 list keeps) is SET_BIN_MASK_LO's value, in records as in PM4.
void TestOcclusionBinMask() {
  for (const bool records : {true, false}) {
    std::memset(Host(0x2000), 0, 0x100);
    draw::detail::Out out{hx::g_memory, 0x2000, records};
    out.Bins(3, 5);
    const uint32_t start = out.cursor;
    draw::detail::OcclusionBinMask(out);
    CHECK(out.cursor == start + 8);
    out.Bins(0, 0x80000000u);
    CHECK(At32(Host(start + 4)) == 0xC0006000u && At32(Host(start + 8)) == ~0u);
    Set32(Host(start + 8), 0x8000000Fu);
    CHECK(At32(Host(start + 4)) == 0xC0006000u && At32(Host(start + 8)) == 0x8000000Fu);
    CHECK(At32(Host(start + 12)) == (records ? any360::xdk::record::Header(any360::xdk::record::kBinsWords)
                                                    : 0xC0006000u));
  }
}

// The tile list check: a list walked as the tile ops walk it, whole at its end, then broken (a block's next word
// overwritten with a raw physical address), seen at the next interrupt; the fault report's notes show both.
void TestTileListCheck() {
  REXCVAR_SET(any360_d3d_check_tile_lists, true);
  const any360::xdk::Memory m{g_arena.data() - 0xD0000000u, 0};
  const uint32_t device = 0xD0100000u, list = 0xB0200000u, head = 0xD0200000u, second = 0xD0300000u;
  std::memset(m.Host(device), 0, 13000);
  Set32(m.Host(device + 12960), list);
  Set32(m.Host(head), head + 36), Set32(m.Host(head + 36), second);
  Set32(m.Host(second), second + 4), Set32(m.Host(second + 4), 0xC0000000u);
  draw::CheckTileList(m, device);
  std::vector<std::string> notes = draw::TileListNotes();
  CHECK(notes.size() == 2 && notes[0].find("head D0200000") != std::string::npos &&
        notes[0].find("[D0200000 end D0200024 next D0300000] [D0300000 end D0300004 next C0000000]") != std::string::npos);
  Set32(m.Host(head + 36), 0x17415240u);
  draw::CheckTileListAgain("a test");
  notes = draw::TileListNotes();
  CHECK(notes.size() == 2 && notes[1].find("[D0200000 end D0200024 next 17415240]") != std::string::npos);
  REXCVAR_SET(any360_d3d_check_tile_lists, false);
}

// A segment's end words and ChainSegment's header and op 0x82 (12 bytes) within the 60 bytes the runtime keeps past
// the segment's limit, records on or off: run J on the N100 had 52 + 12 put the op over the next tile list block.
void TestSegmentEndFitsReserve() {
  uint32_t w[16] = {};
  const uint32_t n = draw::detail::SegmentEndWords(w, 0x1000, 0x2000, 7);
  CHECK(n == 10 && 4 * n + 12 <= 60);
  CHECK(std::byteswap(w[0]) == 0xC0003B00u && std::byteswap(w[9]) == 7u && w[10] == 0);
}

// Room before a native writer's words. As PM4 the runtime's test (+56); as records kRecordsRoom bytes before the limit
// (+52). The two segments make-room opens toward the command buffer's end (the last one's limit B7AA0040, the swap's 4
// bytes past it on Windows) are shorter than that, so room is made again until one starts at the command buffer's start.
// When every segment stays shorter (the swap 32 bytes past a mid-buffer limit on Windows), the writer takes the PM4 form.
uint32_t g_room_calls = 0;
bool g_room_short = false;
void FakeMakeRoom(PPCContext& ctx, uint8_t* base) {
  uint8_t* d = base + ctx.r3.u32;
  if (g_room_short) {
    const uint32_t cursor = 0xD79CB800u + 0x200 * g_room_calls++;
    Set32(d + 48, cursor), Set32(d + 52, cursor + 0x1C0), Set32(d + 56, cursor + 0x1C0 - 160);
    ctx.r3.u64 = cursor;
    return;
  }
  static constexpr uint32_t kCursors[3] = {0xD7A9FE80u, 0xD7A9FFE0u, 0xD73A0080u};
  static constexpr uint32_t kLimits[3] = {0xD7A9FFC0u, 0xD7AA0040u, 0xD73B0000u};
  const uint32_t at = std::min<uint32_t>(g_room_calls++, 2);
  const uint32_t cursor = kCursors[at], limit = kLimits[at];
  Set32(d + 48, cursor), Set32(d + 52, limit), Set32(d + 56, limit - 160);
  ctx.r3.u64 = cursor;
}
void TestRoomAtCommandBufferEnd() {
  const any360::xdk::Memory m{g_arena.data() - 0xD0000000u, 0};
  const uint32_t device = 0xD0100000u;
  uint8_t* d = m.Host(device);
  std::memset(d, 0, 64);
  Set32(d + 48, 0xD7A9FE00u), Set32(d + 52, 0xD7A9FF00u), Set32(d + 56, 0xD7A9FF00u - 160);
  CHECK(draw::detail::RoomLimit(d, false) == 0xD7A9FF00u - 160);
  CHECK(draw::detail::RoomLimit(d, true) == 0xD7A9FF00u - draw::detail::kRecordsRoom);
  PPCContext ctx{};
  g_room_calls = 0;
  CHECK(draw::detail::MakeRoom(ctx, m.base, d, device, false, &FakeMakeRoom, 0xD7A9FE00u) == 0xD7A9FE00u && g_room_calls == 0);
  const uint32_t cursor = draw::detail::MakeRoom(ctx, m.base, d, device, true, &FakeMakeRoom, 0xD7A9FE00u);
  CHECK(g_room_calls == 3 && cursor == 0xD73A0080u);
  CHECK(uint64_t(cursor) + draw::detail::kRecordsRoom <= At32(d + 52));
  g_room_calls = 0;
  Set32(d + 52, 0xD7AA0040u), Set32(d + 56, 0xD7AA0040u - 160);
  CHECK(draw::detail::MakeRoom(ctx, m.base, d, device, false, &FakeMakeRoom, 0xD7AA0040u - 100) == 0xD7A9FE80u &&
        g_room_calls == 1);
  g_room_calls = 0, g_room_short = true;
  bool records = true;
  const uint32_t pm4 = draw::detail::MakeRoomAs(ctx, m.base, d, device, records, &FakeMakeRoom, 0xD7AA0040u - 100);
  CHECK(!records && g_room_calls == draw::detail::kRoomTries && pm4 <= At32(d + 56));
  g_room_calls = 0, records = true;
  Set32(d + 48, 0xD7A9FE00u), Set32(d + 52, 0xD7AA0040u), Set32(d + 56, 0xD7AA0040u - 160);
  CHECK(draw::detail::MakeRoomAs(ctx, m.base, d, device, records, &FakeMakeRoom, 0xD7A9FE00u) == 0xD7A9FE00u &&
        records && g_room_calls == 0);
  g_room_short = false;
}

void TestUnknownFields() {
  const any360::xdk::Memory& m = hx::g_memory;
  for (int field = 0; field < 3; ++field) {
    D3dLayout l = SimpsonsLayout();
    (field == 0 ? l.ring_write : field == 1 ? l.direct_scratch_mask : l.segment_tag_mask) = 0xFFFFFFFFu;
    const uint32_t extent = any360::xdk::D3dRingExtent(l);
    CHECK(extent == 0);
    std::mt19937_64 rng(field);
    RandomDevice(SimpsonsLayout(), rng);
    const std::vector<uint8_t> before = Snapshot();
    PPCContext c{};
    c.r1.u64 = kStack, c.r3.u64 = kDevice, c.r4.u64 = kBuffer, c.r5.u64 = 1;
    g_log.clear();
    CHECK(!draw::SegmentEnd(c, m, l, extent));
    CHECK(!draw::SegmentClose(c, g_arena.data(), m, l, extent));
    CHECK(!draw::SegmentSubmit(c, g_arena.data(), m, l, extent));
    CHECK(!draw::RingSubmit(c, m, l, extent));
    CHECK(Snapshot() == before && g_log.empty());
  }
}

// The kick, BlockOnFence and BlockUntilIdle (d3d_draw.h) against The Simpsons Game's sub_82457CC8, sub_824574B8 and
// sub_82458080, read line by line. The runtime's callees are stand-ins that log their arguments and r1; the GPU's
// done counter moves on in the wait's step and the kick as the test draws it.
constexpr uint32_t kSwitch = 0x00700000u, kDone = kScratch + 0x800;
std::mt19937_64 g_wait_rng;
uint32_t g_pending_dwords = 0, g_pending_address = 0, g_allocated = 0, g_room = 0, g_close_cursor = 0;
int g_steps = 0;
void Log(uint64_t kind, const PPCContext& c) {
  g_log.push_back({kind, c.r1.u64, c.r3.u64, c.r4.u64, c.r5.u64, c.r6.u64, c.r7.u64, c.r8.u64});
}
void PendingSegmentStandIn(PPCContext& c, uint8_t*) {
  Log(10, c);
  Put(c.r4.u32, g_pending_address), Put(c.r5.u32, g_pending_dwords);
}
void AllocateStandIn(PPCContext& c, uint8_t*) {
  Log(11, c);
  c.r3.u64 = g_allocated;
}
void SegmentCloseStandIn(PPCContext& c, uint8_t*) {
  Log(12, c);
  Put(c.r3.u32 + 48, g_close_cursor);
  c.r3.u64 = 0x5555;
}
void BlockOnFenceStandIn(PPCContext& c, uint8_t*) {
  Log(13, c);
  Put(c.r3.u32 + 11000, 0);
  c.r3.u64 = 0x6666;
}
void MakeRoomStandIn(PPCContext& c, uint8_t*) {
  Log(14, c);
  if (g_steps < 0) Put(kDone, Get(kDevice + 10908));
  c.r3.u64 = g_room;
}
void WaitBeginStandIn(PPCContext& c, uint8_t*) {
  Log(15, c);
  Put(c.r3.u32, 0xABCD);
}
void WaitStepStandIn(PPCContext& c, uint8_t*) {
  Log(16, c);
  if (g_steps == 1000) {
    c.r3.u64 = 0;
    return;
  }
  if (g_steps-- <= 1) Put(kDone, Get(kDevice + 10908));
  c.r3.u64 = 1;
}
void WaitEndStandIn(PPCContext& c, uint8_t*) {
  Log(17, c);
  c.r3.u64 = 0x7777;
}

namespace simpsons {
void Kick(PPCContext& c, uint8_t* base) {
  const draw::Runtime& rt = draw::g_runtime;
  const uint32_t r31 = c.r3.u32;
  c.r1.u64 -= 112;
  if (Get(r31 + 13216) == 0 && !(Host(r31 + 10940)[0] & 0x80)) {
    c.r3.u64 = r31, c.r4.u64 = c.r1.u32 + 84, c.r5.u64 = c.r1.u32 + 80;
    rt.pending_segment(c, base);
    const uint32_t r30 = Get(c.r1.u32 + 80);
    if (r30) {
      c.r3.u64 = r31, c.r4.u64 = 4, c.r5.u64 = 4;
      rt.allocate(c, base);
      if (c.r3.u32) {
        c.r4.u64 = c.r3.u64, c.r8.u64 = r31 + 13352, c.r5.u64 = Get(c.r1.u32 + 84), c.r7.u64 = 0, c.r6.u64 = r30;
        c.r3.u64 = r31;
        rt.segment_submit(c, base);
      }
    }
  }
  c.r3.u64 = r31;
  rt.segment_close(c, base);
  if (!(Host(r31 + 10940)[0] & 0x80) && Get(kSwitch) != 0 && !(Host(r31 + 10941)[0] & 2)) {
    c.r6.u64 = 0, c.r5.u64 = 0, c.r4.u64 = Get(r31 + 10908) - 2, c.r3.u64 = r31;
    rt.block_on_fence(c, base);
    Host(r31 + 10941)[0] |= 2;
  }
  c.r3.u64 = Get(r31 + 48);
  c.r1.u64 += 112;
}
void BlockOnFence(PPCContext& c, uint8_t* base) {
  const draw::Runtime& rt = draw::g_runtime;
  const uint32_t r30 = c.r4.u32, r31 = c.r3.u32, r29 = c.r5.u32;
  c.r1.u64 -= 144;
  const auto behind = [&] {
    const uint32_t r11 = Get(r31 + 10908);
    return uint32_t(r11 - r30) < uint32_t(r11 - Get(Get(r31 + 10896)));
  };
  if (r30 != 0 && behind()) {
    bool go = true;
    if (r30 == Get(r31 + 10908)) {
      if (Get(r31 + 13216) != 0) go = false;
      else rt.make_room(c, base);
    }
    if (go && behind()) {
      c.r5.u64 = r29, c.r4.u64 = r31, c.r3.u64 = c.r1.u32 + 80;
      rt.wait_begin(c, base);
      while (behind()) {
        c.r3.u64 = c.r1.u32 + 80;
        rt.wait_step(c, base);
        if (c.r3.u32 == 0) break;
      }
      c.r3.u64 = c.r1.u32 + 80;
      rt.wait_end(c, base);
    }
  }
  c.r1.u64 += 144;
}
void BlockUntilIdle(PPCContext& c, uint8_t* base) {
  const draw::Runtime& rt = draw::g_runtime;
  const uint32_t r31 = c.r3.u32;
  c.r1.u64 -= 96;
  uint32_t r11 = Get(r31 + 48);
  if (r11 > Get(r31 + 56)) {
    rt.make_room(c, base);
    r11 = c.r3.u32;
  }
  c.r6.u64 = 0, c.r5.u64 = 4, c.r3.u64 = r31;
  Put(r11 + 4, 1480), Put(r11 + 8, 0x20000);
  c.r4.u64 = Get(r31 + 10908);
  Put(r31 + 48, r11 + 8);
  rt.block_on_fence(c, base);
  while (Get(r31 + 11000) != 0) {
  }
  c.r1.u64 += 96;
}
}  // namespace simpsons

void TestWaits(uint64_t seed) {
  const any360::xdk::Memory& m = hx::g_memory;
  uint8_t* base = g_arena.data();
  const D3dLayout l = SimpsonsLayout();
  const uint32_t extent = any360::xdk::D3dRingExtent(l);
  g_wait_rng.seed(seed);
  std::mt19937_64& rng = g_wait_rng;
  int taken[3] = {}, waited = 0;
  for (int round = 0; round < 6000; ++round) {
    RandomDevice(l, rng);
    Put(kDevice + l.gpu_done_frame, kDone);
    const uint32_t counter = uint32_t(rng());
    Put(kDevice + l.segment_counter, counter);
    Put(kDone, counter - uint32_t(rng() % 8));
    Put(kSwitch, rng() % 2 ? uint32_t(rng()) : 0);
    g_pending_dwords = rng() % 3 ? uint32_t(rng() % 500) : 0;
    g_pending_address = uint32_t(rng());
    g_allocated = rng() % 4 ? kBuffer + 4 * uint32_t(rng() % 0x4000) : 0;
    g_room = kBuffer + 4 * uint32_t(rng() % 0x4000);
    g_close_cursor = kBuffer + 4 * uint32_t(rng() % 0x4000);
    const int steps = rng() % 4 == 0 ? 1000 : int(rng() % 5) - 1;
    const std::vector<uint8_t> before = Snapshot();
    PPCContext entry{};
    entry.r1.u64 = kStack, entry.r3.u64 = kDevice;
    for (int f = 0; f < 3; ++f) {
      PPCContext e = entry;
      if (f == 1) {
        const uint32_t pick = uint32_t(rng() % 5);
        e.r4.u64 = pick == 0 ? 0 : pick == 1 ? counter : counter - uint32_t(rng() % 10);
        e.r5.u64 = uint32_t(rng());
      }
      const std::vector<uint8_t>& start = before;
      g_steps = steps;
      const Outcome model = Run(start, e, [&](PPCContext& c) {
        (f == 0 ? simpsons::Kick : f == 1 ? simpsons::BlockOnFence : simpsons::BlockUntilIdle)(c, base);
        return true;
      });
      g_steps = steps;
      const Outcome native = Run(start, e, [&](PPCContext& c) {
        return f == 0 ? draw::Kick(c, base, m, l, extent)
               : f == 1 ? draw::BlockOnFence(c, base, m, l, extent)
                        : draw::BlockUntilIdle(c, base, m, l, extent);
      });
      CHECK(native.taken);
      if (!native.taken) continue;
      ++taken[f];
      for (const auto& call : model.log) waited += call[0] == 16;
      CHECK(native.memory == model.memory);
      CHECK(native.log == model.log);
      CHECK(native.r1 == model.r1);
      CHECK(native.r3 == model.r3);
    }
  }
  std::printf("  simpsons  Kick %d  BlockOnFence %d  BlockUntilIdle %d taken, %d wait steps\n", taken[0], taken[1],
              taken[2], waited);
  CHECK(waited > 1000);
  D3dLayout unknown = l;
  unknown.ring_write = 0xFFFFFFFFu;
  PPCContext c{};
  c.r1.u64 = kStack, c.r3.u64 = kDevice, c.r4.u64 = 1;
  const std::vector<uint8_t> before = Snapshot();
  g_log.clear();
  CHECK(!draw::Kick(c, base, m, unknown, any360::xdk::D3dRingExtent(unknown)));
  CHECK(!draw::BlockOnFence(c, base, m, unknown, any360::xdk::D3dRingExtent(unknown)));
  CHECK(!draw::BlockUntilIdle(c, base, m, unknown, any360::xdk::D3dRingExtent(unknown)));
  CHECK(Snapshot() == before && g_log.empty());
}

// The resource lock and unlock (d3d_draw.h: ResourceLock, ResourceUnlock, VertexBufferLock, VertexBufferUnlock) against
// The Simpsons Game's LockCpu sub_82441238 (its current thread sub_82432FF0 and range merge sub_82456768 inlined, as
// they read), the unlock sub_82441470 and D3DVertexBuffer_Lock / _Unlock sub_824418A0 / sub_824419A0, read line by
// line. The device through the title's slot (Runtime::device_slot), the current thread through r13; BlockOnFence and
// the kick stand-ins log the registers they read.
constexpr uint32_t kSlot = 0x00700100u, kThreadBlock = 0x00700200u, kResource = 0x00700800u, kHolder = 0x00700900u;
void LockFenceStandIn(PPCContext& c, uint8_t*) { g_log.push_back({20, c.r1.u64, c.r3.u64, c.r4.u64, c.r5.u64, 0, 0, 0}); }
void LockRoomStandIn(PPCContext& c, uint8_t*) {
  g_log.push_back({21, c.r1.u64, c.r3.u64, 0, 0, 0, 0, 0});
  c.r3.u64 = g_room;
}

namespace simpsons {
uint32_t Device() { return Get(Get(kSlot)); }
void LockCpu(PPCContext& c, uint8_t* base) {
  const draw::Runtime& rt = draw::g_runtime;
  const uint32_t r27 = c.r3.u32, r26 = c.r9.u32, r25 = c.r10.u32, r22 = c.r5.u32, r23 = c.r6.u32, r24 = c.r7.u32;
  uint32_t r28 = c.r8.u32;
  const uint32_t entry = c.r1.u32;
  c.r1.u64 = entry - 176;
  uint32_t r11 = Get(r27), r10 = r27;
  if ((r11 & 15) == 4 && (r11 & 0x40000000u) && Get(r27 + 24)) r10 = Get(r27 + 24);
  r11 = (r25 & 4112) ? Get(r10 + 12) : Get(r10 + 8);
  if (r11) {
    c.r5.u64 = c.r4.u64, c.r6.u64 = r27, c.r4.u64 = r11, c.r3.u64 = Device();
    rt.block_on_fence(c, base);
  }
  if (!(r25 & 18)) {
    const uint32_t r31 = Device();
    const uint32_t r30 = Phys(r28), r29 = r30 + r26;
    const uint32_t thread = Get(Get(c.r13.u32 + 256) + 332);
    if (Get(r31 + 10888) != thread) {
      uint8_t* p = Host(r31 + 11816);
      const uint32_t high = std::max(r29, At32(p)), low = std::min(r30, At32(p + 4));
      Set32(p, high), Set32(p + 4, low);
    } else {
      uint32_t r11c = Get(r31 + 48);
      if (r11c > Get(r31 + 56)) {
        c.r3.u64 = r31;
        rt.make_room(c, base);
        r11c = c.r3.u32;
      }
      const uint32_t r10b = r30 & 0xFFFFF000u, r9 = ((r29 + 4095) & 0xFFFFF000u) - r10b;
      const uint32_t words[11] = {2609, Get(entry + 84), 0x00010A2Fu, r9, r10b, 0xC0043C00u, 3, 2609, 0, 0x80000000u, 8};
      for (uint32_t w : words) Put(r11c += 4, w);
      Put(r31 + 48, r11c);
    }
  }
  const uint32_t r6 = r25 & 16;
  if (r6 || (Get(r27) & 0x00200000u)) {
    if (!(r25 & 1)) {
      uint32_t off, slot;
      if (r22 && r24) off = r28 - r24, slot = r27 + 24;
      else off = r28 - r23, slot = r27 + 20;
      const uint32_t now = Get(slot), first = off >> 7, last = (off + r26 + 127) >> 7;
      const uint32_t hi = std::min(first, now >> 16), lo = std::max(last, now & 0xFFFF);
      Put(slot, (hi << 16) | lo);
    }
    if (r6) r28 = Phys(r28) - 0x40000000u;
  }
  Put(r27, Get(r27) + 256);
  c.r3.u64 = r28;
  c.r1.u64 = entry;
}
void Unlock(PPCContext& c, uint8_t*) {
  const uint32_t r31 = c.r3.u32, r29 = c.r5.u32;
  uint32_t r11 = c.r4.u32;
  const uint32_t old = Get(r31);
  Put(r31, old - 256);
  if ((old & 0xF00) != 0x100) return;
  const auto range = [&](uint32_t slot, uint32_t address) {
    const uint32_t lines = Get(r31 + slot);
    if (lines == 0xFFFF0000u) return;
    Put(r31 + slot, 0xFFFF0000u);
    if (!(Get(r31) & 0x00200000u)) address = Phys(address) - 0x40000000u;
    c.r4.u64 = ((lines & 0xFFFF) << 7) + address;
    c.r3.u64 = ((lines >> 16) << 7) + address;
  };
  range(20, r11);
  if (r29) range(24, r29);
}
void VertexBufferLock(PPCContext& c, uint8_t* base) {
  const uint32_t entry = c.r1.u32;
  c.r1.u64 = entry - 96;
  c.r10.u64 = c.r6.u64;
  const uint32_t r8 = Get(c.r3.u32 + 24) & ~3u, r9 = Get(c.r3.u32 + 28) & 0x03FFFFFCu;
  Put(c.r1.u32 + 132, c.r5.u32);
  c.r7.u64 = 0, c.r5.u64 = 0, c.r4.u64 = 10, c.r6.u64 = r8, c.r8.u64 = r8, c.r9.u64 = r9;
  Put(c.r1.u32 + 84, 0x03000000u);
  LockCpu(c, base);
  c.r1.u64 = entry;
}
void VertexBufferUnlock(PPCContext& c, uint8_t* base) {
  c.r11.u64 = Get(c.r3.u32 + 24);
  c.r5.u64 = 0, c.r4.u64 = c.r11.u32 & ~3u;
  Unlock(c, base);
}
}  // namespace simpsons

void RandomLock(std::mt19937_64& rng, bool simpsons_ranges) {
  Put(kSlot, kSlot + 16), Put(kSlot + 16, kDevice);
  Put(kThreadBlock + 256, kThreadBlock + 64);
  const uint32_t thread = uint32_t(rng() % 4);
  Put(kThreadBlock + 64 + 332, thread);
  Put(kDevice + 10888, rng() % 2 ? thread : uint32_t(rng() % 4));
  uint32_t word = uint32_t(rng());
  if (rng() % 3 == 0) word = (word & ~0x4000000Fu) | 0x40000004u;
  Put(kResource, word);
  Put(kResource + 24, rng() % 2 ? kHolder : 0);
  if (simpsons_ranges && rng() % 2) Put(kResource + 24, rng() % 3 ? 0xFFFF0000u : uint32_t(rng()));
  Put(kResource + 20, rng() % 3 ? 0xFFFF0000u : uint32_t(rng()));
  Put(kResource + 28, uint32_t(rng()));
  for (uint32_t h : {kResource, kHolder}) Put(h + 8, rng() % 2 ? uint32_t(rng()) : 0), Put(h + 12, rng() % 2 ? uint32_t(rng()) : 0);
  const uint64_t range = rng();
  std::memcpy(Host(kDevice + 11816), &range, 8);
}

void TestLocks(uint64_t seed) {
  const any360::xdk::Memory& m = hx::g_memory;
  uint8_t* base = g_arena.data();
  const D3dLayout l = SimpsonsLayout();
  const uint32_t extent = any360::xdk::D3dRingExtent(l);
  draw::Runtime& rt = draw::g_runtime;
  const draw::Runtime saved = rt;
  const D3dLayout saved_layout = hx::g_d3d_layout;
  hx::g_d3d_layout = l, hx::g_d3d_layout.device_bytes = extent;
  rt.block_on_fence = &LockFenceStandIn, rt.make_room = &LockRoomStandIn, rt.device_slot = kSlot;
  std::mt19937_64 rng(seed);
  int taken[4] = {}, packets = 0, merges = 0, flushes = 0;
  for (int round = 0; round < 6000; ++round) {
    RandomDevice(l, rng);
    const int f = round % 4;
    RandomLock(rng, f >= 2);
    g_room = kBuffer + 4 * uint32_t(rng() % 0x4000);
    PPCContext e{};
    e.r1.u64 = kStack, e.r13.u64 = kThreadBlock, e.r3.u64 = kResource;
    const uint32_t head = 0x40000000u + 0x1000u * uint32_t(rng() % 0x1000), tail = head + 0x100000u;
    if (f == 0) {
      e.r4.u64 = uint32_t(rng()), e.r5.u64 = rng() % 2, e.r6.u64 = head, e.r7.u64 = rng() % 2 ? tail : 0;
      e.r8.u64 = (e.r5.u32 && e.r7.u32 ? tail : head) + uint32_t(rng() % 0x8000);
      e.r9.u64 = uint32_t(rng() % 0x10000);
      e.r10.u64 = uint32_t(rng()) & 0x1013u;
      Put(kStack + 84, uint32_t(rng()));
    } else if (f == 1) {
      Put(kResource, Get(kResource) & ~0x40000000u);
      Put(kResource + 24, head | uint32_t(rng() % 4));
      Put(kResource + 28, uint32_t(rng()));
      e.r5.u64 = uint32_t(rng()), e.r6.u64 = uint32_t(rng()) & 0x1013u;
    } else if (f == 2) {
      e.r4.u64 = head, e.r5.u64 = rng() % 2 ? tail : 0;
    } else {
      Put(kResource + 24, head | uint32_t(rng() % 4));
    }
    if (f >= 2) Put(kResource, (Get(kResource) & ~0xF00u) | (rng() % 3 ? 0x100u : 0x200u));
    const std::vector<uint8_t> before = Snapshot();
    const Outcome model = Run(before, e, [&](PPCContext& c) {
      (f == 0 ? simpsons::LockCpu : f == 1 ? simpsons::VertexBufferLock : f == 2 ? simpsons::Unlock
                                                                                 : simpsons::VertexBufferUnlock)(c, base);
      return true;
    });
    const Outcome native = Run(before, e, [&](PPCContext& c) {
      return f == 0   ? draw::ResourceLock(c, base, m, false)
             : f == 1 ? draw::VertexBufferLock(c, base, m, false)
             : f == 2 ? draw::ResourceUnlock(c, m)
                      : draw::VertexBufferUnlock(c, m);
    });
    CHECK(native.taken);
    if (!native.taken) continue;
    ++taken[f];
    for (const auto& call : model.log) packets += call[0] == 21;
    if (f == 0) merges += !(e.r10.u32 & 18) && At32(before.data() + 10888) != At32(before.data() + kThreadBlock - kRegion + 64 + 332);
    if (f >= 2) flushes += model.r3 != kResource;
    CHECK(native.memory == model.memory);
    CHECK(native.log == model.log);
    CHECK(native.r1 == model.r1);
    if (f < 2) CHECK(native.r3 == model.r3);
  }
  std::printf("  simpsons  LockCpu %d  VertexBuffer_Lock %d  unlock %d  VertexBuffer_Unlock %d taken; %d kicks, %d "
              "merges, %d flushes\n",
              taken[0], taken[1], taken[2], taken[3], packets, merges, flushes);
  CHECK(merges > 100 && flushes > 100);
  rt = saved;
  hx::g_d3d_layout = saved_layout;
}

// GetData's kicks (Crackdown's runtime, line by line from sub_826C0D38, sub_826BB408 and sub_826BB1A0): how many
// segments and fences a title's polling of a query makes, by how often it polls. The title's GetData against the
// native, commands written as PM4 or as records (their longer room), over the states a segment's close has: open,
// tiled (its close adds a tile op, no fence), recorded and no segment open. Where Crackdown's generated code is, the
// same again with its own recompiled functions in place of the lines below.
namespace crackdown {
constexpr uint32_t kQuery = kScratch + 0x8000, kData = kScratch + 0x9000, kOps = kScratch + 0x10000,
                   kRecorded = kScratch + 0x40000, kRecorder = kScratch + 0x70000, kRooms = kScratch + 0x78000,
                   kRoomBytes = 0x4000, kWaitSwitch = kCrackdownWaitSwitch;
struct Counts {
  uint64_t kicks = 0, submits = 0, blocks = 0;
};
Counts g_counts;
uint32_t Phys(uint32_t a) { return ((((a >> 20) & 0xFFF) + 512) & 0x1000) + (a & 0x1FFFFFFF); }
void SubmitStandIn(PPCContext& c, uint8_t*) { ++g_counts.submits, c.r3.u64 = c.r4.u32; }
void BlockStandIn(PPCContext&, uint8_t*) { ++g_counts.blocks; }
void OpenRoom(uint32_t device, uint32_t at) {
  Put(device + 14552, at), Put(device + 48, at - 4), Put(device + 52, at + kRoomBytes), Put(device + 56, at + kRoomBytes - 160);
}
void RoomStandIn(PPCContext& c, uint8_t*) {
  const uint32_t n = Get(kRooms);
  Put(kRooms, n + 1);
  OpenRoom(c.r3.u32, kBuffer + n * kRoomBytes);
}
// sub_826BB1A0: r3 device.
void SegmentClose(PPCContext& c, uint8_t* base) {
  const uint32_t r31 = c.r3.u32, r30 = Get(r31 + 14552), entry = c.r1.u32;
  uint32_t r28 = Get(r31 + 48) + 4;
  if (!(Host(r31 + 10813)[0] & 0x40)) {
    const uint32_t dwords = uint32_t(int32_t(r28 - r30) >> 2);
    if (Host(r31 + 10812)[0] & 0x80) {
      const uint32_t recorder = Get(r31 + 13140);
      if (recorder && !Get(recorder + 152) && dwords) {
        const uint32_t at = Get(r31 + 13160);  // its list never full here (sub_826C3518)
        Put(at + 4, dwords), Put(at, Phys(r30)), Put(r31 + 13160, at + 8);
      }
    } else if (Get(r31 + 12944)) {
      if (dwords) {
        const uint32_t at = Get(r31 + 13008);  // its list never full here (sub_826BA4C0)
        Put(at + 4, Phys(r30)), Put(at, dwords | 0x82000000u), Put(r31 + 13008, at + 8);
      }
    } else {
      PPCContext end = c;
      end.r4.u64 = r28;
      CHECK(d6::SegmentEnd(end, hx::g_memory));
      const uint32_t r4 = end.r3.u32;
      c.r1.u64 = entry - 128, c.r7.u64 = 0, c.r8.u64 = r31 + 13000;
      r28 = uint32_t(draw::detail::Call(c, base, draw::g_runtime.segment_submit, r31, r4, Phys(r30),
                                        uint32_t(int32_t(r4 - r30) >> 2)));
      c.r1.u64 = entry;
    }
  }
  const uint32_t next = (r28 + 31) & ~31u;
  if (next > Get(r31 + 56)) {
    Put(r31 + 48, r28 - 4);
    draw::detail::Call(c, base, draw::g_runtime.segment_room, r31, 0);
    return;
  }
  Put(r31 + 14552, next), Put(r31 + 48, next - 4);
  if (Get(r31 + 21156))
    if (const uint32_t mark = Get(r31 + 14540)) Put(r31 + 14540, (mark + 4095) & ~4095u);
}
bool g_native = false, g_model = false;
bool BoundSegmentClose(PPCContext& c) {
  return draw::SegmentClose(c, g_arena.data(), hx::g_memory, hx::g_d3d_layout, hx::g_d3d_ring_extent);
}
#if defined(ANY360_QUERY_KICKS_MODELS)
namespace model = any360::xdk::reference;
uint64_t g_model_kicks = 0;
// The recompiled kick, the segment's close as the title runs it or as Any360 binds it.
void ModelKick(PPCContext& c) {
  any360::xdk::ppc_model::Ctx x;
  x.r1.u64 = c.r1.u64, x.r3.u64 = c.r3.u64;
  ++g_model_kicks;
  g_native ? model::query_kicks_bound::sub_826BB408(x, hx::g_memory) : model::query_kicks::sub_826BB408(x, hx::g_memory);
  CHECK(x.r1.u32 == c.r1.u32);
  c.r3.u64 = x.r3.u64;
}
#endif
// sub_826BB408, no range pending (sub_826BAEF8 gives 0 dwords): r3 device -> r3 the cursor. The segment's close as
// the title runs it, or as Any360 binds it.
void Kick(PPCContext& c, uint8_t* base) {
  const uint32_t r31 = c.r3.u32, entry = c.r1.u32;
  ++g_counts.kicks;
#if defined(ANY360_QUERY_KICKS_MODELS)
  if (g_model) return ModelKick(c);
#endif
  c.r1.u64 = entry - 112;
  if (!g_native || !BoundSegmentClose(c)) {
    c.r3.u64 = r31;
    SegmentClose(c, base);
  }
  if (!(Host(r31 + 10812)[0] & 0x80) && Get(kWaitSwitch) && !(Host(r31 + 10813)[0] & 4)) {
    if (const uint32_t fence = Get(r31 + 10780) - 2) draw::detail::Call(c, base, draw::g_runtime.block_on_fence, r31, fence, 0);
    Host(r31 + 10813)[0] |= 4;
  }
  c.r1.u64 = entry;
  c.r3.u64 = Get(r31 + 48);
}

#if defined(ANY360_QUERY_KICKS_MODELS)
}  // namespace crackdown
// The callees the models leave out: the kick's own entry for GetData, the bound close, and the stand-ins.
void KicksExternal(any360::xdk::ppc_model::Ctx& x, uint32_t address) {
  using namespace crackdown;
  PPCContext c{};
  c.r1.u64 = x.r1.u64, c.r3.u64 = x.r3.u64, c.r4.u64 = x.r4.u64, c.r5.u64 = x.r5.u64, c.r6.u64 = x.r6.u64;
  uint8_t* base = g_arena.data();
  switch (address) {
    case 0x826BB408: Kick(c, base); break;
    case 0x826BB1A0:  // declined (tiled, recorded): its binding runs the title's own
      if (!BoundSegmentClose(c)) return model::query_kicks::sub_826BB1A0(x, hx::g_memory);
      break;
    case 0x826BB348: SubmitStandIn(c, base); break;
    case 0x826BAAD0: RoomStandIn(c, base); break;
    case 0x826BB4F0: BlockStandIn(c, base); break;
    case 0x826BAEF8: Put(c.r4.u32, 0), Put(c.r5.u32, 0); break;  // no range pending
    default:
      std::printf("FAILED: the title's code called sub_%08X, which these states never reach\n", address);
      std::exit(2);
  }
  x.r3.u64 = c.r3.u64;
}
namespace crackdown {
#endif

enum State { kOpen, kTiled, kRecording, kNoSegment, kStates };
void Setup(State state, bool wait_switch) {
  std::memset(Host(kRegion), 0, kRegionBytes);
  OpenRoom(kDevice, kBuffer), Put(kRooms, 1);
  Put(kDevice + 10768, kScratch), Put(kDevice + 10780, 100), Put(kScratch, 98);
  Put(kDevice + 12944, state == kTiled), Put(kDevice + 13008, kOps), Put(kDevice + 13012, kRecorded);
  Put(kDevice + 13140, kRecorder), Put(kDevice + 13160, kRecorded), Put(kDevice + 13164, kRecorder);
  if (state == kRecording) Host(kDevice + 10812)[0] = 0x80;
  if (state == kNoSegment) Host(kDevice + 10813)[0] = 0x40;
  Put(kWaitSwitch, wait_switch);
}
void Issue(uint32_t query, uint32_t type) {
  Put(query, kDevice), Put(query + 4, type), Put(query + 20, Get(kDevice + 10780));
}
uint32_t Poll(uint32_t query, bool native) {
  g_native = native;
  PPCContext c{};
  c.r1.u64 = kStack, c.r3.u64 = query, c.r4.u64 = kData, c.r5.u64 = 16;
  if (native) {
    CHECK(hx::d3d_state::QueryGetData::Native(hx::g_memory, c));
    return c.r3.u32;
  }
#if defined(ANY360_QUERY_KICKS_MODELS)
  if (g_model) {
    any360::xdk::ppc_model::Ctx x;
    x.r1.u64 = kStack, x.r3.u64 = query, x.r4.u64 = kData, x.r5.u64 = 16;
    model::query_get_data::sub_826C0D38(x, hx::g_memory);
    CHECK(x.r1.u32 == kStack);
    return x.r3.u32;
  }
#endif
  return any360::xdk::reference::state::QueryGetData(hx::g_memory, query, kData, 16, [&] {
    PPCContext k{};
    k.r1.u64 = kStack - 208, k.r3.u64 = kDevice;
    Kick(k, g_arena.data());
  });
}
// A draw's 28 bytes, as PM4 or as a record, after the room its writer makes.
void Write(bool records, bool native) {
  g_native = native;
  PPCContext c{};
  c.r1.u64 = kStack;
  uint32_t cursor = draw::detail::MakeRoom(c, g_arena.data(), Host(kDevice), kDevice, records, &Kick, Get(kDevice + 48));
  namespace record = any360::xdk::record;
  Put(cursor + 4, 8450), Put(cursor + 8, 0);
  Put(cursor + 12, records ? record::Header(record::DrawWords(true), true) : 0xC0032201u);
  for (uint32_t i = 16; i <= 28; i += 4) Put(cursor + i, i);
  Put(kDevice + 48, cursor + 28);
}
struct Totals {
  Counts counts;
  uint32_t fences, ops;
  std::vector<uint8_t> memory;
};
Totals Result() {
  std::memset(Host(kStack - 0x4000), 0, 0x4000);
  return {g_counts, (Get(kDevice + 10780) - 100) / 2,
          (Get(kDevice + 13008) - kOps + Get(kDevice + 13160) - kRecorded) / 8, Snapshot()};
}
}  // namespace crackdown

void TestQueryKicks(uint64_t seed, bool recompiled) {
  using namespace crackdown;
  g_model = recompiled;
  const draw::Runtime saved = draw::g_runtime;
  const auto saved_room = hx::d3d_state::g_make_room;
  draw::g_runtime.segment_submit = &SubmitStandIn, draw::g_runtime.segment_room = &RoomStandIn;
  draw::g_runtime.block_on_fence = &BlockStandIn;
  hx::d3d_state::g_make_room = &Kick;
  hx::SetD3dLayout(D3dLayout{});
  static const char* const kStateNames[kStates] = {"open", "tiled", "recorded", "no segment"};
  // One issue of a query after `draws` draws, then `polls` polls with nothing written between them and the GPU behind.
  std::printf("  Crackdown's GetData and kick, %s\n", recompiled ? "its own recompiled code" : "transcribed");
  std::printf("  one issue, N polls   GetData   records       kicks for 1 / 10 / 1000 polls   segments   fences   tile ops\n");
  for (int state = 0; state < kStates; ++state) {
    for (const bool records : {false, true}) {
      for (const bool native : {false, true}) {
        Totals t[3];
        const uint32_t polls[3] = {1, 10, 1000};
        for (int k = 0; k < 3; ++k) {
          for (const uint32_t type : {8u, 9u, 10u}) {
            Setup(State(state), false);
            g_counts = {};
            for (int i = 0; i < 5; ++i) Write(records, native);
            Issue(kQuery, type);
            for (uint32_t p = 0; p < polls[k]; ++p) CHECK(Poll(kQuery, native) == 1);
            t[k] = Result();
            // A kick that ended a segment moved the fence on: the query is no longer this frame's.
            CHECK(t[k].counts.kicks == (state == kOpen ? 1u : polls[k]));
            CHECK(t[k].counts.submits == (state == kOpen ? 1u : 0u) && t[k].fences == t[k].counts.submits);
            CHECK(t[k].ops == (state == kTiled || state == kRecording ? 1u : 0u));
          }
          CHECK(t[k].memory == t[0].memory);
        }
        std::printf("  %-20s %-9s %-7s %10llu / %llu / %llu %24llu %8u %8u\n", kStateNames[state],
                    native ? "native" : "title's", records ? "on" : "off", (unsigned long long)t[0].counts.kicks,
                    (unsigned long long)t[1].counts.kicks, (unsigned long long)t[2].counts.kicks,
                    (unsigned long long)t[2].counts.submits, t[2].fences, t[2].ops);
      }
    }
  }
  // Random programs of issues, draws, polls and GPU progress over eight queries: each poll made once, 7 or 200 times
  // in a row, by the title's GetData or the native, leaves the same segments, fences, tile ops and memory.
  std::mt19937_64 rng(seed);
  uint64_t submits[2] = {}, polled = 0, kicked[2] = {};
  for (int program = 0; program < 240; ++program) {
    const State state = State(program % 6 < 3 ? kOpen : program % 6 - 2);
    const bool wait_switch = rng() % 4 == 0;
    std::vector<std::array<uint32_t, 3>> ops;
    for (int i = 0; i < 120; ++i) ops.push_back({uint32_t(rng() % 8), uint32_t(rng() % 8), uint32_t(rng())});
    for (const bool records : {false, true}) {
      Totals first;
      for (int variant = 0; variant < 6; ++variant) {
        const bool native = variant & 1;
        const int repeats = variant < 2 ? 1 : variant < 4 ? 7 : 200;
        Setup(state, wait_switch);
        g_counts = {};
        for (uint32_t q = 0; q < 8; ++q) Issue(kQuery + 256 * q, 8);
        for (const auto& [what, q, value] : ops) {
          const uint32_t query = kQuery + 256 * q;
          if (what == 0) Issue(query, value & 1 ? 8 : 9);
          else if (what < 4) for (uint32_t n = value % 24; n; --n) Write(records, native);
          else if (what < 7) for (int n = 0; n < repeats; ++n) polled += 1, Poll(query, native);
          else Put(kScratch, Get(kDevice + 10780) - 2);  // the GPU done with every segment ended
        }
        Totals t = Result();
        kicked[variant >= 4] += variant >= 4 || variant < 2 ? t.counts.kicks : 0;
        if (!variant) first = t, submits[records] += t.counts.submits;
        CHECK(t.counts.submits == first.counts.submits && t.fences == first.fences && t.ops == first.ops);
        CHECK(t.counts.blocks == first.counts.blocks);
        CHECK(t.memory == first.memory);
      }
    }
  }
  CHECK(submits[0] > 500 && submits[1] > 500 && kicked[1] > kicked[0]);
  std::printf("  random programs: %llu polls; %llu segments with records off, %llu with records on, the same whoever "
              "polls and however often\n",
              (unsigned long long)polled, (unsigned long long)submits[0], (unsigned long long)submits[1]);
  draw::g_runtime = saved;
  hx::d3d_state::g_make_room = saved_room;
  g_model = false;
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  hx::g_memory.base = g_arena.data();
  hx::g_memory.physical_offset = 0;
  draw::g_runtime.segment_submit = &SegmentSubmitStandIn;
  draw::g_runtime.segment_room = &SegmentRoomStandIn;
  draw::g_runtime.ring_submit = &RingSubmitStandIn;
  draw::g_runtime.pending_segment = &PendingSegmentStandIn;
  draw::g_runtime.allocate = &AllocateStandIn;
  draw::g_runtime.segment_close = &SegmentCloseStandIn;
  draw::g_runtime.block_on_fence = &BlockOnFenceStandIn;
  draw::g_runtime.make_room = &MakeRoomStandIn;
  draw::g_runtime.wait_begin = &WaitBeginStandIn;
  draw::g_runtime.wait_step = &WaitStepStandIn;
  draw::g_runtime.wait_end = &WaitEndStandIn;
  draw::g_runtime.kick_wait_switch = kSwitch;
  any360::sys::Graphics().SetBackend(&g_backend);
  TestSegments(D3dLayout{}, true, 1);
  TestSegments(SimpsonsLayout(), false, 2);
  TestUnknownFields();
  TestOcclusionBinMask();
  TestTileListCheck();
  TestSegmentEndFitsReserve();
  TestRoomAtCommandBufferEnd();
  TestWaits(3);
  TestLocks(4);
  TestQueryKicks(5, false);
#if defined(ANY360_QUERY_KICKS_MODELS)
  TestQueryKicks(5, true);
  CHECK(crackdown::g_model_kicks > 1000);
#endif
  any360::sys::Graphics().SetBackend(nullptr);
  std::printf("host_d3d_ring_tests: %ld checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
