// The command buffer's segment and ring natives on a title's layout (d3d_draw.h: SegmentEnd, SegmentSubmit,
// SegmentClose, RingSubmit; docs/D3D.md D6 and D7). On Crackdown's layout each must leave what D6's version left when
// its offsets were written into the code (kept below as it was); on The Simpsons Game's, what its runtime's own
// functions leave (their models below, read line by line from sub_82457210, sub_824572F8, sub_82457B40 and
// sub_82456E68). Random devices, cursors, flags, callbacks and pending counts; the runtime's callees are stand-ins that
// log their arguments; the command processor a stand-in that logs the buffers handed to it. A declined call must leave
// memory as it was.
// Run: host_d3d_ring_tests
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "any360/host/d3d_draw.h"
#include "any360/sys/graphics.h"
#include "rex/cvar.h"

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
std::vector<uint8_t> g_arena(16u << 20);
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
  l.top_round_mask = 0, l.segment_tag_mask = 0x81000000u;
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

}  // namespace

int main() {
  hx::g_memory.base = g_arena.data();
  hx::g_memory.physical_offset = 0;
  draw::g_runtime.segment_submit = &SegmentSubmitStandIn;
  draw::g_runtime.segment_room = &SegmentRoomStandIn;
  draw::g_runtime.ring_submit = &RingSubmitStandIn;
  any360::sys::Graphics().SetBackend(&g_backend);
  TestSegments(D3dLayout{}, true, 1);
  TestSegments(SimpsonsLayout(), false, 2);
  TestUnknownFields();
  TestOcclusionBinMask();
  TestTileListCheck();
  TestSegmentEndFitsReserve();
  TestRoomAtCommandBufferEnd();
  any360::sys::Graphics().SetBackend(nullptr);
  std::printf("host_d3d_ring_tests: %ld checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
