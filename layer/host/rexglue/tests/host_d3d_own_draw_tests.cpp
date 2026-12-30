// DrawIndexedVertices, DrawVertices and SetPredication (any360/host/d3d_draw.h) against the titles' own functions, on
// each title's own layout: its recompiled code (tools/d3d_draw_models.py: its statements on any360/xdk/ppc_model.h's
// context), the helpers it calls replaced on both sides by one stand-in, which notes the call (which helper, r4-r6, the
// device's bytes at that time), writes a packet at the cursor, gives back changed state bits as the shader and state
// flushes do, and leaves the volatile registers with other values.
// Two 4 GB guest spaces from the same bytes, one a side. Compared: the calls, every byte of the device, the command
// buffer (PM4 word for word; Any360's records and the title's PM4 as the list of writes both make) and the rest of the
// scratch, the stack from r1 up, r1 and r13-r31. A call the native declines must leave all of it untouched.
// States: any set of the dirty groups; the room left or not; 16-bit and 32-bit indices; counts past 65535 (split);
// SetPredication with every combination of the flags, the surfaces, the options and the pending bytes.
// The predicated-query variant's bit: set, the title's draw takes its variant (it asks for a list block) and the native
// declines; clear, neither. Then the controls: the bit of the other titles in its place, seen; a bit not read, declined;
// what the draws' gate was before, D3dReferenceBits, on the title's layout.
// Run: host_d3d_own_draw_tests [<title>]: 77 (skipped) when no generated code of it is on this machine, a failure when
// it is and no function of it was read. --bench [<title>] [calls]: a call of the title's code and of the native, the stand-ins
// doing nothing: average, median, 10% and 1% lows over batches of 64; the least work of that call (d3d_least_work.h);
// SetPredication again with the batches of the title, the native and the title a second time one after the other.
#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <random>
#include <string>
#include <utility>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <rex/cvar.h>

#include "any360/host/d3d_cases.h"
#include "d3d_least_work.h"
#include "any360/xdk/ppc_model.h"

namespace {
uint32_t g_escaped = 0;  // calls of a function that is no helper, and traps
void Callee(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory& base, uint32_t address);
}
#define ANY360_CPU_TRAP(ctx, base, type) ++g_escaped
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) Callee(ctx, base, address)
#include "d3d_draw_models.h"

REXCVAR_DECLARE(bool, any360_d3d_native_draw_helpers);

namespace {

namespace dd = any360::host::rexglue::d3d_draw;
namespace hx = any360::host::rexglue::xdk;
namespace d3d = any360::host::rexglue::d3d;
using any360::xdk::D3dLayout;
using any360::xdk::kD3dUnread;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;

int g_failures = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

struct TitleLayout {
  const char* title;
  D3dLayout layout;
};
namespace xdk = any360::xdk;
const TitleLayout kTitleLayouts[] = {
#include "d3d_title_binding_layouts.inc"
};
const D3dLayout& LayoutOfTitle(const char* title) {
  for (const TitleLayout& t : kTitleLayouts)
    if (std::strcmp(t.title, title) == 0) return t.layout;
  return any360::xdk::kD3dReferenceLayout;
}

constexpr uint32_t kDevice = 0x40010000u, kDeviceSize = 0x8000;
constexpr uint32_t kScratch = 0x40020000u, kScratchSize = 0x40000;
constexpr uint32_t kStackLow = 0x40080000u, kStackSize = 0x4000, kStack = kStackLow + 0x2000;
constexpr uint32_t kDeclaration = kScratch + 0x8000, kList = kScratch + 0x9000, kCommands = kScratch + 0x10000,
                   kNewRoom = kScratch + 0x28000, kEnd = kScratch + 0x3F000;
struct Region {
  uint32_t at, size;
};
constexpr Region kRegions[] = {{kDevice, kDeviceSize}, {kScratch, kScratchSize}, {kStackLow, kStackSize}};

enum Slot { kMakeRoom, kConstants, kWords, kShaders, kState, kMisc, kWaits, kLate, kListBlock, kSlots };
static_assert(std::size(D3dDrawModel{}.helpers) == kSlots);

struct Call {
  uint32_t slot;
  uint64_t r4, r5, r6, device;
  friend bool operator==(const Call&, const Call&) = default;
};
struct Side {
  Memory memory;
  std::vector<Call> calls;
};
Side g_title, g_native;
const D3dDrawModel* g_model = nullptr;
bool g_records = false, g_idle = false;
std::mt19937_64 g_rng(0x8244D360);
std::vector<uint64_t> g_pool(1u << 19);

uint32_t Random(uint32_t n) { return uint32_t(g_rng() % n); }
uint32_t At(const Memory& m, uint32_t at) { return dd::detail::At32(m.Host(at)); }
void Put(uint32_t at, uint32_t v) { dd::detail::Set32(g_title.memory.Host(at), v); }
void Put64(uint32_t at, uint64_t v) { dd::detail::Set64(g_title.memory.Host(at), v); }
uint64_t Mix(uint64_t h, uint64_t v) { return (std::rotl(h, 23) ^ v) * 0x9E3779B97F4A7C15ull; }
uint64_t DeviceHash(const Memory& m) {
  uint64_t h = 0;
  for (uint32_t i = 0; i < kDeviceSize; i += 8) {
    uint64_t v;
    std::memcpy(&v, m.Host(kDevice + i), 8);
    h = Mix(h, v);
  }
  return h;
}

// What stands in for the helper `slot`, the same on both sides.
template <class C>
void Stand(C& ctx, Side& side, uint32_t slot) {
  if (g_idle) {
    if (slot == kMakeRoom) ctx.r3.u64 = At(side.memory, kDevice + hx::g_d3d_layout.command_cursor);
    if (slot == kShaders || slot == kState) ctx.r3.u64 = ctx.r4.u64;
    return;
  }
  const D3dLayout& l = hx::g_d3d_layout;
  const Memory& m = side.memory;
  const bool has_mask = slot != kMakeRoom && slot != kLate && slot != kListBlock;
  const bool has_words = slot == kConstants || slot == kWords;
  Call c{slot, has_mask ? ctx.r4.u64 : 0, has_words ? ctx.r5.u32 : slot == kState ? ctx.r5.u32 : 0, has_words ? ctx.r6.u32 : 0,
         g_records ? 0 : DeviceHash(m)};
  if (ctx.r3.u32 != kDevice && slot != kListBlock) c.slot = ~slot;
  side.calls.push_back(c);
  uint64_t result = Mix(side.calls.size(), slot);
  if (slot == kMakeRoom) {
    dd::detail::Set32(m.Host(kDevice + l.command_end), kEnd);
    dd::detail::Set32(m.Host(kDevice + l.command_cursor), kNewRoom);
    result = kNewRoom;
  } else if (slot == kListBlock) {
    result = kList + 0x100;
  } else {
    const uint32_t cursor = At(m, kDevice + l.command_cursor), value = uint32_t(Mix(Mix(Mix(slot, c.r4), c.r5), c.r6));
    dd::detail::Set32(m.Host(cursor + 4), 0x2000u + (value & 0x3FF));
    dd::detail::Set32(m.Host(cursor + 8), value);
    dd::detail::Set32(m.Host(kDevice + l.command_cursor), cursor + 8);
    if (slot == kShaders || slot == kState) result = c.r4 ^ (uint64_t(value) << 20 & 0x03FFFFFFFFE00000ull);
  }
  ctx.r3.u64 = result;
  uint64_t v = 0xDEAD000000000000ull;
  for (auto* r : {&ctx.r0, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12})
    r->u64 = v = Mix(v, slot);
}
void Callee(Ctx& ctx, const Memory&, uint32_t address) {
  for (uint32_t slot = 0; slot < kSlots; ++slot)
    if (g_model->helpers[slot] == address) return Stand(ctx, g_title, slot);
  ++g_escaped;
}
template <uint32_t kSlot>
void NativeHelper(PPCContext& ctx, uint8_t*) {
  Stand(ctx, g_native, kSlot);
}

struct Case {
  bool room = true, query = false;  // room left before the segment's end; the predicated-query variant's bit
};
uint64_t Mask() {
  switch (Random(4)) {
    case 0: return 0;
    case 1: return uint64_t(1) << Random(64);
    case 2: return g_rng() & g_rng() & g_rng();
    default: return g_rng();
  }
}

struct Arguments {
  uint64_t r3 = kDevice, r4 = 0, r5 = 0, r6 = 0, r7 = 0;
};
void Byte(uint32_t offset, uint32_t v) {
  if (offset != kD3dUnread) g_title.memory.Host(kDevice + offset)[0] = uint8_t(v);
}
// One call's bytes on the title's side, copied to the native's; its arguments. `l`: the title's own layout.
Arguments Setup(const D3dDrawModel& m, const D3dLayout& l, const Case& c) {
  for (const Region& r : kRegions)
    std::memcpy(g_title.memory.Host(r.at), g_pool.data() + Random(uint32_t(g_pool.size() - r.size / 8)), r.size);
  const uint32_t cursor = kCommands + 4 * Random(64);
  Put(kScratch, cursor);
  Put(kDevice + l.command_cursor, cursor), Put(kDevice + l.command_limit, kEnd);
  Put(kDevice + l.command_end, c.room ? kEnd - 0x1000 : cursor - 4 * (1 + Random(8)));
  uint8_t& flags = g_title.memory.Host(kDevice + l.tiling_flags)[0];
  Arguments a;
  if (m.kind == DrawKind::kSetPredication) {
    Byte(l.tiling_options, Random(256));
    Byte(l.tiling_pending[0], Random(2) ? 0 : Random(256));
    Byte(l.tiling_pending[1], Random(2) ? 0 : Random(4));
    for (uint32_t k = 0; k < 5; ++k) {
      const uint32_t surface = Random(3) == 0 ? 0 : Random(4);
      Put(kDevice + l.surfaces + 4 * k, surface);
      Put(kDevice + l.tiled_surfaces + 4 * k, Random(4) ? surface : Random(4));
    }
    a.r4 = Random(2) ? 0 : uint32_t(g_rng());
    return a;
  }
  for (uint32_t group : {l.float_dirty[0], l.float_dirty[1], l.state_dirty, l.fetch_dirty, l.constant_dirty, l.state_busy})
    Put64(kDevice + group, Mask());
  flags = uint8_t(c.query ? flags | l.query_mask : flags & ~l.query_mask);
  Byte(l.tiling_pending[1], Random(4));
  if (m.list) for (uint32_t k = 8; k <= 16; k += 4) Put(kDevice + m.list + k, kList);
  static constexpr uint32_t kPrimitives[] = {1, 2, 3, 4, 5, 6, 8, 13};
  a.r4 = kPrimitives[Random(8)];
  const uint32_t count = Random(8) == 0 ? 65536 + Random(200000) : Random(16) == 0 ? 65535 : 1 + Random(3000);
  if (m.kind == DrawKind::kDrawIndexed) {
    Put(kDevice + l.vertex_declaration, kDeclaration);
    a.r5 = uint32_t(g_rng()), a.r6 = Random(0x10000), a.r7 = count;
  } else {
    a.r5 = Random(0x10000), a.r6 = count;
  }
  return a;
}
void CopyToNative() {
  for (const Region& r : kRegions) std::memcpy(g_native.memory.Host(r.at), g_title.memory.Host(r.at), r.size);
}
// The first byte that differs, 0: none.
uint32_t FirstDifference(bool whole_stack) {
  for (Region r : kRegions) {
    if (r.at == kStackLow && !whole_stack) r = {kStack, kStackLow + kStackSize - kStack};
    const uint8_t *a = g_title.memory.Host(r.at), *b = g_native.memory.Host(r.at);
    if (std::memcmp(a, b, r.size) != 0) return r.at + uint32_t(std::mismatch(a, a + r.size, b).first - a);
  }
  return 0;
}

template <class C>
void Registers(C& ctx, const Arguments& a) {
  uint64_t v = 0x1111000000000000ull;
  for (auto* r : {&ctx.r13, &ctx.r14, &ctx.r15, &ctx.r16, &ctx.r17, &ctx.r18, &ctx.r19, &ctx.r20, &ctx.r21, &ctx.r22,
                  &ctx.r23, &ctx.r24, &ctx.r25, &ctx.r26, &ctx.r27, &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31})
    r->u64 = v += 0x0001000100010001ull;
  ctx.r1.u64 = kStack, ctx.r3.u64 = a.r3, ctx.r4.u64 = a.r4, ctx.r5.u64 = a.r5, ctx.r6.u64 = a.r6, ctx.r7.u64 = a.r7;
}
template <class C>
std::vector<uint64_t> Kept(const C& ctx) {
  return {ctx.r1.u64,  ctx.r13.u64, ctx.r14.u64, ctx.r15.u64, ctx.r16.u64, ctx.r17.u64, ctx.r18.u64,
          ctx.r19.u64, ctx.r20.u64, ctx.r21.u64, ctx.r22.u64, ctx.r23.u64, ctx.r24.u64, ctx.r25.u64,
          ctx.r26.u64, ctx.r27.u64, ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64};
}

using NativeOf = decltype(D3dDrawModel{}.native);
bool Native(NativeOf native, PPCContext& ctx, bool records) {
  return native(ctx, g_native.memory.base, g_native.memory, records);
}
void Canonical(const Memory& m) {
  d3d::CallSetup s;
  s.base = m.base, s.device = kDevice, s.scratch = kScratch, s.stack = kStack, s.rng = &g_rng;
  d3d::g_selftest_memory = m;
  d3d::state::CanonicalCommands(s);
  CHECK(!s.missing.Any());
}

struct Seen {
  bool took = false, same = false, listed = false;  // `listed`: the title's code asked for a list block
  uint32_t at = 0;
};
// One call on both sides, the native on `given`, the title's stand-ins on its own layout `l`.
Seen Compare(const D3dDrawModel& m, const D3dLayout& l, const D3dLayout& given, const Case& c, bool records,
             NativeOf other = nullptr) {
  g_model = &m, g_records = records;
  hx::UseD3dLayout(l);
  const Arguments a = Setup(m, l, c);
  CopyToNative();
  g_title.calls.clear(), g_native.calls.clear();
  PPCContext native{};
  Registers(native, a);
  const std::vector<uint64_t> kept = Kept(native);
  Seen out;
  hx::UseD3dLayout(given);
  out.took = Native(other ? other : m.native, native, records);
  hx::UseD3dLayout(l);
  if (!out.took) {
    out.at = FirstDifference(true);
    out.same = !out.at && g_native.calls.empty() && Kept(native) == kept && native.r3.u64 == a.r3 && native.r4.u64 == a.r4 &&
               native.r5.u64 == a.r5 && native.r6.u64 == a.r6 && native.r7.u64 == a.r7;
  }
  Ctx title{};
  Registers(title, a);
  m.run(title, g_title.memory);
  out.listed = std::any_of(g_title.calls.begin(), g_title.calls.end(), [](const Call& k) { return k.slot == kListBlock; });
  if (!out.took) return out;
  if (records) Canonical(g_title.memory), Canonical(g_native.memory);
  out.at = FirstDifference(false);
  out.same = !out.at && g_title.calls == g_native.calls && Kept(title) == kept && Kept(native) == kept;
  return out;
}

const char* NameOf(DrawKind k) {
  return k == DrawKind::kDrawIndexed ? "DrawIndexedVertices" : k == DrawKind::kDrawVertices ? "DrawVertices" : "SetPredication";
}
void Result(const D3dDrawModel& m, const char* name, uint32_t compared, uint32_t declined, uint32_t different) {
  const std::string verdict = different ? std::to_string(different) + " different" : compared ? "proven" : "not reached";
  std::printf("RESULT|%s|%08X|%s, %s|%u|%u|%s\n", m.title, m.function, NameOf(m.kind), name, compared, declined, verdict.c_str());
}

void Check(const D3dDrawModel& m, const D3dLayout& l) {
  const bool draw = m.kind != DrawKind::kSetPredication;
  for (bool records : {false, true}) {
    uint32_t compared = 0, declined = 0, different = 0, listed = 0;
    for (uint32_t i = 0; i < 20000; ++i) {
      Case c;
      c.room = records || Random(8) != 0;
      const Seen s = Compare(m, l, l, c, records);
      ++(s.took ? compared : declined);
      listed += s.listed;
      if (s.took && s.same) continue;
      if (different++ < 4)
        std::printf("  %s: %s sub_%08X %s: first at %08X, calls %zu / %zu%s\n", s.took ? "different" : "declined", m.title, m.function,
                    records ? "records" : "PM4", s.at, g_title.calls.size(), g_native.calls.size(),
                    g_title.calls == g_native.calls ? "" : " (not the same)");
    }
    Result(m, records ? "records" : "PM4", compared, declined, different);
    CHECK(compared == 20000 && different == 0 && listed == 0);
  }
  if (!draw) return;
  uint32_t left = 0, listed = 0;
  for (uint32_t i = 0; i < 2000; ++i) {
    Case c;
    c.query = true;
    const Seen s = Compare(m, l, l, c, i & 1);
    left += !s.took && s.same, listed += s.listed;
  }
  std::printf("  the predicated-query variant's bit (0x%02X) set: %u of 2000 calls declined, nothing written; the title's code "
              "asked for its list block in %u\n",
              l.query_mask, left, listed);
  CHECK(left == 2000 && listed == 2000);
}

void Control(const D3dDrawModel& m, const D3dLayout& l) {
  // The other titles' bit in this one's place: a draw taken where the title takes its variant, or a predication that puts
  // another bit.
  D3dLayout other = l;
  other.variant |= any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantBits;
  other.query_mask = l.query_mask == 1 ? 2 : 1;
  uint32_t different = 0;
  for (uint32_t i = 0; i < 2000; ++i) {
    Case c;
    c.query = i & 1;
    const Seen s = Compare(m, l, other, c, false);
    different += s.took && !s.same;
  }
  std::printf("  control: the bit 0x%02X in its place: %u of 2000 calls different\n", other.query_mask, different);
  CHECK(different > 0);
  if (m.other) {
    different = 0;
    for (uint32_t i = 0; i < 2000; ++i) different += !Compare(m, l, l, {}, false, m.other).same;
    std::printf("  control: the other titles' build: %u of 2000 calls different\n", different);
    CHECK(different > 0);
    const auto late = std::exchange(dd::g_runtime.flush_late, nullptr);
    const Seen s = Compare(m, l, l, {}, false);
    CHECK(!s.took && s.same);
    dd::g_runtime.flush_late = late;
  }
  // What is not read: declined, nothing written.
  const auto declines = [&](const char* name, auto&& change) {
    D3dLayout unread = l;
    unread.variant |= any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantBits;
    change(unread);
    for (uint32_t i = 0; i < 100; ++i) {
      const Seen s = Compare(m, l, unread, {}, i & 1);
      if (s.took || !s.same) std::printf("  FAILED %s not read: %s\n", name, s.took ? "taken" : "written before it declined");
      CHECK(!s.took && s.same);
      if (s.took || !s.same) break;
    }
  };
  declines("query_mask", [](D3dLayout& u) { u.query_mask = kD3dUnread; });
  declines("query_mask (0)", [](D3dLayout& u) { u.query_mask = 0; });
  declines("tiling_flags", [](D3dLayout& u) { u.tiling_flags = kD3dUnread; });
  if (m.kind == DrawKind::kSetPredication) {
    declines("tiled_mask", [](D3dLayout& u) { u.tiled_mask = kD3dUnread; });
    declines("tiled_match_mask", [](D3dLayout& u) { u.tiled_match_mask = kD3dUnread; });
    declines("no_query_mask", [](D3dLayout& u) { u.no_query_mask = kD3dUnread; });
    declines("query_options_mask", [](D3dLayout& u) { u.query_options_mask = kD3dUnread; });
    declines("query_pending", [](D3dLayout& u) { u.query_pending = kD3dUnread; });
    declines("tiling_bins_set", [](D3dLayout& u) { u.tiling_bins_set = kD3dUnread; });
    if (l.query_options_mask) declines("tiling_options", [](D3dLayout& u) { u.tiling_options = kD3dUnread; });
  } else {
    declines("tiling_pending[0]", [](D3dLayout& u) { u.tiling_pending[0] = kD3dUnread; });
    declines("tiling_pending[1]", [](D3dLayout& u) { u.tiling_pending[1] = kD3dUnread; });
    declines("bool_constants[0]", [](D3dLayout& u) { u.bool_constants[0] = kD3dUnread; });
    if (m.kind == DrawKind::kDrawIndexed) declines("vertex_declaration", [](D3dLayout& u) { u.vertex_declaration = kD3dUnread; });
  }
  std::printf("  the draws' gate before this one (D3dReferenceBits) %s this title\n",
              any360::xdk::D3dReferenceBits(l) ? "takes" : "declines every call of");
  if (l.query_mask == 1) CHECK(!any360::xdk::D3dReferenceBits(l));
}

struct Stats {
  double average = 0, median = 0, low10 = 0, low1 = 0;
};
Stats StatsOf(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  Stats s;
  for (double x : v) s.average += x / double(v.size());
  s.median = v[v.size() / 2], s.low10 = v[v.size() * 9 / 10], s.low1 = v[v.size() * 99 / 100];
  return s;
}
// A fault says which function ran, on which side, and the guest address.
const D3dDrawModel* g_running = nullptr;
const char* volatile g_phase = "";
LONG CALLBACK OnFault(EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD& r = *e->ExceptionRecord;
  if (r.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r.NumberParameters < 2 || !g_running || least_work::g_searching)
    return EXCEPTION_CONTINUE_SEARCH;
  const uint64_t at = r.ExceptionInformation[1], title = at - reinterpret_cast<uintptr_t>(g_title.memory.base),
                 native = at - reinterpret_cast<uintptr_t>(g_native.memory.base);
  const bool on_title = title < 0x100000000ull;
  std::printf("FAULT %s %s sub_%08X %s, %s: %s of guest %08llX in the %s memory\n", g_running->title, g_running->module,
              g_running->function, NameOf(g_running->kind), static_cast<const char*>(g_phase), r.ExceptionInformation[0] ? "write" : "read",
              (unsigned long long)(on_title ? title : native), on_title ? "title's" : native < 0x100000000ull ? "native's" : "host's");
  return EXCEPTION_CONTINUE_SEARCH;
}
// Batches of the title, the native and the title again, one after the other, so that an interrupt falls on any of the
// three: what the title's 1% low differs by from its own second run is the machine's, not the function's.
template <class Own, class Fast>
void Turns(const D3dDrawModel& m, uint32_t cursor, const D3dLayout& l, Own&& own, Fast&& fast) {
  constexpr int kBatch = 64, kBatches = 20000;
  std::vector<double> times[3];
  const auto batch = [&](int k, const Memory& memory, auto&& call) {
    dd::detail::Set32(memory.Host(kDevice + l.command_cursor), cursor);
    const auto from = std::chrono::steady_clock::now();
    for (int i = 0; i < kBatch; ++i) call();
    times[k].push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - from).count() / kBatch);
  };
  for (int b = 0; b < kBatches; ++b) batch(0, g_title.memory, own), batch(1, g_native.memory, fast), batch(2, g_title.memory, own);
  static constexpr const char* kNames[] = {"title", "native", "title again"};
  for (int k = 0; k < 3; ++k) {
    const Stats s = StatsOf(times[k]);
    const auto late = std::count_if(times[k].begin(), times[k].end(), [&](double t) { return (t - s.median) * kBatch > 500; });
    std::printf("  TURNS|%s|%08X|%-11s|%6.2f %6.2f %6.2f %6.2f ns|%lld of %d batches more than 500 ns late|worst %.0f ns late\n", m.title,
                m.function, kNames[k], s.average, s.median, s.low10, s.low1, (long long)late, kBatches,
                (*std::max_element(times[k].begin(), times[k].end()) - s.median) * kBatch);
  }
}
void Bench(const D3dDrawModel& m, const D3dLayout& l, int calls) {
  constexpr int kBatch = 64;
  g_model = &m, g_records = false, g_idle = true;
  hx::UseD3dLayout(l);
  for (bool dirty : {false, true}) {
    Arguments a = Setup(m, l, {});
    if (m.kind != DrawKind::kSetPredication) (m.kind == DrawKind::kDrawIndexed ? a.r7 : a.r6) = 300;
    const uint32_t cursor = At(g_title.memory, kDevice + l.command_cursor);
    const auto run = [&](Side& side, auto&& call) {
      g_phase = &side == &g_title ? "the title's code" : "the native";
      std::vector<double> out;
      for (int done = 0; done < calls; done += kBatch) {
        dd::detail::Set32(side.memory.Host(kDevice + l.command_cursor), cursor);
        const auto from = std::chrono::steady_clock::now();
        for (int i = 0; i < kBatch; ++i) {
          if (m.kind != DrawKind::kSetPredication) {
            for (uint32_t group : {l.float_dirty[0], l.state_dirty, l.fetch_dirty, l.constant_dirty})
              dd::detail::Set64(side.memory.Host(kDevice + group), dirty ? 0x0101010101010101ull : 0);
            dd::detail::Set64(side.memory.Host(kDevice + l.float_dirty[1]), 0);
          }
          call();
        }
        out.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - from).count() / kBatch);
      }
      return StatsOf(out);
    };
    if (m.kind != DrawKind::kSetPredication) {
      for (uint32_t group : {l.float_dirty[0], l.state_dirty, l.fetch_dirty, l.constant_dirty})
        Put64(kDevice + group, dirty ? 0x0101010101010101ull : 0);
      Put64(kDevice + l.float_dirty[1], 0);
    }
    CopyToNative();
    static Arguments least_arguments;
    least_arguments = a;
    const uint32_t escaped = g_escaped;
    const least_work::Work work = least_work::Find(
        g_title.memory, {{kDevice, kDeviceSize, true}, {kScratch, kScratchSize, true}, {kStackLow, kStackSize, false}}, kCommands,
        kScratch + kScratchSize, [](void*) {
          Ctx c{};
          Registers(c, least_arguments);
          g_model->run(c, g_title.memory);
          return c.r3.u64;
        }, nullptr);
    g_escaped = escaped;
    const least_work::Program least(g_title.memory, work);
    CHECK(work.steady && least.Ready());
    Ctx title{};
    PPCContext native{};
    const auto own = [&] { Registers(title, a), m.run(title, g_title.memory); };
    const auto fast = [&] { Registers(native, a), Native(m.native, native, false); };
    run(g_title, own), run(g_native, fast);
    const Stats o = run(g_title, own), n = run(g_native, fast);
    std::printf("  %-16s %-20s %-11s | original %7.1f %7.1f %7.1f %7.1f | Any360 %7.1f %7.1f %7.1f %7.1f | %6.2fx\n", m.title,
                NameOf(m.kind), dirty ? "dirty" : "clean", o.average, o.median, o.low10, o.low1, n.average, n.median, n.low10,
                n.low1, o.median / n.median);
    if (work.steady && least.Ready()) {
      const double alone = least.Fastest();
      std::printf("  LEAST|%s|%08X|%s, %s|read %zu words, %zu loads|written %zu words, %zu stores, %u bytes of PM4|%.2f ns|title "
                  "%.1f ns, at most %.1fx|native %.1f ns, %.1f times the least\n",
                  m.title, m.function, NameOf(m.kind), dirty ? "dirty" : "clean", work.read.size(), work.loads.size(),
                  work.written.size(), work.stores.size(), work.commands, alone, o.median, o.median / alone, n.median, n.median / alone);
      CopyToNative();
      std::memcpy(g_title.memory.Host(kDevice), g_native.memory.Host(kDevice), kDeviceSize);
    }
    if (m.kind == DrawKind::kSetPredication) Turns(m, cursor, l, own, fast);
    if (m.kind == DrawKind::kSetPredication) break;
  }
  g_idle = false;
}

bool Reserve(Memory& m) {
  m = {};
  m.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS));
  if (!m.base) return false;
  for (const Region& r : kRegions)
    if (!VirtualAlloc(m.Host(r.at), r.size, MEM_COMMIT, PAGE_READWRITE)) return false;
  return true;
}
// A title's primitive table ([divisor, overlap] a type), at its address in both spaces.
bool Primitives(uint32_t table) {
  static constexpr uint32_t kTypes[16][2] = {{1, 0}, {1, 0}, {2, 0}, {1, 1}, {3, 0}, {1, 1}, {1, 2}, {1, 0},
                                             {3, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {4, 0}, {1, 0}, {1, 0}};
  for (const Memory& m : {g_title.memory, g_native.memory}) {
    if (!VirtualAlloc(m.Host(table), sizeof kTypes, MEM_COMMIT, PAGE_READWRITE)) return false;
    for (uint32_t t = 0; t < 16; ++t)
      for (uint32_t k : {0u, 1u}) dd::detail::Set32(m.Host(table + 8 * t + 4 * k), kTypes[t][k]);
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::string(argv[1]) == "--bench";
  const bool named = bench && argc > 2 && !std::isdigit(static_cast<unsigned char>(argv[2][0]));
  const int count = bench ? 2 + named : argc;
  const int calls = std::clamp(argc > count ? std::atoi(argv[count]) : 200000, 2560, 4000000);
  const std::string only = named ? argv[2] : argc > 1 && !bench ? argv[1] : "";
  bool here = false;
  for (const char* const* t = kD3dDrawTitles; *t; ++t) here |= only.empty() || only == *t;
  if (!here) {
    std::printf("host_d3d_own_draw_tests: no generated code of %s on this machine\n", only.empty() ? "a title" : only.c_str());
    return 77;
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  AddVectoredExceptionHandler(1, &OnFault);
  REXCVAR_SET(any360_d3d_native_draw_helpers, true);
  if (!Reserve(g_title.memory) || !Reserve(g_native.memory)) {
    std::printf("FAILED the guest memory\n");
    return 1;
  }
  for (uint64_t& v : g_pool) v = g_rng();
  hx::g_memory = g_native.memory;
  dd::Runtime& rt = dd::g_runtime;
  rt.make_room = &NativeHelper<kMakeRoom>, rt.upload_constants = &NativeHelper<kConstants>;
  rt.upload_words = &NativeHelper<kWords>, rt.flush_shaders = &NativeHelper<kShaders>, rt.flush_state = &NativeHelper<kState>;
  rt.flush_misc = &NativeHelper<kMisc>, rt.flush_waits = &NativeHelper<kWaits>;
  rt.flush_late = &NativeHelper<kLate>;
  if (bench) std::printf("ns a call: average, median, 10%% low, 1%% low over batches of 64; %d calls\n", calls);
  uint32_t functions = 0;
  for (const D3dDrawModel* m = kD3dDrawModels; m->title; ++m) {
    if (!only.empty() && only != m->title) continue;
    ++functions;
    g_running = m, g_phase = "the check";
    const D3dLayout& l = LayoutOfTitle(m->title);
    if (m->primitive_table && !Primitives(m->primitive_table)) {
      std::printf("FAILED the primitive table's memory\n");
      return 1;
    }
    rt.primitive_table = m->primitive_table;
    if (bench) {
      Bench(*m, l, calls);
      continue;
    }
    std::printf("%s %s sub_%08X %s\n", m->title, m->module, m->function, NameOf(m->kind));
    Check(*m, l);
    Control(*m, l);
  }
  CHECK(functions > 0 && g_escaped == 0);
  std::printf("host_d3d_own_draw_tests: %u functions, %d failing\n", functions, g_failures);
  return g_failures ? 1 : 0;
}
