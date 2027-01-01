// The shader flush's native (any360/host/d3d_draw.h FlushShaders) against each title's own function, run on the title's
// image and its own layout: its recompiled code and what it calls through tools/ppc_model.py, with the copy into the
// command buffer and the link it alone calls as models of their own, so that each call of them is counted with the
// vertex part's byte 8 (tools/d3d_flush_shaders_models.py; tools/d3d_flush_shaders.py says each title's form).
// Two 4 GB guest spaces from the same bytes, one a side. Compared: the device, the shaders, the patched copies, the
// command buffer (PM4 word for word; Any360's records and the title's PM4 as the list of writes both make), the
// microcode, the stack from r1 up, r3's 64 bits, r1 and r13-r31. A call the native declines must leave all of it
// untouched.
// States: each set of the dirty bits 17-20, byte 8's low bits at 7 or not, a vertex and a pixel shader or none, no patch
// set or a copy cached, still read by the GPU or to be patched again, constant lists or none, shaders that match or not,
// the shader control's event held or not where the title has it.
// Run: host_d3d_flush_shaders_tests <title>[/<module>] check | control | bench [calls] [states]
// check: a line a group, RESULT|title|address|case|compared|declined|verdict; then the copy run directly with the link
// asked for, and the link run directly against the one FlushShaders holds. control: the native given a wrong field of
// the device's layout, a wrong bit or another title's form, each in turn: every one must be seen. bench: ns a call of
// the title's code, of the native and of the least work of that call (d3d_least_work.h), on several states of each kind.
// 77 without the title's code and image on this machine.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "any360/host/d3d_cases.h"
#include "d3d_least_work.h"

namespace {
bool g_escaped = false;
inline void Escape() {
  g_escaped = true;
  least_work::Leave();
}
}  // namespace
#define ANY360_CPU_TRAP(ctx, base, type) Escape()
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) Escape()
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) Escape()
#define ANY360_CPU_MM_LOAD8(base, address) (Escape(), uint8_t(0))
#define ANY360_CPU_MM_LOAD16(base, address) (Escape(), uint16_t(0))
#define ANY360_CPU_MM_LOAD32(base, address) (Escape(), uint32_t(0))
#define ANY360_CPU_MM_LOAD64(base, address) (Escape(), uint64_t(0))
#define ANY360_CPU_MM_STORE8(base, address, value) Escape()
#define ANY360_CPU_MM_STORE16(base, address, value) Escape()
#define ANY360_CPU_MM_STORE32(base, address, value) Escape()
#define ANY360_CPU_MM_STORE64(base, address, value) Escape()
#define ANY360_CPU_CHECK_GLOBAL_LOCK() (Escape(), uint64_t(0))
#define ANY360_CPU_ENTER_GLOBAL_LOCK() Escape()
#define ANY360_CPU_LEAVE_GLOBAL_LOCK() Escape()
#define ANY360_CPU_QUERY_TIMEBASE() (Escape(), uint64_t(0))
#include "any360/xdk/ppc_model.h"
namespace {
void Callee(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory& base, uint32_t address);
}
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) Callee(ctx, base, address)
#include "d3d_flush_shaders_models.h"

namespace {

namespace dd = any360::host::rexglue::d3d_draw;
namespace hx = any360::host::rexglue::xdk;
namespace d3d = any360::host::rexglue::d3d;
namespace xdk = any360::xdk;
using any360::xdk::D3dLayout;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;

struct TitleLayout {
  const char* title;
  D3dLayout layout;
};
// clang-format off
const TitleLayout kTitleLayouts[] = {
#include "d3d_title_binding_layouts.inc"
};
// clang-format on
const D3dFlushShadersModel* g_model = nullptr;
D3dLayout g_layout;  // the title's own

int g_failures = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

constexpr uint32_t kDevice = 0x40010000u, kDeviceSize = 0x8000;
constexpr uint32_t kScratch = 0x40020000u, kScratchSize = 0x40000, kScratchUsed = 0x20000;
constexpr uint32_t kStackLow = 0x40080000u, kStackSize = 0x8000, kStack = kStackLow + 0x6000;
constexpr uint32_t kCode = 0xC0200000u, kCodeSize = 0x4000;  // physical 0x00200000 and, from 0xE01FF000, 0x00200000
constexpr uint32_t kVs = kScratch + 0x2000, kPs = kScratch + 0x5000, kPatch = kScratch + 0x7000,
                   kDone = kScratch + 0x7F00, kWord = kScratch + 0x7F10, kLiterals = kScratch + 0x8000,
                   kCommands = kScratch + 0x10000, kPixelPart = kPs + 0x100 + 40;
struct Region {
  uint32_t at, size;
};
constexpr Region kRegions[] = {{kDevice, kDeviceSize}, {kScratch, kScratchUsed}, {kStackLow, kStackSize}, {kCode, kCodeSize}};

Memory g_title, g_native;
d3d::CallSetup g_setup;
std::mt19937_64 g_rng(0x826C6C48);
std::vector<uint8_t> g_pool(4u << 20);

// What the title's code called, by byte 8 of the vertex part: 7 (nothing to link) or not.
struct Calls {
  uint64_t copies = 0, copies_to_link[2] = {}, links[2] = {};
} g_calls;
bool NoLink(const Memory& m, uint32_t part) { return (m.Host(part + 8)[0] & 7) == 7; }

constexpr size_t kPieces = std::size(D3dFlushShadersModel{}.pieces);
uint32_t g_ran[kPieces] = {};  // the pieces the title's code called since the last flush began
const D3dFlushShadersModel::Piece& PieceOf(std::string_view native) {
  return *std::find_if(std::begin(g_model->pieces), std::end(g_model->pieces), [&](const auto& p) { return native == p.native; });
}

void Callee(Ctx& ctx, const Memory& base, uint32_t address) {
  if (address == g_model->copy_function) {
    ++g_calls.copies;
    if (ctx.r4.u32) ++g_calls.copies_to_link[NoLink(base, ctx.r8.u32)];
  }
  if (address == g_model->link_function) ++g_calls.links[NoLink(base, g_model->link_first == 4 ? ctx.r4.u32 : ctx.r3.u32)];
  for (size_t i = 0; i < kPieces; ++i)
    if (address == g_model->pieces[i].function) return ++g_ran[i], g_model->pieces[i].run(ctx, base);
  Escape();
  ctx.r3.u64 = kCommands;
}

// The title's constant list function as the native calls it, and Any360's as the port binds it.
void TitleConstantList(PPCContext& ctx, uint8_t*) {
  Ctx c{};
  c.r1.u64 = ctx.r1.u64, c.r3.u64 = ctx.r3.u64, c.r4.u64 = ctx.r4.u64, c.r5.u64 = ctx.r5.u64;
  PieceOf("D3D_LoadShaderLiterals").run(c, g_native);
  ctx.r3.u64 = c.r3.u64;
}
bool g_records = false;
void NativeConstantList(PPCContext& ctx, uint8_t* base) {
  if (!dd::ConstantList(ctx, g_native, g_records)) TitleConstantList(ctx, base);
}

struct State {
  uint32_t dirty = 0;  // the bits 17-20
  bool no_link = false, vertex = true, pixel = true, lists = true, mismatch = false;
  enum Patch { kNone, kCached, kBusy, kToPatch } patch = kNone;
  bool long_exports = false;  // the last output written by more instructions than the native keeps of a link
  bool link_path = false;  // set by Setup: the shaders go through a copy in the command buffer
};

uint32_t Random(uint32_t n) { return uint32_t(g_rng() % n); }
uint32_t Get(uint32_t at) { return d3d::state::Get32(g_setup, at); }
void Put(uint32_t at, uint32_t v) { d3d::Put32(g_setup, at, v); }
void PutByte(uint32_t at, uint32_t v) { g_setup.Host(at)[0] = uint8_t(v); }
uint64_t Get64(uint32_t at) { return uint64_t(Get(at)) << 32 | Get(at + 4); }

// One call's bytes on the title's side; r4.
uint64_t Setup(State& s) {
  d3d::g_selftest_memory = g_title;
  for (const Region& r : kRegions)
    std::memcpy(g_title.Host(r.at), g_pool.data() + 16 * Random(uint32_t((g_pool.size() - r.size) / 16)), r.size);
  const D3dLayout& l = g_layout;
  const auto device = [](uint32_t field) { return kDevice + field; };
  const uint32_t cursor = kCommands + 4 * Random(64);
  Put(kScratch, cursor), Put(device(l.command_cursor), cursor);
  Put(device(l.command_limit), kScratch + 0x30000), Put(device(l.command_end), kScratch + 0x2F000);

  const uint32_t data = Random(4) == 0 ? 0xE01FF000u : Random(2) ? 0xA0200000u : 0x40200000u;
  const uint32_t bytes = Random(3) == 0 ? 12 * (1 + Random(20)) + 4 * Random(3) : 0x600u << Random(2);
  Put(kVs + 32, data), Put(kPs + 24, Random(2) ? data : kLiterals);
  Put(kVs + 896, 0x500), Put(kVs + 904, 0xA00), Put(kPs + 64, 0x100);
  Put(kVs + 892, s.lists ? 0x400 - 872 : 0), Put(kPs + 60, s.lists ? 0x300 - 40 : 0);
  d3d::state::ShaderHelper<false>::List(g_setup, g_rng, kVs + 0x400);
  d3d::state::ShaderHelper<false>::List(g_setup, g_rng, kPs + 0x300);
  for (uint32_t entry : {kVs + 0x500, kVs + 0xA00}) Put(entry + 872, 4 * Random(0x100)), Put(entry + 876, bytes);

  const uint32_t which = !s.pixel && (Get(kVs + 872) & 0x20) ? 1 : 0;
  const uint32_t part = kVs + (which ? 0xA00 : 0x500) + 872, indexes = std::min(bytes / 12, 64u);
  d3d::state::PutFetchInputs(g_setup, g_rng, kVs, 1 - which, kPatch, indexes);
  d3d::state::PutFetchInputs(g_setup, g_rng, kVs, which, kPatch, indexes);
  PutByte(part + 8, (Get(part + 8) >> 24 & 0xF8) | (s.no_link ? 7 : Random(7)));
  d3d::state::PutLinkInputs(g_setup, g_rng, part, s.pixel ? kPixelPart : 0, indexes);
  const uint32_t mine = Get(part + 20), theirs = Get(kPixelPart + 20);
  if (const uint32_t outputs = mine >> 5 & 0x1F; s.long_exports && outputs) {
    constexpr uint32_t kLong = dd::detail::LinkEdits::kMost + 28;
    const uint32_t at = part + 4 * (Get(part + 28) + Get(part + 24) + 9 + outputs + 3 * (outputs - 1));
    for (uint32_t k = 0; k < kLong; ++k)
      Put(at + 4 * k, (uint32_t(g_rng()) & 0xFFFFE000u) | (k + 1 == kLong ? 0x1000u : 0) | Random(indexes));
  }
  if (s.pixel && !s.mismatch) Put(kPixelPart + 20, (theirs & ~0x7FFFFu) | (mine & 0x7FFFF));
  if (s.pixel && s.mismatch && !((mine ^ theirs) & 0x7FFFF)) Put(part + 20, mine ^ 0x400);
  if (!s.pixel) Put(part + 20, s.mismatch ? (mine | 1) : (mine & ~0x1Fu));

  Put(device(l.vertex_shader), s.vertex ? kVs : 0), Put(device(l.pixel_shader), s.pixel ? kPs : 0);
  const bool again = Random(4) == 0;  // the last flush linked: shader_flags' shader_flag_mask
  PutByte(device(l.shader_flags), (Random(256) & ~l.shader_flag_mask) | (again ? l.shader_flag_mask : 0));
  PutByte(device(l.tiling_flags), Random(128) | (Random(16) == 0 ? 0x80 : 0));
  s.link_path = s.vertex && (again || s.mismatch);
  if (s.link_path && s.patch == State::kNone) s.patch = State::kCached;

  const uint32_t modes[] = {4, 5, Random(8)}, interpolation = (uint32_t(g_rng()) & ~7u) | modes[Random(3)];
  Put(device(l.depth_control + 32), interpolation);
  if (Random(2)) Put(device(l.shader_interpolation), (interpolation & ~7u) | (Random(2) ? 5 : interpolation & 7));

  const uint32_t now = uint32_t(g_rng());
  Put(device(l.index_buffer), s.patch == State::kNone ? 0 : kPatch);
  Put(device(l.gpu_done_frame), kDone), Put(device(l.resource_fence), now), Put(kDone, now - 100);
  for (uint32_t mask : {kPatch + 36, kPatch + 44}) Put(mask, Get(mask) | 1);
  for (uint32_t copy : {0u, 1u}) {
    const uint32_t e = kVs + 416 * copy, id = Get(kPatch + 48);
    State::Patch as = s.patch;
    if (copy != which) as = Random(8) == 0 ? State::kToPatch : Random(3) == 0 ? State::kBusy : State::kCached;
    const bool state_differs = as > State::kCached && Random(2);
    Put(e + 40, as > State::kCached && !state_differs ? ~id : id);
    d3d::state::Put64(g_setup, e + 48, Get64(device(l.stream_stride)) ^ (g_rng() & ~Get64(kPatch + 32)));
    d3d::state::Put64(g_setup, e + 56, Get64(device(l.stream_stride + 8)) ^ (g_rng() & ~Get64(kPatch + 40)));
    if (state_differs) {
      const uint32_t mask = Random(2) ? 0 : 8;
      d3d::state::Put64(g_setup, e + 48 + mask, ~Get64(device(l.stream_stride + mask)));
    }
    Put(e + 64, as == State::kBusy ? now - Random(100) : as == State::kToPatch ? (Random(2) ? 0 : now - 100 - Random(99)) : uint32_t(g_rng()));
  }
  if (g_model->tail) {
    Put(device(g_model->hold), Random(2) ? 0 : uint32_t(g_rng()) | 1);
    if (g_model->hold_state) Put(device(g_model->hold_state), Random(3));
    Put(device(l.surfaces), Random(16) ? kScratch + 0x7E00 : 0);
    if (Random(16))
      for (uint32_t flags : {kVs + 872, kPs + 40}) Put(flags, Get(flags) & ~0x10u);
  }
  return (g_rng() & ~uint64_t(0x1E0008)) | uint64_t(s.dirty) << 17 | uint64_t(Random(2)) << 3;
}

void CopyToNative() {
  for (const Region& r : kRegions) std::memcpy(g_native.Host(r.at), g_title.Host(r.at), r.size);
}
// The first byte that differs, 0: none.
uint32_t FirstDifference(bool whole_stack) {
  for (Region r : kRegions) {
    if (r.at == kStackLow && !whole_stack) r = {kStack, kStackLow + kStackSize - kStack};
    const uint8_t *a = g_title.Host(r.at), *b = g_native.Host(r.at);
    if (std::memcmp(a, b, r.size) == 0) continue;
    return r.at + uint32_t(std::mismatch(a, a + r.size, b).first - a);
  }
  return 0;
}

template <class C>
void Registers(C& ctx, uint64_t bits) {
  uint64_t v = 0x1111000000000000ull;
  for (auto* r : {&ctx.r13, &ctx.r14, &ctx.r15, &ctx.r16, &ctx.r17, &ctx.r18, &ctx.r19, &ctx.r20, &ctx.r21, &ctx.r22,
                  &ctx.r23, &ctx.r24, &ctx.r25, &ctx.r26, &ctx.r27, &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31})
    r->u64 = v += 0x0001000100010001ull;
  ctx.r1.u64 = kStack, ctx.r3.u64 = kDevice, ctx.r4.u64 = bits;
}
template <class C>
std::vector<uint64_t> Kept(const C& ctx) {
  return {ctx.r1.u64,  ctx.r13.u64, ctx.r14.u64, ctx.r15.u64, ctx.r16.u64, ctx.r17.u64, ctx.r18.u64,
          ctx.r19.u64, ctx.r20.u64, ctx.r21.u64, ctx.r22.u64, ctx.r23.u64, ctx.r24.u64, ctx.r25.u64,
          ctx.r26.u64, ctx.r27.u64, ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64};
}

void Canonical(const Memory& m) {
  d3d::g_selftest_memory = m;
  d3d::state::CanonicalCommands(g_setup);
}

uint32_t WhichOf(const State& s) { return !s.pixel && (Get(kVs + 872) & 0x20) ? 1 : 0; }

enum class Outcome { kSame, kDeclined, kDifferent };
struct Seen {
  uint32_t at = 0;  // the first byte that differs; 0: a register
  uint64_t title_r3 = 0, native_r3 = 0;
};
// One call on both sides, the native `flush` on `layout`. `wrong`: it is not the title's; where the title's own native
// declines, the title's code is not run (it may need memory this test does not give) and a call it takes differs.
Outcome Call(State& s, bool records, const D3dLayout& layout, D3dFlushNative flush, Seen* seen = nullptr,
             bool wrong = false) {
  const uint64_t bits = Setup(s);
  CopyToNative();
  bool declines = false;
  if (wrong) {
    PPCContext right{};
    Registers(right, bits);
    dd::g_runtime.constant_list = &TitleConstantList;
    hx::UseD3dLayout(g_layout);
    declines = !g_model->native(right, g_native.base, g_native, records);
    CopyToNative();
  }
  PPCContext native{};
  Registers(native, bits);
  const std::vector<uint64_t> kept = Kept(native);
  g_records = records;
  dd::g_runtime.constant_list = Random(2) ? &TitleConstantList : &NativeConstantList;
  hx::UseD3dLayout(layout);
  const bool took = flush(native, g_native.base, g_native, records);
  hx::UseD3dLayout(g_layout);
  Seen now;
  now.native_r3 = native.r3.u64;
  if (!took) {
    now.at = FirstDifference(true), now.title_r3 = kDevice;
    if (seen) *seen = now;
    return !now.at && native.r3.u64 == kDevice && native.r4.u64 == bits && Kept(native) == kept ? Outcome::kDeclined
                                                                                              : Outcome::kDifferent;
  }
  if (declines) return Outcome::kDifferent;
  Ctx title{};
  Registers(title, bits);
  g_escaped = false;
  std::fill(std::begin(g_ran), std::end(g_ran), 0u);
  g_model->flush(title, g_title);
  if (records) Canonical(g_title), Canonical(g_native);
  now.at = FirstDifference(false), now.title_r3 = title.r3.u64;
  if (seen) *seen = now;
  const bool same = !g_escaped && !now.at && title.r3.u64 == native.r3.u64 && Kept(title) == kept && Kept(native) == kept;
  return same ? Outcome::kSame : Outcome::kDifferent;
}

template <class F>
void EachState(uint32_t dirty, bool no_link, F&& f) {
  for (uint32_t i = 0; i < 64; ++i) {
    State s;
    s.dirty = dirty, s.no_link = no_link;
    s.pixel = i & 1, s.lists = i & 2, s.mismatch = i & 4, s.patch = State::Patch(i >> 3 & 3);
    s.vertex = !(i & 32) || Random(8) != 0;
    s.long_exports = Random(16) == 0;
    f(s);
  }
}

struct Count {
  uint32_t compared = 0, declined = 0, different = 0;
};
void Result(uint32_t address, const std::string& name, const Count& c) {
  const std::string verdict = c.different ? std::to_string(c.different) + " different" : c.compared ? "proven" : "not reached";
  std::printf("RESULT|%s|%08X|%s|%u|%u|%s\n", g_model->title, address, name.c_str(), c.compared, c.declined, verdict.c_str());
}

constexpr const char* kGroups[] = {"no dirty bit", "bit 17", "bit 18", "bit 19", "bit 20", "several of 17-20"};
uint32_t GroupOf(uint32_t dirty) {
  switch (dirty) {
    case 0: return 0;
    case 1: return 1;
    case 2: return 2;
    case 4: return 3;
    case 8: return 4;
    default: return 5;
  }
}

void CheckFlush(uint32_t rounds) {
  Count all;
  Count pieces[kPieces];  // calls of each, in the flushes compared
  uint32_t long_links = 0;  // calls compared whose link wrote more instructions than the native keeps
  const size_t link = size_t(&PieceOf("D3D_LinkShaders") - g_model->pieces);
  uint32_t shown = 0, paths[4][2] = {};  // calls compared by the patch set's state, through the linked copy or not
  for (bool records : {false, true}) {
    for (bool no_link : {false, true}) {
      Count groups[std::size(kGroups)];
      for (uint32_t dirty = 0; dirty < 16; ++dirty) {
        // As many calls of each bit alone as of the several together.
        const uint32_t times = GroupOf(dirty) == 5 ? rounds : 4 * rounds;
        Count& c = groups[GroupOf(dirty)];
        for (uint32_t t = 0; t < times; ++t)
          EachState(dirty, no_link, [&](State& s) {
            Seen seen;
            const Outcome o = Call(s, records, g_layout, g_model->native, &seen);
            if (o == Outcome::kDeclined) {
              ++c.declined;
              return;
            }
            ++c.compared, ++paths[s.patch][s.link_path];
            long_links += s.long_exports && g_ran[link] && !NoLink(g_title, kVs + (WhichOf(s) ? 0xA00 : 0x500) + 872) &&
                          (Get(kVs + (WhichOf(s) ? 0xA00 : 0x500) + 872 + 20) & 0x403E0u) - 1 < 0x3FFFFu;
            for (size_t i = 0; i < kPieces; ++i) (o == Outcome::kSame ? pieces[i].compared : pieces[i].different) += g_ran[i];
            if (o == Outcome::kSame) return;
            ++c.different;
            if (shown++ < 12)
              std::printf("  different: %s, bits %X, byte 8 %s, vs %d ps %d lists %d mismatch %d patch %d linked %d: first at "
                          "%08X, r3 %016llX / %016llX%s\n",
                          records ? "records" : "PM4", dirty << 17, no_link ? "7" : "other", s.vertex, s.pixel, s.lists,
                          s.mismatch, int(s.patch), s.link_path, seen.at, (unsigned long long)seen.title_r3,
                          (unsigned long long)seen.native_r3, g_escaped ? ", past the model" : "");
          });
      }
      for (uint32_t g = 0; g < std::size(kGroups); ++g) {
        const Count& c = groups[g];
        CHECK(c.compared > 0);
        all.compared += c.compared, all.declined += c.declined, all.different += c.different;
        Result(g_model->function, std::string("FlushShaders ") + (records ? "records" : "PM4") + ", byte 8 " +
                               (no_link ? "at 7" : "not 7") + ", " + kGroups[g], c);
      }
    }
  }
  Result(g_model->function, "FlushShaders, every state", all);
  for (size_t i = 0; i < kPieces; ++i) {
    Result(g_model->pieces[i].function, std::string(g_model->pieces[i].native) + ", its calls in the flushes compared", pieces[i]);
    CHECK(pieces[i].compared > 0);
  }
  g_failures += int(all.different);
  std::printf("  compared: no patch set %u; copy cached %u; copy busy %u; copy to patch, not needed %u; linked copy path %u\n",
              paths[0][0], paths[1][0], paths[2][0], paths[3][0], paths[0][1] + paths[1][1] + paths[2][1] + paths[3][1]);
  std::printf("  compared with an export list longer than the native keeps: %u\n", long_links);
  for (uint32_t p : {0u, 1u, 2u}) CHECK(paths[p][0] > 0);
  CHECK(long_links > 0);
  const Calls& n = g_calls;
  std::printf("  the copy %08X called by %08X %llu times, with the link asked for %llu (byte 8 not 7) and %llu (at 7); it "
              "called the link %08X %llu times (not 7) and %llu (at 7)\n",
              g_model->copy_function, g_model->function, (unsigned long long)n.copies, (unsigned long long)n.copies_to_link[0], (unsigned long long)n.copies_to_link[1],
              g_model->link_function, (unsigned long long)n.links[0], (unsigned long long)n.links[1]);
  CHECK(n.copies > n.copies_to_link[0] + n.copies_to_link[1]);
  CHECK(n.copies_to_link[0] > 0 && n.copies_to_link[1] > 0);
  CHECK(n.links[0] == n.copies_to_link[0] && n.links[1] == (g_model->copy_tests_byte ? 0 : n.copies_to_link[1]));
}

State LinkState(bool no_link) {
  State s;
  s.dirty = 4, s.no_link = no_link, s.mismatch = true, s.pixel = Random(4) != 0, s.patch = State::kCached;
  return s;
}

// The copy itself, the link asked for.
void CheckCopy(uint32_t calls) {
  for (bool no_link : {false, true}) {
    g_calls = {};
    g_escaped = false;
    for (uint32_t i = 0; i < calls; ++i) {
      State s = LinkState(no_link);
      Setup(s);
      const uint32_t which = WhichOf(s);
      Ctx c{};
      Registers(c, 1);
      c.r5.u64 = kVs, c.r6.u64 = kWord, c.r7.u64 = kPatch, c.r8.u64 = kVs + (which ? 0xA00 : 0x500) + 872;
      c.r9.u64 = s.pixel ? kPixelPart : 0, c.r10.u64 = which;
      PieceOf("D3D_CopyPatchedShader").run(c, g_title);
    }
    std::printf("  %08X run directly, link asked for, byte 8 %s: %u calls, %08X called %llu times\n",
                g_model->copy_function, no_link ? "at 7" : "not 7", calls, g_model->link_function, (unsigned long long)(g_calls.links[0] + g_calls.links[1]));
    CHECK(!g_escaped && g_calls.links[no_link] == (no_link && g_model->copy_tests_byte ? 0 : calls) && g_calls.links[!no_link] == 0);
  }
}

// The in-port self-test's case of the title's form (d3d_cases.h ShaderHelper): its inputs on both sides. The title's code
// runs on the calls the native declines too, as it does in a port: none may leave the model.
void CheckCase(uint32_t calls) {
  for (bool records : {false, true}) {
    Count c;
    uint32_t escaped = 0, wrong = 0;
    const D3dFlushShadersModel::Case& k = g_model->cases[records];
    for (uint32_t i = 0; i < calls; ++i) {
      for (const Region& r : kRegions)
        std::memcpy(g_title.Host(r.at), g_pool.data() + 16 * Random(uint32_t((g_pool.size() - r.size) / 16)), r.size);
      d3d::g_selftest_memory = g_title;
      Put(kDevice + g_layout.command_cursor, 0xA0200000u);
      PPCContext native{};
      Registers(native, 0);
      k.setup(g_setup, native);
      CopyToNative();
      const uint64_t bits = native.r4.u64;
      const std::vector<uint64_t> kept = Kept(native);
      g_records = records;
      dd::g_runtime.constant_list = &TitleConstantList;
      if (i % 4 == 0 && g_model->wrong[0].what) {
        PPCContext other = native;
        const bool took = g_model->wrong[0].native(other, g_native.base, g_native, records);
        Ctx title{};
        Registers(title, bits);
        g_model->flush(title, g_title);
        if (records) Canonical(g_title), Canonical(g_native);
        wrong += took && (FirstDifference(false) || title.r3.u64 != other.r3.u64);
        continue;
      }
      d3d::g_selftest_memory = g_native;
      const bool took = k.native(native, g_native.base);
      Ctx title{};
      Registers(title, bits);
      g_escaped = false;
      g_model->flush(title, g_title);
      escaped += g_escaped;
      if (!took) {
        ++c.declined;
        continue;
      }
      if (k.normalize) {
        d3d::g_selftest_memory = g_title, k.normalize(g_setup, native);
        d3d::g_selftest_memory = g_native, k.normalize(g_setup, native);
      }
      ++c.compared;
      c.different += FirstDifference(false) || title.r3.u64 != native.r3.u64 || Kept(title) != kept || Kept(native) != kept;
    }
    Result(g_model->function, std::string("the in-port self-test's case, ") + (records ? "records" : "PM4"), c);
    std::printf("  calls that left the model: %u; with another hold word: %u different\n", escaped, wrong);
    CHECK(!g_setup.missing.Any() && !escaped && c.compared > calls / 2 && c.different == 0);
    CHECK(!g_model->wrong[0].what || wrong > 0);
  }
}

// The natives a title can bind alone, or its self-test runs: D3D_LoadShaderLiterals, as PM4 and as records, and
// D3D_PatchVertexFetches. The control: another input on the native's side.
void CheckAlone(uint32_t calls) {
  const auto one = [&](const char* native, const char* how, bool records, auto&& setup, auto&& call) {
    const auto& piece = PieceOf(native);
    Count c;
    uint32_t wrong = 0;
    g_escaped = false;
    for (uint32_t i = 0; i < calls; ++i) {
      State s = LinkState(false);
      s.lists = true;
      Setup(s);
      PPCContext mine{};
      Registers(mine, 0);
      setup(mine);
      const std::vector<uint64_t> kept = Kept(mine);
      Ctx title{};
      Registers(title, 0);
      title.r3.u64 = mine.r3.u64, title.r4.u64 = mine.r4.u64, title.r5.u64 = mine.r5.u64, title.r6.u64 = mine.r6.u64;
      title.r7.u64 = mine.r7.u64;
      const bool control = i % 8 == 0;
      if (control && std::string_view(native) == "D3D_PatchVertexFetches") mine.r7.u64 ^= 1;
      else if (control) mine.r5.u64 += 4;
      CopyToNative();
      if (!call(mine)) {
        c.declined += !control;
        continue;
      }
      piece.run(title, g_title);
      if (records) Canonical(g_title), Canonical(g_native);
      const bool differs = FirstDifference(false) != 0 || Kept(title) != kept || Kept(mine) != kept;
      if (control) {
        wrong += differs;
        continue;
      }
      ++c.compared, c.different += differs;
    }
    Result(piece.function, std::string(native) + ", called directly" + how, c);
    std::printf("  control: another data base or copy: %u different\n", wrong);
    CHECK(!g_escaped && c.compared > calls / 2 && c.different == 0 && wrong > 0);
  };
  for (bool records : {false, true})
    one("D3D_LoadShaderLiterals", records ? ", records" : ", PM4", records,
        [&](PPCContext& c) {
          const bool pixel = Random(2);
          c.r4.u64 = pixel ? kPs + 40 : kVs + 872, c.r5.u64 = kLiterals;
        },
        [&](PPCContext& c) { return dd::ConstantList(c, g_native, records); });
  one("D3D_PatchVertexFetches", "", false, [&](PPCContext& c) { d3d::state::FetchPatch::Setup(g_setup, c); },
      [&](PPCContext& c) { return dd::PatchVertexFetches(c, g_native); });
}

// The link itself against the one FlushShaders holds, which tests byte 8: in some titles the copy tests it, not the link.
void CheckLink(uint32_t calls) {
  for (bool no_link : {false, true}) {
    Count c;
    g_escaped = false;
    for (uint32_t i = 0; i < calls; ++i) {
      State s = LinkState(no_link);
      Setup(s);
      CopyToNative();
      const uint32_t part = kVs + (WhichOf(s) ? 0xA00 : 0x500) + 872, pixel = s.pixel ? kPixelPart : 0;
      Ctx title{};
      Registers(title, 0);
      const bool device = g_model->link_first == 4;
      title.r3.u64 = kDevice;
      (device ? title.r4 : title.r3).u64 = part, (device ? title.r5 : title.r4).u64 = kCommands;
      (device ? title.r6 : title.r5).u64 = kWord, (device ? title.r7 : title.r6).u64 = pixel;
      PieceOf("D3D_LinkShaders").run(title, g_title);
      uint32_t program = dd::detail::At32(g_native.Host(kWord));
      if (!dd::detail::LinkShaders(g_native, part, kCommands, 0x1000, pixel, program, false)) {
        ++c.declined;
        continue;
      }
      dd::detail::LinkShaders(g_native, part, kCommands, 0x1000, pixel, program, true);
      dd::detail::Set32(g_native.Host(kWord), program);
      ++c.compared, c.different += FirstDifference(false) != 0;
    }
    CHECK(!g_escaped && c.compared > 0);
    Result(g_model->link_function, std::string("the link alone, called directly, byte 8 ") + (no_link ? "at 7" : "not 7"), c);
    if (!no_link || !g_model->copy_tests_byte) g_failures += int(c.different);
  }
}

// The guest address of a fault is printed. In the control a wrong field sends the native to any address: a page of its
// space is given to it at the first touch.
bool g_give_pages = false;
uint32_t g_pages = 0;
LONG CALLBACK OnFault(EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD& r = *e->ExceptionRecord;
  if (r.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r.NumberParameters < 2 || least_work::g_searching) return EXCEPTION_CONTINUE_SEARCH;
  const uint64_t offset = r.ExceptionInformation[1] - reinterpret_cast<uintptr_t>(g_native.base);
  if (offset >= 0x100000000ull || !g_give_pages || g_pages >= 0x20000) {
    std::printf("FAILED fault (%s): native's address %llX, title's %llX\n", r.ExceptionInformation[0] ? "write" : "read",
                (unsigned long long)offset, (unsigned long long)(r.ExceptionInformation[1] - reinterpret_cast<uintptr_t>(g_title.base)));
    std::fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
  }
  ++g_pages;
  return VirtualAlloc(g_native.base + (offset & ~0xFFFull), 0x1000, MEM_COMMIT, PAGE_READWRITE) ? EXCEPTION_CONTINUE_EXECUTION
                                                                                             : EXCEPTION_CONTINUE_SEARCH;
}

struct Field {
  const char* name;
  uint32_t D3dLayout::* field;
};
constexpr Field kFields[] = {
    {"vertex_shader", &D3dLayout::vertex_shader}, {"pixel_shader", &D3dLayout::pixel_shader},
    {"index_buffer", &D3dLayout::index_buffer}, {"stream_stride", &D3dLayout::stream_stride},
    {"shader_stream_stride", &D3dLayout::shader_stream_stride}, {"tiling_flags", &D3dLayout::tiling_flags},
    {"shader_flags", &D3dLayout::shader_flags}, {"depth_flags", &D3dLayout::depth_flags},
    {"depth_control", &D3dLayout::depth_control}, {"color_control", &D3dLayout::color_control},
    {"depth_word", &D3dLayout::depth_word}, {"blend_flags", &D3dLayout::blend_flags},
    {"mirror_2180", &D3dLayout::mirror_2180}, {"shader_interpolation", &D3dLayout::shader_interpolation},
    {"tile_bins", &D3dLayout::tile_bins}, {"resource_fence", &D3dLayout::resource_fence},
    {"gpu_done_frame", &D3dLayout::gpu_done_frame}};
constexpr Field kTailFields[] = {{"query_flags", &D3dLayout::query_flags}, {"tiling_options", &D3dLayout::tiling_options},
                                 {"color_info", &D3dLayout::color_info}, {"surfaces", &D3dLayout::surfaces}};
constexpr Field kMasks[] = {{"shader_flag_mask", &D3dLayout::shader_flag_mask}, {"depth_word_mask", &D3dLayout::depth_word_mask}};
constexpr Field kTailMasks[] = {{"target_format_mask", &D3dLayout::target_format_mask}};

void ControlOne(const char* what, const D3dLayout& layout, D3dFlushNative flush) {
  Count c;
  for (bool records : {false, true})
    for (uint32_t dirty = 0; dirty < 16; ++dirty)
      for (bool no_link : {false, true})
        EachState(dirty, no_link, [&](State& s) {
          const Outcome o = Call(s, records, layout, flush, nullptr, true);
          ++(o == Outcome::kDeclined ? c.declined : c.compared), c.different += o == Outcome::kDifferent;
        });
  std::printf("  control: %-32s %u of %u calls different, %u declined%s\n", what, c.different, c.compared, c.declined,
              c.different ? "" : ": NOT SEEN");
  CHECK(c.different > 0);
}
void Control() {
  g_give_pages = true;
  const auto fields = [](const auto& list) {
    for (const Field& f : list) {
      D3dLayout moved = g_layout;
      moved.*f.field += 8;
      ControlOne((std::string(f.name) + " moved by 8:").c_str(), moved, g_model->native);
    }
  };
  const auto masks = [](const auto& list) {
    for (const Field& f : list) {
      D3dLayout other = g_layout;
      other.*f.field = other.*f.field == 0x02 ? 0x04 : 0x02;
      ControlOne((std::string(f.name) + " another bit:").c_str(), other, g_model->native);
    }
  };
  fields(kFields), masks(kMasks);
  if (g_model->tail) fields(kTailFields), masks(kTailMasks);
  for (const D3dFlushShadersModel::Wrong& w : g_model->wrong)
    if (w.what) ControlOne((std::string("another form, ") + w.what + ":").c_str(), g_layout, w.native);
  Count right;
  for (uint32_t dirty = 0; dirty < 16; ++dirty)
    EachState(dirty, false, [&](State& s) { right.different += Call(s, false, g_layout, g_model->native) == Outcome::kDifferent; });
  std::printf("  control: the right layout and form again: %u different\n", right.different);
  CHECK(right.different == 0);
}

// The title's code, the native and the least work on the same states, all in one loop: the words a call changes outside the
// command buffer put back, the call, the next one. A batch of each in turn, one pair of clock reads a batch, the same
// loop without a call taken off. The bound is the least work's time alone, one call after the other with no word to put
// back: in the loop it overlaps the words put back, and its time there is printed beside.
struct BenchKind {
  const char* name;
  uint32_t dirty;
  bool mismatch;
  State::Patch patch;
};
constexpr BenchKind kBenchKinds[] = {{"no dirty bit", 0, false, State::kCached},
                                     {"shader control", 1, false, State::kCached},
                                     {"both shaders", 12, false, State::kCached},
                                     {"both shaders, copy busy", 12, false, State::kBusy},
                                     {"both shaders, linked", 12, true, State::kCached}};
// The vertex part's lists as a shader has them: each fetch and each export an instruction of its own, in order, the
// microcode long enough for all of them, a control flow and 0 to 127 more. Setup's lists name an instruction more than
// once.
void OwnInstructions() {
  const uint32_t part = kVs + 0x500 + 872, fetches = Get(part + 28), list = part + 4 * (Get(part + 24) + 9),
                 outputs = Get(part + 20) >> 5 & 0x1F;
  uint32_t next = 1;
  const auto name = [&](uint32_t at) { Put(at, (Get(at) & ~0xFFFu) | next++); };
  for (uint32_t k = 0; k < fetches; ++k) name(list + 4 * k);
  for (uint32_t i = 0; i < outputs; ++i)
    for (uint32_t at = list + 4 * (fetches + outputs + 3 * i);; at += 4) {
      name(at);
      if (Get(at) & 0x1000) break;
    }
  Put(kVs + 0x500 + 876, 12 * (next + Random(128)));
}
struct Run {
  uint32_t at;
  std::vector<uint8_t> bytes;
};
// The runs of `words` outside the command buffer, with what `m` holds there.
std::vector<Run> RunsOf(const Memory& m, const std::vector<uint32_t>& words) {
  std::vector<Run> runs;
  for (uint32_t at : words) {
    if (at >= kCommands && at < kScratch + kScratchUsed) continue;
    if (runs.empty() || runs.back().at + runs.back().bytes.size() != at) runs.push_back({at, {}});
    runs.back().bytes.insert(runs.back().bytes.end(), m.Host(at), m.Host(at) + 4);
  }
  return runs;
}
void Bench(int calls, int states) {
  constexpr int kBatch = 256;
  std::printf("%s %08X, ns a call: average, median, 10%% low, 1%% low over batches of %d; %d calls, %d states a kind\n",
              g_model->title, g_model->function, kBatch, calls, states);
  dd::g_runtime.constant_list = &NativeConstantList, g_records = false;
  for (const BenchKind& n : kBenchKinds) {
    double ceiling[2] = {1e30, 0}, gain[2] = {1e30, 0}, gap[2] = {1e30, 0};
    int measured = 0;
    for (int state = 0; state < states; ++state) {
      static uint64_t bits;
      bool found = false;
      for (int tries = 0; tries < 4096 && !found; ++tries) {
        State s;
        s.dirty = n.dirty, s.mismatch = n.mismatch, s.patch = n.patch;
        bits = Setup(s);
        if (s.link_path != n.mismatch) continue;
        OwnInstructions();
        CopyToNative();
        PPCContext c{};
        Registers(c, bits);
        found = g_model->native(c, g_native.base, g_native, false);
      }
      CHECK(found);
      if (!found) continue;
      CopyToNative();
      const uint32_t part = kVs + 0x500 + 872;
      const uint32_t fetches = Get(part + 28), elements = Get(kPatch + 24), dwords = Get(kVs + 0x500 + 876) / 4,
                     outputs = Get(part + 20) >> 5 & 0x1F;
      const least_work::Work work = least_work::Find(
          g_title, {{kDevice, kDeviceSize, true}, {kScratch, kScratchUsed, true}, {kCode, kCodeSize, true}, {kStackLow, kStackSize, false}},
          kCommands, kScratch + kScratchUsed, [](void*) {
            Ctx c{};
            Registers(c, bits);
            g_model->whole(c, g_title);
            return c.r3.u64;
          }, nullptr);
      const least_work::Program least(g_title, work);
      CHECK(work.steady && least.Ready());
      if (!work.steady || !least.Ready()) continue;
      const std::vector<Run> runs = RunsOf(g_title, work.written);
      std::vector<Run> around;  // what the least work's 32-byte stores cover
      for (uint32_t at : work.stores) around.push_back({at, {g_title.Host(at), g_title.Host(at) + 32}});
      Ctx title{};
      PPCContext native{};
      Registers(title, bits), Registers(native, bits);
      g_model->whole(title, g_title), g_model->native(native, g_native.base, g_native, false);
      const uint64_t left = title.r3.u64;
      CHECK(left == native.r3.u64 && !FirstDifference(false));
      uint64_t wrong = 0;
      std::vector<double> times[4];
      const auto batch = [&](int side, const Memory& m, auto&& call) {
        const auto from = std::chrono::steady_clock::now();
        for (int i = 0; i < kBatch; ++i) {
          for (const Run& r : runs) std::memcpy(m.Host(r.at), r.bytes.data(), r.bytes.size());
          call();
        }
        times[side].push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - from).count() / kBatch);
      };
      for (int done = 0; done < calls; done += kBatch) {
        batch(0, g_title, [&] {
          title.r1.u64 = kStack, title.r3.u64 = kDevice, title.r4.u64 = bits;
          g_model->whole(title, g_title);
          wrong += title.r3.u64 != left;
        });
        batch(1, g_native, [&] {
          native.r1.u64 = kStack, native.r3.u64 = kDevice, native.r4.u64 = bits;
          g_model->native(native, g_native.base, g_native, false);
          wrong += native.r3.u64 != left;
        });
        batch(2, g_title, [&] { least(); });
        for (const Run& r : around) std::memcpy(g_title.Host(r.at), r.bytes.data(), r.bytes.size());
        batch(3, g_title, [&] { std::atomic_signal_fence(std::memory_order_seq_cst); });
      }
      for (const Memory& m : {g_title, g_native})
        for (const Run& r : runs) std::memcpy(m.Host(r.at), r.bytes.data(), r.bytes.size());
      title.r3.u64 = native.r3.u64 = kDevice, title.r4.u64 = native.r4.u64 = bits;
      g_model->whole(title, g_title), g_model->native(native, g_native.base, g_native, false);
      CHECK(!wrong && !FirstDifference(false) && title.r3.u64 == left && native.r3.u64 == left);
      const auto stats = [](std::vector<double>& out) {
        std::sort(out.begin(), out.end());
        double sum = 0;
        for (double v : out) sum += v;
        return std::vector<double>{sum / double(out.size()), out[out.size() / 2], out[out.size() * 9 / 10], out[out.size() * 99 / 100]};
      };
      const std::vector<double> own = stats(times[0]), fast = stats(times[1]), there = stats(times[2]), loop = stats(times[3]);
      const std::pair<const char*, const std::vector<double>*> sides[] = {{"title", &own}, {"native", &fast}, {"the least work", &there}, {"the loop alone", &loop}};
      for (const auto& [side, v] : sides)
        std::printf("  %-24s %2d %-16s %8.1f %8.1f %8.1f %8.1f\n", n.name, state, side, (*v)[0], (*v)[1], (*v)[2], (*v)[3]);
      const double alone = least.Fastest(), in_loop = there[1] - loop[1];
      const double title_ns = own[1] - loop[1], native_ns = fast[1] - loop[1];
      std::printf("  LEAST|%s|%08X|%s|%d|%u fetches, %u elements, %u dwords, %u outputs|read %zu words, %zu loads|written %zu words, "
                  "%zu stores, %u bytes of PM4|%.2f ns alone, %.2f in the loop|title %.1f ns, at most %.1fx|native %.1f ns, %.2fx, "
                  "%.1f times the least\n",
                  g_model->title, g_model->function, n.name, state, fetches, elements, dwords, outputs, work.read.size(),
                  work.loads.size(), work.written.size(), work.stores.size(), work.commands, alone, in_loop, title_ns,
                  title_ns / alone, native_ns, title_ns / native_ns, native_ns / alone);
      const auto widen = [](double (&range)[2], double v) { range[0] = std::min(range[0], v), range[1] = std::max(range[1], v); };
      widen(ceiling, title_ns / alone), widen(gain, title_ns / native_ns), widen(gap, native_ns / alone);
      ++measured;
    }
    if (measured)
      std::printf("  RANGE|%s|%08X|%s|%d states|at most %.1f to %.1fx|title / native %.2f to %.2fx|native %.1f to %.1f times the least\n",
                  g_model->title, g_model->function, n.name, measured, ceiling[0], ceiling[1], gain[0], gain[1], gap[0], gap[1]);
  }
}

bool Reserve(Memory& m, const std::vector<uint8_t>& image) {
  m = {};
  m.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS));
  if (!m.base) return false;
  for (const Region& r : {Region{kDevice, kDeviceSize}, Region{kScratch, kScratchSize}, Region{kStackLow, kStackSize},
                          Region{kCode, kCodeSize}, Region{g_model->image_base, uint32_t(image.size())}})
    if (!VirtualAlloc(m.Host(r.at), r.size, MEM_COMMIT, PAGE_READWRITE)) return false;
  std::memcpy(m.Host(g_model->image_base), image.data(), image.size());
  DWORD old;
  return VirtualProtect(m.Host(g_model->image_base), image.size(), PAGE_READONLY, &old) != 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string title = argc > 1 ? argv[1] : "", mode = argc > 2 ? argv[2] : "";
  if (mode != "check" && mode != "control" && mode != "bench") {
    std::printf("host_d3d_flush_shaders_tests <title>[/<module>] check | control | bench [calls] [states]\n");
    return 2;
  }
  for (const D3dFlushShadersModel* m = kD3dFlushShadersModels; m->title; ++m)
    if (title == m->title || title == std::string(m->title) + "/" + m->module) g_model = m;
  std::FILE* file = nullptr;
  if (!g_model || fopen_s(&file, g_model->image, "rb") || !file) {
    std::printf("host_d3d_flush_shaders_tests: no code and image of %s on this machine\n", title.c_str());
    return 77;
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  g_layout = any360::xdk::kD3dReferenceLayout;
  bool layout = title == "crackdown";
  for (const TitleLayout& t : kTitleLayouts)
    if (std::string(g_model->title) == t.title) g_layout = t.layout, layout = true;
  std::vector<uint8_t> image(32u << 20);
  image.resize(std::fread(image.data(), 1, image.size(), file));
  std::fclose(file);
  if (!layout || image.size() < 0x100000 || !Reserve(g_title, image) || !Reserve(g_native, image)) {
    std::printf("FAILED the layout, the image or the guest memory\n");
    return 1;
  }
  for (size_t i = 0; i < g_pool.size(); i += 8) {
    const uint64_t v = g_rng();
    std::memcpy(g_pool.data() + i, &v, 8);
  }
  g_setup.base = g_title.base, g_setup.device = kDevice, g_setup.scratch = kScratch, g_setup.stack = kStack;
  g_setup.rng = &g_rng;
  AddVectoredExceptionHandler(1, &OnFault);
  hx::g_memory = g_native;
  hx::UseD3dLayout(g_layout);
  dd::g_runtime.fetch_swizzles = g_model->swizzles, dd::g_runtime.fetch_sizes = g_model->sizes;
  if (mode == "control") {
    Control();
  } else if (mode == "bench") {
    Bench(std::clamp(argc > 3 ? std::atoi(argv[3]) : 100000, 2560, 4000000), std::clamp(argc > 4 ? std::atoi(argv[4]) : 8, 1, 64));
  } else {
    // The fetches' swizzles, whose bit 0 is the only place the unset halfword the patch reads could show.
    for (uint32_t i = 0; i < 8; ++i) CHECK(!(g_title.Host(g_model->swizzles)[2 * i + 1] & 1));
    CheckFlush(8);
    CheckCopy(2000);
    CheckLink(2000);
    CheckCase(8000);
    CheckAlone(20000);
  }
  CHECK(!g_setup.missing.Any());
  std::printf("host_d3d_flush_shaders_tests %s %s: %d failing\n", title.c_str(), mode.c_str(), g_failures);
  return g_failures ? 1 : 0;
}
