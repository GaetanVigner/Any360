// The D3D self-test's own rules (d3d_selftest_call.h, d3d_case_layout.h, d3d_cases.h, xdk_cases.h):
// - a case whose inputs use a field the title's layout lacks is not run: for each case and each word of the layout, a
//   word that changes the inputs when it moves refuses the case when it is unread; no byte is written outside the
//   self-test's memory (every other page faults) and that memory is put back;
// - a call the two sides leave different is run again: a planted fault counts as different, a byte written once from
//   outside counts apart; declines and allocations are those of the first run;
// - SetRenderState_DepthBias on its real inputs: a call that differs by a signalling NaN's quiet bit alone (the native
//   keeps the input's bits, the translation sets it) is counted as expected; any other difference on such an input, and
//   the quiet bit on another input, as different;
// - a call that reaches the runtime's GPU wait returns, is stopped and leaves the memory as it was, on either side; one
//   that goes back to its wait each time is told apart; a call that does not return is seen from another thread;
// - a runtime that takes room through a pair of the device is given it on the case's device, or refuses the draws'
//   inputs when the pair's function was not read;
// - the physical memory is compared for the cases that say they use it, and left alone for the others;
// - DrawPrimitiveUP's inputs never enter the title's shader or state helper;
// - DrawVerticesUP ends as the title's form says (g_draw_up_form): r3, the tail and its frame, the cursor; no form, no
//   native;
// - the character cases (toupper, tolower, wcschr, wcslen, strrchr, mbtowc) reach the inputs they are for and see a
//   planted fault; mbtowc's runs its native with any360_xdk_unchecked off;
// - each native that names the device starts the self-test, the turn is one thread's and is refused to the same thread
//   without touching the mutex, and the line about a self-test that has not started says why.
// Run: host_d3d_selftest_tests
#include <xmmintrin.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "any360/host/d3d_cases.h"
#include "any360/host/d3d_selftest_call.h"
#include "any360/host/xdk_cases.h"
#include "any360/sys/threading.h"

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

namespace d3d = any360::host::rexglue::d3d;
namespace draw = any360::host::rexglue::d3d_draw;
namespace hx = any360::host::rexglue::xdk;
using any360::xdk::D3dLayout;
using any360::xdk::kD3dUnread;

constexpr uint32_t kDevice = 0x40010000u, kScratch = 0x40100000u, kStack = 0x40200000u;
constexpr uint32_t kPhysicalAddress = 0x00300000u, kPhysical = 0xC0000000u + kPhysicalAddress;
constexpr uint32_t kShader = 0x40300000u;  // a page of the title's own
uint8_t* g_base = nullptr;
// What runs, for a fault's line: the test, the case, the layout's word moved or unread (-1: none).
const char* g_test = "";
const char* g_case = "";
int g_word = -1;
#ifdef _WIN32
LONG WINAPI ReportFault(EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD& r = *e->ExceptionRecord;
  const uint64_t at = r.NumberParameters > 1 ? uint64_t(r.ExceptionInformation[1]) : 0, base = reinterpret_cast<uintptr_t>(g_base);
  std::printf("FAULT %08lX in %s, case %s, word %d, code at image + %llX: ", r.ExceptionCode, g_test, g_case, g_word,
              static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(r.ExceptionAddress) -
                                              reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))));
  if (at - base < (1ull << 32)) std::printf("guest %08llX\n", static_cast<unsigned long long>(at - base));
  else std::printf("host %016llX\n", static_cast<unsigned long long>(at));
  std::fflush(stdout);
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif

// Guest memory: 4 GB reserved; the self-test's memory and one page of the title's writable, the page at 0 readable.
void ReserveGuest() {
#ifdef _WIN32
  g_base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_READWRITE));
  const auto commit = [](uint32_t at, uint32_t bytes, bool write) {
    VirtualAlloc(g_base + at, bytes, MEM_COMMIT, write ? PAGE_READWRITE : PAGE_READONLY);
  };
#else
  g_base = static_cast<uint8_t*>(
      mmap(nullptr, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  const auto commit = [](uint32_t at, uint32_t bytes, bool write) {
    mprotect(g_base + at, bytes, write ? PROT_READ | PROT_WRITE : PROT_READ);
  };
#endif
  commit(0, 0x1000, false);
  commit(kDevice, d3d::kDeviceBytes, true);
  commit(kScratch, d3d::kScratchBytes, true);
  commit(kStack - 0x4000, 0x6000, true);
  commit(kPhysical, d3d::kPhysicalBytes, true);
  commit(kShader, 0x1000, true);
}

std::mt19937_64 g_rng;
d3d::CallSetup NewSetup(bool physical = false) {
  d3d::CallSetup s;
  s.base = g_base, s.device = kDevice, s.scratch = kScratch, s.stack = kStack, s.rng = &g_rng;
  if (physical) s.physical = kPhysical, s.physical_address = kPhysicalAddress;
  return s;
}
PPCContext Seed() {
  PPCContext ctx{};
  ctx.fpscr.csr = _mm_getcsr();
  ctx.r1.u64 = kStack;
  return ctx;
}

// -----------------------------------------------------------------------------------------------------------------
// The layout.

constexpr uint32_t kWords = d3d::kLayoutWords;
uint32_t& WordOf(D3dLayout& l, uint32_t i) { return reinterpret_cast<uint32_t*>(&l)[i]; }

void CheckWords(const d3d::LayoutWord& got, const uint32_t& want) { CHECK(uint32_t(got) == want); }
template <size_t kCount>
void CheckWords(const std::array<d3d::LayoutWord, kCount>& got, const uint32_t (&want)[kCount]) {
  for (size_t i = 0; i < kCount; ++i) CHECK(uint32_t(got[i]) == want[i]);
}
void TestWordsInPlace() {
  D3dLayout l;
  for (uint32_t i = 0; i < kWords; ++i) WordOf(l, i) = 1000 + i;
  l.variant = any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantBits;
  d3d::MissingFields missing;
  const d3d::CaseLayout c(l, missing);
#define CHECK_WORD(name, count) CheckWords(c.name, l.name);
  ANY360_D3D_LAYOUT_WORDS(CHECK_WORD)
#undef CHECK_WORD
  CHECK(!missing.Any() && missing.Names().empty());
  CHECK(uint32_t(c.At(&D3dLayout::mode_control)) == l.mode_control);
  // Each word unread: noted under its own name, read as 0.
  std::set<std::string> names;
  for (uint32_t i = 0; i < kWords; ++i) {
    if (&WordOf(l, i) == &l.variant) continue;
    D3dLayout one = l;
    WordOf(one, i) = kD3dUnread;
    d3d::MissingFields none;
    const d3d::CaseLayout u(one, none);
    CHECK(!none.Any());
    uint32_t sum = 0;
#define READ_WORD(name, count) \
  if constexpr (count == 1) sum |= uint32_t(*reinterpret_cast<const d3d::LayoutWord*>(&u.name)) == kD3dUnread; \
  else for (uint32_t k = 0; k < count; ++k) sum |= uint32_t(reinterpret_cast<const d3d::LayoutWord*>(&u.name)[k]) == kD3dUnread;
    ANY360_D3D_LAYOUT_WORDS(READ_WORD)
#undef READ_WORD
    CHECK(sum == 0 && none.words.count() == 1 && none.words[i]);
    names.insert(none.Names());
  }
  CHECK(names.size() == kWords - 1 && names.count("command_limit") && names.count("tile_lists[1]"));
  // A layout that does not give the flag bytes' bits: they are unread.
  D3dLayout bits;
  bits.variant = any360::xdk::kD3dVariantFields;
  d3d::MissingFields flags;
  const d3d::CaseLayout b(bits, flags);
  CHECK(uint32_t(b.tiling_flags) == bits.tiling_flags && !flags.Any());
  CHECK(uint32_t(b.recording_mask) == 0 && flags.Names() == "recording_mask");
}

struct Inputs {
  const char* name;
  void (*setup)(d3d::CallSetup&, PPCContext&);
  void (*normalize)(d3d::CallSetup&, PPCContext&);
  bool physical;
};
#define INPUTS(...)                                                                                \
  Inputs{#__VA_ARGS__, &d3d::__VA_ARGS__::Setup, d3d::NormalizeOf<d3d::__VA_ARGS__>(), d3d::UsesPhysical<d3d::__VA_ARGS__>()}
const std::vector<Inputs>& AllInputs() {
  static const std::vector<Inputs> all = {
      INPUTS(state::Blend), INPUTS(state::Surfaces<false>), INPUTS(state::Surfaces<true>), INPUTS(state::Viewports<0>),
      INPUTS(state::Viewports<1>), INPUTS(state::Viewports<2>), INPUTS(state::Viewports<3>),
      INPUTS(state::RenderStateFields), INPUTS(state::ClipPlane), INPUTS(state::SamplerStates),
      INPUTS(state::ViewportEnable), INPUTS(state::DepthBias), INPUTS(state::Texture), INPUTS(state::Stream),
      INPUTS(state::SamplerFilter), INPUTS(state::VertexDeclaration), INPUTS(state::Shader<false>),
      INPUTS(state::Shader<true>), INPUTS(state::Begin<false, false>), INPUTS(state::Begin<false, true>),
      INPUTS(state::Begin<true, false>), INPUTS(state::Begin<true, true>), INPUTS(state::DrawIndexed<false>),
      INPUTS(state::DrawIndexed<true>), INPUTS(state::DrawIndexed<false, true>),
      INPUTS(state::DrawIndexed<true, true, false>), INPUTS(state::Predication<true>), INPUTS(state::Queries),
      INPUTS(state::FieldInputs<any360::xdk::d3d_fields::kFillMode>), INPUTS(state::DrawUps),
      INPUTS(state::WindowScissor<true>), INPUTS(state::Query<true>), INPUTS(state::ClearCase<true>),
      INPUTS(state::ClearTargetCase<true>), INPUTS(state::SwapPacketCase<true>), INPUTS(state::FenceCase<true>),
      INPUTS(state::SegmentEndCase<true>), INPUTS(state::ReplayCase<true>), INPUTS(state::ResolveCase<true>),
      INPUTS(state::GroupHelper<true, false>), INPUTS(state::GroupHelper<true, true>), INPUTS(state::StateHelper<true>),
      INPUTS(state::OcclusionHelper<true>), INPUTS(state::FetchPatch), INPUTS(state::ShaderHelper<true>),
      INPUTS(state::ShaderHelperWith<true, 13488, 0>), INPUTS(state::ShaderHelperWith<true, 13504, 13512>),
      INPUTS(state::ConstantListCase<true>), INPUTS(state::ReserveInputs), INPUTS(state::VizQueryInputs<false>),
      INPUTS(state::VizQueryInputs<true>), INPUTS(state::ShaderConstantF4Inputs),
      INPUTS(state::BufferAppend)};
  return all;
}
#undef INPUTS

d3d::Case CaseOf(const Inputs& k) {
  d3d::Case c;
  c.name = k.name, c.setup = k.setup, c.normalize = k.normalize, c.physical = k.physical;
  return c;
}
// The reference's layout with the fields its runtime does not have placed, as a title's own.
D3dLayout WholeLayout() {
  D3dLayout l;
  l.variant = any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantBits;
  l.viz_ids = 0x5000, l.viz_depth = 0x5000, l.viz_used = 0x5200, l.viz_control = 0x5208;
  return l;
}
void ClearDevice() { std::memset(g_base + kDevice, 0, d3d::kDeviceBytes); }
// What the inputs of a few calls leave in the device copy and the registers, on a layout.
uint64_t Drawn(const Inputs& k, const D3dLayout& layout) {
  hx::UseD3dLayout(layout);
  ClearDevice();
  std::memset(g_base + kScratch, 0, d3d::kScratchBytes);
  g_rng.seed(77);
  d3d::CallSetup s = NewSetup(k.physical);
  uint64_t hash = 0;
  for (uint32_t i = 0; i < 16; ++i) {
    PPCContext ctx = Seed();
    s.call = i;
    k.setup(s, ctx);
    for (uint32_t a = 0; a < d3d::kDeviceBytes; a += 8) {
      uint64_t v;
      std::memcpy(&v, g_base + kDevice + a, 8);
      hash = (hash ^ v) * 0x100000001B3ull;
    }
    hash = (hash ^ ctx.r3.u64) * 0x100000001B3ull;
    hash = (hash ^ ctx.r6.u64) * 0x100000001B3ull;
  }
  return hash;
}
bool Runs(const Inputs& k, const D3dLayout& layout, d3d::MissingFields& missing) {
  hx::UseD3dLayout(layout);
  ClearDevice();
  const d3d::Case c = CaseOf(k);
  d3d::CallSetup s = NewSetup(k.physical);
  const d3d::CallMemory memory = d3d::MemoryOf(c, s);
  g_rng.seed(5);
  const std::mt19937_64 rng = g_rng;
  const std::vector<uint8_t> before = d3d::Read(memory.restored);
  const bool runs = d3d::Rehearse(c, s, Seed(), memory);
  CHECK(d3d::Read(memory.restored) == before && g_rng == rng);
  missing = s.missing;
  return runs;
}
void TestMissingFields() {
  int refused = 0;
  for (const Inputs& k : AllInputs()) {
    g_case = k.name, g_word = -1;
    d3d::MissingFields missing;
    const D3dLayout whole = WholeLayout();
    const bool runs = Runs(k, whole, missing);
    if (!runs) std::printf("  %s: %s\n", k.name, missing.Names().c_str());
    CHECK(runs);
    const uint64_t drawn = Drawn(k, whole);
    // The inputs many functions share vary a field only when the layout has it.
    const bool varies = std::string(k.name) == "state::RenderStateFields" || std::string(k.name) == "state::SamplerStates";
    for (uint32_t i = 0; i < kWords; ++i) {
      D3dLayout moved = whole;
      if (&WordOf(moved, i) == &moved.variant) continue;
      g_word = int(i);
      WordOf(moved, i) = 0x7000;
      if (Drawn(k, moved) == drawn) continue;
      D3dLayout unread = whole;
      WordOf(unread, i) = kD3dUnread;
      const bool ran = Runs(k, unread, missing);
      if (varies && ran) {
        CHECK(!missing.Any());
        continue;
      }
      if (ran || !missing.words[i]) std::printf("  %s uses word %u: not refused\n", k.name, i);
      CHECK(!ran && missing.words[i]);
      ++refused;
    }
  }
  std::printf("  %zu cases, %d (case, field) pairs refused\n", AllInputs().size(), refused);
  CHECK(refused > 200);
  // By name.
  const auto lacks = [](const char* name, uint32_t D3dLayout::*field) {
    for (const Inputs& k : AllInputs()) {
      if (std::string(k.name) != name) continue;
      D3dLayout l = WholeLayout();
      l.*field = kD3dUnread;
      d3d::MissingFields missing;
      CHECK(!Runs(k, l, missing));
      return d3d::NotRunLine(name, missing);
    }
    return std::string();
  };
  CHECK(lacks("state::DrawUps", &D3dLayout::shader_stream_stride).find("not run: the title's D3D layout lacks shader_stream_stride\n") !=
        std::string::npos);
  CHECK(lacks("state::DrawUps", &D3dLayout::segment).find("lacks segment\n") != std::string::npos);
  CHECK(lacks("state::ReserveInputs", &D3dLayout::command_limit).find("lacks command_limit\n") != std::string::npos);
  hx::UseD3dLayout(D3dLayout{});
}

// Dirty groups kept elsewhere: the draws' inputs mark them where the title has them; inputs that hold dirty bits as the
// reference has them are refused.
void TestMovedDirty() {
  D3dLayout l = WholeLayout();
  l.variant |= any360::xdk::kD3dVariantDirty;
  l.state_dirty = l.fetch_dirty = l.constant_dirty = kD3dUnread;
  for (uint32_t g = 0; g < any360::xdk::kD3dDirtyGroupCount; ++g)
    l.dirty_word[g] = 0x5400 + 8 * g, l.dirty_top[g] = 63 - g;
  for (const Inputs& k : AllInputs()) {
    const std::string name = g_case = k.name;
    g_word = -1;
    d3d::MissingFields missing;
    if (name == "state::DrawIndexed<false>" || name == "state::DrawIndexed<false, true>" || name == "state::DrawUps") {
      CHECK(Runs(k, l, missing));
      const bool helpers = name == "state::DrawIndexed<false, true>";
      hx::UseD3dLayout(l);
      ClearDevice();
      d3d::CallSetup s = NewSetup();
      std::array<uint64_t, any360::xdk::kD3dDirtyGroupCount> seen{};
      for (int i = 0; i < 400; ++i) {
        PPCContext ctx = Seed();
        k.setup(s, ctx);
        for (uint32_t g = 0; g < seen.size(); ++g) seen[g] |= d3d::state::Get64(s, kDevice + l.dirty_word[g]);
      }
      for (uint32_t g = 0; g < seen.size(); ++g) {
        const uint32_t width = any360::xdk::kD3dDirtyGroups[g].width, top = l.dirty_top[g];
        const uint64_t bits = (~uint64_t(0) >> (64 - width)) << (top + 1 - width);
        const bool helper_only = g == 2 || g == any360::xdk::kD3dStageGroup || g == any360::xdk::kD3dClipPlaneGroup;
        CHECK(seen[g] == (helper_only && !helpers ? 0 : bits));
      }
    } else if (name.rfind("state::ShaderHelper", 0) == 0 || name == "state::StateHelper<true>") {
      CHECK(!Runs(k, l, missing) && missing.moved_dirty);
      CHECK(missing.Names().find("the dirty groups at the reference's places") != std::string::npos);
    }
  }
  // Sonic '06's and Test Drive Unlimited's: the last group's place and the busy bits' unread. DrawVerticesUP's inputs run
  // with no group dirty; those that call the helpers are refused.
  D3dLayout less = l;
  less.dirty_word[10] = less.dirty_top[10] = less.state_busy = kD3dUnread;
  for (const Inputs& k : AllInputs()) {
    d3d::MissingFields missing;
    if (std::string(k.name) == "state::DrawIndexed<false, true>") CHECK(!Runs(k, less, missing));
    if (std::string(k.name) != "state::DrawUps") continue;
    CHECK(Runs(k, less, missing) && !missing.Any());
    ClearDevice();
    d3d::CallSetup s = NewSetup();
    for (int i = 0; i < 100; ++i) {
      for (uint32_t g = 0; g < 10; ++g) d3d::state::Put64(s, kDevice + less.dirty_word[g], ~uint64_t(0));
      PPCContext ctx = Seed();
      k.setup(s, ctx);
      for (uint32_t g = 0; g < 10; ++g) CHECK(d3d::state::Get64(s, kDevice + less.dirty_word[g]) == 0);
    }
  }
  hx::UseD3dLayout(D3dLayout{});
}

// -----------------------------------------------------------------------------------------------------------------
// The compared call.

int g_runs = 0;        // the replacement's runs of the call under way
int g_first = 0, g_last = 0;  // those that leave another byte
int g_declines = 0;    // the run that declines (0: none)
uint32_t g_target = 0;
void Original(PPCContext& ctx, uint8_t* base) {
  base[kScratch + 16] = 0x5A;
  ctx.r3.u64 = 7;
}
bool Replacement(PPCContext& ctx, uint8_t* base) {
  ++g_runs;
  if (g_runs == g_declines || g_declines < 0) {
    if (g_declines == -2) base[g_target] ^= 0xFF;
    if (g_declines == -3) ctx.r4.u64 ^= 1;
    return false;
  }
  Original(ctx, base);
  if (g_runs >= g_first && g_runs <= g_last) base[g_target] ^= 0xFF;
  return true;
}
void NoInputs(d3d::CallSetup&, PPCContext& ctx) { ctx.r3.u64 = 1; }

struct Played {
  d3d::Compared how;
  d3d::Result r;
};
Played Play(uint32_t target, int first, int last, int declines = 0, bool physical = false, const char* name = "planted") {
  g_target = target, g_first = first, g_last = last, g_declines = declines, g_runs = 0;
  d3d::Case c;
  c.name = name, c.original = &Original, c.native = &Replacement, c.setup = &NoInputs, c.physical = physical;
  d3d::CallSetup s = NewSetup(physical);
  const d3d::CallMemory memory = d3d::MemoryOf(c, s);
  std::memset(g_base + kPhysical, 0, d3d::kPhysicalBytes);
  PPCContext call = Seed();
  c.setup(s, call);
  Played p;
  p.r.name = name;
  const std::vector<uint8_t> before = d3d::Read(memory.restored);
  p.how = d3d::CompareCall(c, s, g_base, memory, call, 41, p.r);
  CHECK(d3d::Read(memory.restored) == before);
  return p;
}
void TestCompared() {
  using d3d::Compared;
  Played p = Play(kScratch + 100, 0, -1);
  CHECK(p.how == Compared::kSame && p.r.calls == 1 && p.r.different == 0 && p.r.once == 0 && g_runs == 1);
  CHECK(d3d::ReportLine(p.r).find("different once") == std::string::npos);
  const d3d::Result same = p.r;
  // A fault of the replacement: every run.
  p = Play(kScratch + 100, 1, 1000);
  CHECK(p.how == Compared::kDifferent && p.r.different == 1 && p.r.once == 0 && p.r.calls == 1 && p.r.native_calls == 1);
  CHECK(p.r.first_difference.find("call 41: memory at 40100064") == 0);
  CHECK(p.r.declined == 0 && p.r.native_alloc.count == same.native_alloc.count &&
        p.r.original_alloc.count == same.original_alloc.count);
  CHECK(p.r.own_output.size() == 1 && p.r.mine_output.size() == 1);
  // A fault that comes back in one of the runs again.
  for (int run = 2; run <= 1 + d3d::kReruns; ++run) {
    g_runs = 0;
    p = Play(kScratch + 100, 1, run);
    CHECK(p.how == Compared::kDifferent && p.r.different == 1 && p.r.once == 0);
  }
  // A byte written once, from outside: counted apart, in the report with its address.
  p = Play(kScratch + 100, 1, 1);
  CHECK(p.how == Compared::kOnce && p.r.different == 0 && p.r.once == 1 && g_runs == 1 + d3d::kReruns);
  const std::string line = d3d::ReportLine(p.r);
  CHECK(line.find("0 different, 1 different once, the same when run again;") != std::string::npos);
  CHECK(line.find("first different once: call 41: memory at 40100064") != std::string::npos);
  CHECK(p.r.declined == 0 && p.r.native_calls == 1 && p.r.native_alloc.count == same.native_alloc.count);
  CHECK(line.find("; next:") == std::string::npos);
  // The different calls after the first are listed with their address, kNextListed at most.
  {
    g_target = kScratch + 100, g_first = 1, g_last = 1000, g_declines = 0;
    d3d::Case c;
    c.original = &Original, c.native = &Replacement;
    d3d::CallSetup s = NewSetup();
    d3d::Result r;
    for (uint32_t i = 0; i < 3 + d3d::kNextListed; ++i) {
      g_runs = 0;
      CHECK(d3d::CompareCall(c, s, g_base, d3d::MemoryOf(c, s), Seed(), i, r) == Compared::kDifferent);
    }
    const std::string several = d3d::ReportLine(r);
    CHECK(several.find("first: call 0: memory at 40100064") != std::string::npos);
    CHECK(several.find("; next: call 1 at 40100064, call 2 at 40100064") != std::string::npos);
    CHECK(several.find("call 16 at 40100064\n") != std::string::npos && several.find("call 17") == std::string::npos);
    g_last = 1, g_runs = 0;
    d3d::Result once;
    for (uint32_t i = 0; i < 2; ++i) g_runs = 0, d3d::CompareCall(c, s, g_base, d3d::MemoryOf(c, s), Seed(), i, once);
    CHECK(d3d::ReportLine(once).find("; next: call 1 (once) at 40100064") != std::string::npos);
  }
  // Declined: not compared; every call declined is said.
  p = Play(kScratch + 100, 0, -1, 1);
  CHECK(p.how == Compared::kDeclined && p.r.declined == 1 && p.r.native_calls == 0 && p.r.different == 0);
  CHECK(d3d::ReportLine(p.r).find("nothing compared: every call declined") != std::string::npos);
  // A replacement that declines after it wrote, or after it changed a register of the call.
  CHECK(p.r.declined_dirty == 0 && d3d::ReportLine(p.r).find("DECLINED AFTER WRITING") == std::string::npos);
  p = Play(kScratch + 100, 0, -1, -1);
  CHECK(p.how == Compared::kDeclined && p.r.declined_dirty == 0);
  p = Play(kScratch + 100, 0, -1, -2);
  CHECK(p.how == Compared::kDeclined && p.r.declined == 1 && p.r.declined_dirty == 1);
  CHECK(d3d::ReportLine(p.r).find("1 DECLINED AFTER WRITING (call 41: 1 bytes)") != std::string::npos);
  p = Play(kScratch + 100, 0, -1, -3);
  CHECK(p.r.declined_dirty == 1 && p.r.first_dirty == "call 41: r4");
  // Declined in a run again after a difference: different, the declines' count as it was.
  p = Play(kScratch + 100, 1, 1, 3);
  CHECK(p.how == Compared::kDifferent && p.r.declined == 0);
  // Not run: neither side called.
  {
    d3d::Case c;
    c.original = &Original, c.native = &Replacement;
    d3d::CallSetup s = NewSetup();
    s.missing.words.set(3);
    d3d::Result r;
    g_runs = 0, g_base[kScratch + 16] = 0;
    CHECK(d3d::CompareCall(c, s, g_base, d3d::MemoryOf(c, s), Seed(), 0, r) == Compared::kNotRun);
    CHECK(r.calls == 0 && g_runs == 0 && g_base[kScratch + 16] == 0);
  }
}
// The case's inputs, seed and native, its original played by the native's result with a signalling NaN made quiet, as
// the recompiled lfs / stfs leave it.
enum class Fault { kNone, kNativeBit, kNativeOneWord, kNativeOther, kNativeBoth, kOriginalBit, kOriginalKeeps, kQuietElsewhere };
Fault g_fault = Fault::kNone;
using DepthBiasKind = d3d::State<hx::d3d_state::DepthBias, d3d::state::DepthBias>;
void TranslatedDepthBias(PPCContext& ctx, uint8_t* base) {
  const uint32_t bits = ctx.r4.u32, offsets = kDevice + D3dLayout{}.poly_offset;
  DepthBiasKind::Native(ctx, base);
  if (d3d::SignallingNan(bits) && g_fault != Fault::kOriginalKeeps) {
    for (uint32_t at : {offsets + 4, offsets + 12}) base[at + 1] |= 0x40;
    if (g_fault == Fault::kOriginalBit) base[offsets + 15] ^= 1;
  }
}
bool PlantedDepthBias(PPCContext& ctx, uint8_t* base) {
  const uint32_t bits = ctx.r4.u32, offsets = kDevice + D3dLayout{}.poly_offset;
  if (!DepthBiasKind::Native(ctx, base)) return false;
  if (g_fault == Fault::kQuietElsewhere && !d3d::SignallingNan(bits)) base[offsets + 5] ^= 0x40;
  if (!d3d::SignallingNan(bits)) return true;
  if (g_fault == Fault::kNativeBit) base[offsets + 7] ^= 1;
  if (g_fault == Fault::kNativeOneWord) base[offsets + 5] |= 0x40;
  if (g_fault == Fault::kNativeOther) base[kDevice + D3dLayout{}.mode_control] ^= 1;
  if (g_fault == Fault::kNativeBoth) base[offsets + 7] ^= 1, base[offsets + 15] ^= 1;
  return true;
}
void TestSignallingNan() {
  for (uint32_t bits : {0x7F800001u, 0xFF800001u, 0x7FBFFFFFu}) CHECK(d3d::SignallingNan(bits));
  for (uint32_t bits : {0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFFFFFFFu, 0x00000001u, 0x3F800000u}) CHECK(!d3d::SignallingNan(bits));
  D3dLayout layout;
  layout.zero_float = kShader;
  std::memset(g_base + kShader, 0, 4);
  hx::UseD3dLayout(layout);
  d3d::Case c;
  c.name = "D3DDevice_SetRenderState_DepthBias";
  c.original = &TranslatedDepthBias, c.native = &PlantedDepthBias, c.setup = &DepthBiasKind::Setup;
  c.differs = DepthBiasKind::Differs, c.copied = d3d::CopiedOf<DepthBiasKind>();
  CHECK(c.copied != nullptr && d3d::CopiedOf<d3d::state::ViewportEnable>() == nullptr);
  // The numbers the self-test draws for this case: its seed, the scratch's words before each call's inputs.
  std::mt19937_64 rng;
  rng.seed(0x5EED0000u ^ uint32_t(std::hash<std::string>{}(c.name)));
  std::vector<uint32_t> drawn;
  uint32_t signalling = 0;
  {
    std::mt19937_64 self_test = rng;
    d3d::CallSetup s = NewSetup();
    s.rng = &self_test;
    for (uint32_t i = 0; i < c.calls; ++i) {
      self_test.discard(d3d::kScratchBytes / 8);
      PPCContext call = Seed();
      c.setup(s, call);
      drawn.push_back(call.r4.u32);
      signalling += d3d::SignallingNan(call.r4.u32);
    }
  }
  std::printf("  %s, seed %08X: %u signalling NaNs in %zu calls\n", c.name,
              0x5EED0000u ^ uint32_t(std::hash<std::string>{}(c.name)), signalling, drawn.size());
#ifdef _WIN32
  CHECK(signalling == 232);
#endif
  const auto play = [&](Fault fault) {
    g_fault = fault;
    ClearDevice();
    std::mt19937_64 inputs(99);
    d3d::CallSetup s = NewSetup();
    s.rng = &inputs;
    d3d::Result r;
    r.name = c.name;
    const d3d::CallMemory memory = d3d::MemoryOf(c, s);
    uint32_t nans = 0;
    for (uint32_t i = 0; i < 300; ++i) {
      PPCContext call = Seed();
      c.setup(s, call);
      call.r4.u64 = drawn[i];
      nans += d3d::SignallingNan(drawn[i]);
      d3d::CompareCall(c, s, g_base, memory, call, i, r);
    }
    CHECK(nans > 5 && r.calls == 300 && r.declined == 0 && r.once == 0);
    CHECK(r.different + r.expected >= nans || fault == Fault::kOriginalKeeps);
    return std::pair{r, nans};
  };
  auto [right, nans] = play(Fault::kNone);
  CHECK(right.different == 0 && right.expected == nans);
  CHECK(d3d::ReportLine(right).find("0 different, " + std::to_string(nans) +
                                    " expected (signalling NaN: the console keeps the bits, the translation makes it quiet);") !=
        std::string::npos);
  for (Fault fault : {Fault::kNativeBit, Fault::kNativeOneWord, Fault::kNativeOther, Fault::kNativeBoth, Fault::kOriginalBit}) {
    const auto [r, all] = play(fault);
    CHECK(r.different == all && r.expected == 0);
  }
  // Two sides that keep the bits are the same; the quiet bit on an input that is no signalling NaN is a difference.
  CHECK(play(Fault::kOriginalKeeps).first.expected == 0 && play(Fault::kOriginalKeeps).first.different == 0);
  const auto [elsewhere, few] = play(Fault::kQuietElsewhere);
  CHECK(elsewhere.expected == few && elsewhere.different == 300 - few);
  // Without the rule, each is different.
  c.copied = nullptr;
  const auto [plain, count] = play(Fault::kNone);
  CHECK(plain.different == count && plain.expected == 0);
  g_fault = Fault::kNone;
}
void TestPhysical() {
  using d3d::Compared;
  static_assert(d3d::UsesPhysical<d3d::state::Queries>());
  static_assert(d3d::UsesPhysical<d3d::State<hx::d3d_state::BlendEnable, d3d::state::Queries>>());
  static_assert(!d3d::UsesPhysical<d3d::State<hx::d3d_state::BlendEnable, d3d::state::Blend>>());
  static_assert(!d3d::UsesPhysical<d3d::state::DrawUps>());
  CHECK(Play(kPhysical + 0x240, 1, 1).how == Compared::kSame);
  CHECK(g_base[kPhysical + 0x240] == 0xFF);  // another's byte, left there
  CHECK(Play(kPhysical + 0x240, 1, 1000).how == Compared::kSame);
  CHECK(Play(kPhysical + 0x240, 1, 1000, 0, true).how == Compared::kDifferent);
  CHECK(Play(kPhysical + 0x240, 1, 1, 0, true).how == Compared::kOnce);
}

// -----------------------------------------------------------------------------------------------------------------
// The GPU waits.

int g_steps_left = 0;  // steps the wait would go on for, were it not ended
int g_steps = 0, g_stuck = 0;
void StepGoesOn(PPCContext& c, uint8_t*) {
  ++g_steps;
  c.r3.u64 = g_steps_left > 0 && g_steps_left-- > 0;
}
bool g_wait_in_original = false, g_wait_in_replacement = false;
void WaitLoop() {
  PPCContext c{};
  do hx::D3dGpuWaitStep(c, g_base, &StepGoesOn);
  while (c.r3.u32);
}
void WaitingOriginal(PPCContext& ctx, uint8_t* base) {
  base[kScratch + 16] = 0x5A;
  if (g_wait_in_original) WaitLoop();
  ctx.r3.u64 = 7;
}
bool WaitingReplacement(PPCContext& ctx, uint8_t* base) {
  base[kScratch + 16] = 0x5A;
  if (g_wait_in_replacement) WaitLoop();
  ctx.r3.u64 = 7;
  return true;
}
void TestWaits() {
  using d3d::Compared;
  using Waited = d3d::CallSetup::Waited;
  hx::D3dWaitWatch& watch = hx::D3dWatchedWaits();
  d3d::Case c;
  c.name = "waits", c.original = &WaitingOriginal, c.native = &WaitingReplacement, c.setup = &NoInputs;
  const auto play = [&](bool original, bool replacement, int left, Waited side) {
    g_wait_in_original = original, g_wait_in_replacement = replacement, g_steps_left = left, g_steps = 0;
    d3d::CallSetup s = NewSetup();
    const d3d::CallMemory memory = d3d::MemoryOf(c, s);
    const std::vector<uint8_t> before = d3d::Read(memory.restored);
    PPCContext call = Seed();
    d3d::Result r;
    const Compared how = d3d::CompareCall(c, s, g_base, memory, call, 12, r);
    CHECK(s.waited == side && !watch.on);
    CHECK(d3d::Read(memory.restored) == before);
    if (side != Waited::kNo) CHECK(r.calls == 0 && r.native_calls == 0 && r.different == 0);
    return how;
  };
  CHECK(play(false, false, 1 << 30, Waited::kNo) == Compared::kSame && g_steps == 0);
  CHECK(play(true, false, 1 << 30, Waited::kOriginal) == Compared::kWaited && g_steps == 1);
  CHECK(play(false, true, 1 << 30, Waited::kReplacement) == Compared::kWaited && g_steps == 1);
  CHECK(play(true, true, 1 << 30, Waited::kOriginal) == Compared::kWaited && g_steps == 1);
  CHECK(play(true, true, 0, Waited::kNo) == Compared::kSame && g_steps == 2);  // a wait over at its first step
  CHECK(play(false, false, 1 << 30, Waited::kNo) == Compared::kSame);          // the next case's
  // Outside of the self-test's calls a wait goes on.
  g_steps_left = 3, g_steps = 0;
  WaitLoop();
  CHECK(g_steps == 4 && watch.steps <= 1);
  // A call that goes back to its wait.
  g_stuck = 0;
  watch.stuck = [] { ++g_stuck; };
  {
    const d3d::WatchedWaits waits;
    for (uint32_t i = 0; i < hx::kD3dWaitSteps + 2; ++i) g_steps_left = 1 << 30, WaitLoop();
    CHECK(waits.Reached() && g_stuck == 2);
  }
  watch.stuck = nullptr;
  CHECK(!d3d::WatchedWaits().Reached());
  const std::string line = d3d::WaitedLine("DrawVerticesUP", 217, false, Waited::kOriginal);
  CHECK(line.find("DrawVerticesUP ") == 0 && line.back() == '\n');
  CHECK(line.find("stopped: compared call 217 of the original reached the runtime's GPU wait") != std::string::npos);
  CHECK(d3d::WaitedLine("a", 1, true, Waited::kReplacement).find("timed call 1 of the replacement") != std::string::npos);
  CHECK(d3d::StuckLine("a", true, 3).find("a does not return: it goes back to the runtime's GPU wait") == 0);
  CHECK(d3d::StuckLine("a", false, 3).find("a does not return after 60 s; the self-test ends here, 3 cases") == 0);
  // A look a second: the same call for the whole time, never the time between two calls or many short ones.
  d3d::LongCall one, many, none;
  for (int i = 0; i < 3 * d3d::kSelfTestCallLongest; ++i) {
    CHECK(one.Look(5) == (i >= d3d::kSelfTestCallLongest));
    CHECK(!many.Look(uint64_t(i / 2 + 1)) && !none.Look(0));
  }
  CHECK(!one.Look(6) && !one.Look(0));
}

// -----------------------------------------------------------------------------------------------------------------
// The pair the runtime takes room through.

void TestAllocator() {
  namespace xs = hx::d3d_state;
  using any360::xdk::D3dAllocator;
  any360::xdk::D3dTitleLayout<any360::xdk::kD3dLayoutVersion> title;
  static_cast<D3dLayout&>(title) = WholeLayout();
  title.allocator = {13164, 0x82681958u};
  hx::SetD3dLayout(title);
  CHECK(xs::g_allocator.at == 13164 && xs::g_allocator.segment == 0x82681958u);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  hx::SetD3dLayout(D3dLayout{});
#pragma clang diagnostic pop
  CHECK(xs::g_allocator.at == 0 && xs::g_allocator.segment == 0);
  hx::UseD3dLayout(D3dLayout{});
  constexpr uint32_t kAt = 20480;  // past the reference's fields
  for (void (*const setup)(d3d::CallSetup&, PPCContext&) :
       {&d3d::state::DrawUps::Setup, &d3d::state::Begin<false, false>::Setup, &d3d::state::Begin<false, true>::Setup}) {
    const auto play = [&](D3dAllocator pair, uint32_t function, uint32_t context, bool runs) {
      xs::g_allocator = pair;
      ClearDevice();
      d3d::CallSetup s = NewSetup();
      d3d::Put32(s, kDevice + kAt, 0x8267F7E0u), d3d::Put32(s, kDevice + kAt + 4, 0x7E000000u);
      PPCContext ctx = Seed();
      setup(s, ctx);
      CHECK(d3d::state::Get32(s, kDevice + kAt) == function && d3d::state::Get32(s, kDevice + kAt + 4) == context);
      CHECK(s.missing.Any() == !runs);
      if (!runs) CHECK(s.missing.Names().find("the allocator's function for a segment") != std::string::npos);
    };
    play({}, 0x8267F7E0u, 0x7E000000u, true);
    play({kAt, 0x82681958u}, 0x82681958u, kDevice, true);
    play({kAt, 0}, 0x8267F7E0u, 0x7E000000u, false);
  }
  xs::g_allocator = {};
}

// -----------------------------------------------------------------------------------------------------------------
// DrawPrimitiveUP's and the Begin draws' inputs against the title's helpers.

int g_shader_helper = 0, g_other_helpers = 0;
void ShaderHelper(PPCContext& c, uint8_t*) { ++g_shader_helper, c.r3.u64 = 0; }
void OtherHelper(PPCContext& c, uint8_t*) { ++g_other_helpers, c.r3.u64 = 0; }
void Upload(PPCContext&, uint8_t*) {}
void MakeRoom(PPCContext& c, uint8_t*) { c.r3.u64 = draw::detail::At32(g_base + kDevice + D3dLayout{}.command_cursor); }
void Allocate(PPCContext& c, uint8_t*) { c.r3.u64 = kScratch + 0x3E000; }
void TestHelpersEntered() {
  draw::Runtime& rt = draw::g_runtime;
  rt.make_room = &MakeRoom, rt.allocate = &Allocate, rt.upload_constants = &Upload, rt.upload_words = &Upload;
  rt.flush_shaders = &ShaderHelper, rt.flush_state = &OtherHelper, rt.flush_misc = &OtherHelper;
  rt.flush_waits = &OtherHelper;
  const D3dLayout l{};
  hx::UseD3dLayout(l);
  const auto run = [&](void (*setup)(d3d::CallSetup&, PPCContext&), uint32_t shader_word, bool other_stride) {
    g_shader_helper = g_other_helpers = 0;
    g_rng.seed(9);
    d3d::CallSetup s = NewSetup();
    d3d::Put32(s, kShader + 872, shader_word);
    int drawn = 0;
    for (int i = 0; i < 300; ++i) {
      ClearDevice();
      d3d::Put32(s, kDevice + l.vertex_shader, kShader);
      d3d::Put32(s, kDevice + l.state_busy + 4, 0xFFFF);
      g_base[kDevice + l.shader_stream_stride] = 0xEE;
      PPCContext ctx = Seed();
      setup(s, ctx);
      const uint32_t stride = setup == &d3d::state::DrawUps::Setup ? ctx.r7.u32 : ctx.r6.u32;
      if (setup == &d3d::state::DrawUps::Setup) CHECK(g_base[kDevice + l.shader_stream_stride] == uint8_t(stride / 4));
      if (other_stride) g_base[kDevice + l.shader_stream_stride] = 0xEE;
      ctx.r6.u64 = stride;
      drawn += draw::BeginVertices(ctx, g_base, d3d::SelfTestMemory(), false);
    }
    return drawn;
  };
  CHECK(run(&d3d::state::DrawUps::Setup, 0x10, false) == 300);
  CHECK(g_shader_helper == 0 && g_other_helpers == 0);
  CHECK(run(&d3d::state::DrawUps::Setup, 0, true) == 300);  // the control: another stride does enter it
  CHECK(g_shader_helper == 300);
  CHECK(run(&d3d::state::Begin<false, false>::Setup, 0x10, false) == 300);
  CHECK(g_shader_helper == 0);
  CHECK(run(&d3d::state::Begin<false, false>::Setup, 0, false) == 300);
  CHECK(g_shader_helper == 300);
  rt = {};
}

// -----------------------------------------------------------------------------------------------------------------
// DrawVerticesUP's forms.

constexpr uint32_t kTailFlags = 10808, kDrawBlock = kScratch + 0x20000;
uint32_t g_block = 0, g_tails = 0, g_tail_r1 = 0, g_begins = 0;
uint64_t g_tail_r3 = 0;
void FormBegin(PPCContext& ctx, uint8_t*) {
  ++g_begins;
  ctx.r3.u64 = g_block;
}
void FormTail(PPCContext& ctx, uint8_t* base) {
  ++g_tails, g_tail_r1 = ctx.r1.u32, g_tail_r3 = ctx.r3.u64;
  CHECK(base[kDevice + D3dLayout{}.command_cursor] == 0x12);  // after the cursor's move
  ctx.r3.u64 = 0x77;
}
void TestDrawUpForms() {
  namespace xs = hx::d3d_state;
  using any360::xdk::D3dDrawUp, any360::xdk::D3dDrawUpEnd;
  // From the title's header; a header without it, or an old one: unread; no header: the reference's.
  CHECK(xs::g_draw_up_form.end == D3dDrawUpEnd::kPlain);
  any360::xdk::D3dTitleLayout<any360::xdk::kD3dLayoutVersion> title;
  static_cast<D3dLayout&>(title) = WholeLayout();
  hx::SetD3dLayout(title);
  CHECK(xs::g_draw_up_form.end == D3dDrawUpEnd::kUnread);
  title.draw_up = {D3dDrawUpEnd::kTail, kTailFlags, &FormTail};
  hx::SetD3dLayout(title);
  CHECK(xs::g_draw_up_form.end == D3dDrawUpEnd::kTail && xs::g_draw_up_form.flags == kTailFlags &&
        xs::g_draw_up_form.tail == &FormTail);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  hx::SetD3dLayout(static_cast<const D3dLayout&>(title));
  CHECK(xs::g_draw_up_form.end == D3dDrawUpEnd::kUnread);
  hx::SetD3dLayout(D3dLayout{});
  CHECK(xs::g_draw_up_form.end == D3dDrawUpEnd::kPlain);
#pragma clang diagnostic pop
  const D3dLayout l{};
  hx::UseD3dLayout(l);
  xs::g_begin_vertices = &FormBegin, xs::g_vertex_copy = nullptr;
  const auto draw_up = [&](const D3dDrawUp& form, uint32_t block, uint8_t flags, bool native, uint64_t r3) {
    xs::g_draw_up_form = form;
    ClearDevice();
    d3d::CallSetup s = NewSetup();
    d3d::Put32(s, kDevice + l.begin_end, 0x12345678);
    d3d::Put32(s, kDevice + l.command_cursor, 0xAAAAAAAA);
    g_base[kDevice + kTailFlags] = flags;
    std::memset(g_base + kDrawBlock, 0, 64);
    std::memset(g_base + kScratch + 0x1000, 0x5C, 64);
    g_block = block, g_tails = g_begins = g_tail_r1 = 0, g_tail_r3 = 0;
    PPCContext ctx = Seed();
    ctx.r3.u64 = kDevice, ctx.r4.u64 = 4, ctx.r5.u64 = 3, ctx.r6.u64 = kScratch + 0x1000, ctx.r7.u64 = 16;
    CHECK(xs::DrawVerticesUp::Native(hx::g_memory, ctx) == native);
    CHECK(ctx.r1.u64 == kStack && ctx.r3.u64 == r3 && g_begins == (native ? 1u : 0u));
    const bool drawn = native && block;
    CHECK(d3d::state::Get32(s, kDevice + l.command_cursor) == (drawn ? 0x12345678u : 0xAAAAAAAAu));
    CHECK(g_base[kDrawBlock + 47] == (drawn ? 0x5C : 0) && g_base[kDrawBlock + 48] == 0);
  };
  draw_up(any360::xdk::kD3dReferenceDrawUp, kDrawBlock, 0, false, kDevice);  // no copy set: declined
  xs::g_begin_vertices = nullptr, xs::g_vertex_copy = &FormBegin;
  draw_up(any360::xdk::kD3dReferenceDrawUp, kDrawBlock, 0, false, kDevice);  // no BeginVertices
  xs::g_begin_vertices = &FormBegin;
  xs::g_vertex_copy = &FormBegin;  // set, and never needed: the native copies
  const D3dDrawUp plain = any360::xdk::kD3dReferenceDrawUp, empty{D3dDrawUpEnd::kTail, kTailFlags, nullptr},
                  tail{D3dDrawUpEnd::kTail, kTailFlags, &FormTail};
  for (const uint8_t flags : {uint8_t(0), uint8_t(0x7F), uint8_t(0x80), uint8_t(0xFF)}) {
    const bool ends = !(flags & 0x80);
    draw_up(plain, kDrawBlock, flags, true, kDrawBlock);
    draw_up(empty, kDrawBlock, flags, true, ends ? kDevice : kDrawBlock);
    draw_up(tail, kDrawBlock, flags, true, ends ? 0x77 : kDrawBlock);
    CHECK(g_tails == (ends ? 1u : 0u));
    if (ends) CHECK(g_tail_r1 == kStack - xs::kDrawUpFrame && g_tail_r3 == kDevice);
    for (const D3dDrawUp& form : {plain, empty, tail}) {
      draw_up(form, 0, flags, true, 0);
      CHECK(g_tails == 0);
    }
    draw_up({}, kDrawBlock, flags, false, kDevice);
    draw_up({D3dDrawUpEnd::kTail, kD3dUnread, nullptr}, kDrawBlock, flags, false, kDevice);
  }
  xs::g_begin_vertices = xs::g_vertex_copy = nullptr, xs::g_draw_up_form = any360::xdk::kD3dReferenceDrawUp;
}

// -----------------------------------------------------------------------------------------------------------------
// The character cases.

template <class Kind, any360::host::rexglue::GuestFunction kOriginal, class See>
d3d::Result PlayAll(uint32_t calls, See&& see) {
  d3d::Case c;
  c.name = "characters", c.original = kOriginal, c.native = &Kind::Native, c.setup = &Kind::Setup, c.differs = Kind::Differs;
  g_rng.seed(1234);
  d3d::CallSetup s = NewSetup();
  const d3d::CallMemory memory = d3d::MemoryOf(c, s);
  d3d::Result r;
  for (uint32_t i = 0; i < calls; ++i) {
    PPCContext call = Seed();
    s.call = i;
    c.setup(s, call);
    see(call);
    d3d::CompareCall(c, s, g_base, memory, call, i, r);
  }
  CHECK(r.calls == calls && r.declined == 0 && r.once == 0);
  return r;
}
template <bool kUpper, int kSkipped>
void CharacterModel(PPCContext& ctx, uint8_t*) {
  const int32_t c = ctx.r3.s32;
  const int32_t from = kUpper ? 'a' : 'A';
  if (c >= from && c < from + 26 && c != kSkipped) ctx.r3.u64 = kUpper ? ctx.r3.u64 - 32 : ctx.r3.u64 + 32;
}
template <int kFault>  // 1: the last character missed, 2: the terminator not found, 3: only r4's low byte compared
void WcschrModel(PPCContext& ctx, uint8_t* base) {
  const uint32_t mask = kFault == 3 ? 0xFF : 0xFFFF, wanted = ctx.r4.u32 & mask;
  const auto at = [&](uint32_t i) {
    const uint8_t* p = base + ctx.r3.u32 + 2 * i;
    return uint32_t(p[0]) << 8 | p[1];
  };
  for (uint32_t i = 0;; ++i) {
    const uint32_t c = at(i);
    const bool missed = kFault == 1 && c && !at(i + 1);
    if ((c & mask) == wanted && !missed && !(kFault == 2 && !c)) {
      ctx.r3.u64 += 2 * uint64_t(i);
      return;
    }
    if (!c) break;
  }
  ctx.r3.u64 = 0;
}
void TestCharacters() {
  std::set<int64_t> values;
  bool dirty = false;
  const auto see = [&](const PPCContext& c) {
    if (c.r3.s64 >= -1 && c.r3.s64 <= 255) values.insert(c.r3.s64);
    dirty |= c.r3.u64 >> 32 != 0 && c.r3.u32 - 'a' < 26u;
  };
  const auto nothing = [](const PPCContext&) {};
  CHECK((PlayAll<d3d::CrtToupperCase, &CharacterModel<true, -5>>(1000, see).different == 0));
  CHECK(values.size() == 257 && dirty);
  CHECK((PlayAll<d3d::CrtTolowerCase, &CharacterModel<false, -5>>(1000, nothing).different == 0));
  CHECK((PlayAll<d3d::CrtToupperCase, &CharacterModel<true, 'z'>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtTolowerCase, &CharacterModel<false, 'A'>>(600, nothing).different != 0));
  // wcschr: what each call is, by the string itself.
  int odd = 0, even = 0, empty = 0, zero = 0, absent = 0, first = 0, middle = 0, last = 0, high = 0, dirty_r4 = 0;
  uint32_t longest = 0;
  const auto shape = [&](const PPCContext& c) {
    const auto at = [&](uint32_t i) {
      const uint8_t* p = g_base + c.r3.u32 + 2 * i;
      return uint32_t(p[0]) << 8 | p[1];
    };
    const uint32_t wanted = c.r4.u32 & 0xFFFF;
    uint32_t length = 0, found = UINT32_MAX;
    for (; at(length); ++length) {
      if (at(length) == wanted && found == UINT32_MAX) found = length;
      high += at(length) > 0x7FFF;
    }
    (c.r3.u32 & 1 ? odd : even)++;
    empty += length == 0, zero += wanted == 0, dirty_r4 += c.r4.u32 >> 16 != 0;
    absent += wanted && found == UINT32_MAX, first += found == 0;
    middle += found != UINT32_MAX && found > 0 && found + 1 < length, last += found != UINT32_MAX && found + 1 == length;
    longest = std::max(longest, length);
  };
  CHECK((PlayAll<d3d::CrtWcschrCase, &WcschrModel<0>>(3000, shape).different == 0));
  for (const int n : {odd, even, empty, zero, absent, first, middle, last, high, dirty_r4}) CHECK(n > 50);
  CHECK(longest > 500 && longest <= 600);
  CHECK((PlayAll<d3d::CrtWcschrCase, &WcschrModel<1>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtWcschrCase, &WcschrModel<2>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtWcschrCase, &WcschrModel<3>>(600, nothing).different != 0));
}

template <int kFault>  // 1: two zero bytes across characters end it, 2: a zero low byte ends it, 3: the terminator counted
void WcslenModel(PPCContext& ctx, uint8_t* base) {
  const uint8_t* p = base + ctx.r3.u32;
  uint32_t i = 0;
  while (p[2 * i] | p[2 * i + 1]) {
    if (kFault == 1 && !p[2 * i + 1] && !p[2 * i + 2]) break;
    if (kFault == 2 && !p[2 * i + 1]) break;
    ++i;
  }
  ctx.r3.u64 = i + (kFault == 3);
}
template <int kFault>  // 1: the first occurrence, 2: the terminator not found, 3: only r4's low byte, 4: signed bytes
void StrrchrModel(PPCContext& ctx, uint8_t* base) {
  const uint32_t wanted = kFault == 3 ? ctx.r4.u32 & 0xFF : ctx.r4.u32;
  uint64_t found = 0;
  for (uint32_t i = 0;; ++i) {
    const uint8_t byte = base[ctx.r3.u32 + i];
    const uint32_t c = kFault == 4 ? uint32_t(int32_t(int8_t(byte))) : byte;
    if (c == wanted && !(kFault == 1 && found) && !(kFault == 2 && !c)) found = ctx.r3.u64 + i;
    if (!byte) break;
  }
  ctx.r3.u64 = found;
}
template <int kFault>  // 1: the terminator not stored, 2: 1 for it, 3: the count not looked at, 4: the byte sign-extended
void MbtowcModel(PPCContext& ctx, uint8_t* base) {
  const uint32_t dest = ctx.r3.u32, source = ctx.r4.u32;
  ctx.r3.u64 = 0;
  if (!source || (!ctx.r5.u32 && kFault != 3)) return;
  const uint8_t byte = base[source];
  if (dest && !(kFault == 1 && !byte)) base[dest] = kFault == 4 && byte > 0x7F ? 0xFF : 0, base[dest + 1] = byte;
  ctx.r3.u64 = byte || kFault == 2 ? 1 : 0;
}
void TestStrings() {
  const auto nothing = [](const PPCContext&) {};
  int odd = 0, even = 0, empty = 0, high = 0, across = 0;
  uint32_t longest = 0;
  const auto wide = [&](const PPCContext& c) {
    const uint8_t* p = g_base + c.r3.u32;
    uint32_t length = 0;
    bool pair = false;
    for (; p[2 * length] | p[2 * length + 1]; ++length) {
      high += p[2 * length] > 0x7F;
      pair |= !p[2 * length + 1] && !p[2 * length + 2];
    }
    (c.r3.u32 & 1 ? odd : even)++;
    empty += length == 0, across += pair;
    longest = std::max(longest, length);
  };
  CHECK((PlayAll<d3d::CrtWcslenCase, &WcslenModel<0>>(3000, wide).different == 0));
  for (const int n : {odd, even, empty, high, across}) CHECK(n > 50);
  CHECK(longest > 500 && longest <= 600);
  CHECK((PlayAll<d3d::CrtWcslenCase, &WcslenModel<1>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtWcslenCase, &WcslenModel<2>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtWcslenCase, &WcslenModel<3>>(600, nothing).different != 0));

  int none = 0, zero = 0, absent = 0, above = 0, first = 0, middle = 0, last = 0, twice = 0, past = 0, dirty = 0;
  uint32_t places = 0;
  longest = 0;
  const auto bytes = [&](const PPCContext& c) {
    const uint8_t* p = g_base + c.r3.u32;
    const uint32_t wanted = c.r4.u32;
    uint32_t length = 0, count = 0, at = 0;
    bool low = false;
    for (; p[length]; ++length) {
      if (p[length] == wanted) ++count, at = length;
      low |= p[length] == (wanted & 0xFF);
    }
    places |= 1u << (c.r3.u32 & 15);
    none += length == 0, zero += wanted == 0, dirty += c.r4.u64 >> 32 != 0;
    absent += wanted && wanted < 256 && !count, above += wanted > 255 && low;
    first += count && at == 0, last += count && at + 1 == length, middle += count && at && at + 1 < length;
    twice += count > 1, past += count && wanted > 0x7F;
    longest = std::max(longest, length);
  };
  CHECK((PlayAll<d3d::CrtStrrchrCase, &StrrchrModel<0>>(3000, bytes).different == 0));
  for (const int n : {none, zero, absent, above, first, middle, last, twice, past, dirty}) CHECK(n > 50);
  CHECK(longest > 500 && longest <= 600 && places == 0xFFFF);
  CHECK((PlayAll<d3d::CrtStrrchrCase, &StrrchrModel<1>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtStrrchrCase, &StrrchrModel<2>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtStrrchrCase, &StrrchrModel<3>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtStrrchrCase, &StrrchrModel<4>>(600, nothing).different != 0));

  std::set<uint32_t> values;
  int stored = 0, terminator = 0, no_dest = 0, no_source = 0, no_count = 0;
  const auto character = [&](const PPCContext& c) {
    no_dest += !c.r3.u32, no_source += !c.r4.u32, no_count += !c.r5.u32;
    if (!c.r3.u32 || !c.r4.u32 || !c.r5.u32) return;
    const uint8_t byte = g_base[c.r4.u32];
    values.insert(byte), (byte ? stored : terminator)++;
  };
  const bool unchecked = hx::g_unchecked;
  hx::g_unchecked = false;
  CHECK((PlayAll<d3d::CrtMbtowcCase, &MbtowcModel<0>>(3000, character).different == 0));
  for (const int n : {stored, terminator, no_dest, no_source, no_count}) CHECK(n > 50);
  CHECK(values.size() == 256);
  CHECK((PlayAll<d3d::CrtMbtowcCase, &MbtowcModel<1>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtMbtowcCase, &MbtowcModel<2>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtMbtowcCase, &MbtowcModel<3>>(600, nothing).different != 0));
  CHECK((PlayAll<d3d::CrtMbtowcCase, &MbtowcModel<4>>(600, nothing).different != 0));
  hx::g_unchecked = unchecked;
}

// -----------------------------------------------------------------------------------------------------------------
// The self-test's start.

int g_originals = 0;
void CountOriginal(PPCContext&, uint8_t*) { ++g_originals; }
struct CountingMutex {
  std::mutex mutex;
  int tries = 0;
  bool try_lock() { return ++tries, mutex.try_lock(); }
  void unlock() { mutex.unlock(); }
};
void TestStart() {
  // Off, the first call that names the device turns the count off: the four natives and the state natives' slow path make that call.
  const hx::Mode mode = hx::g_mode;
  hx::g_mode = hx::Mode::kOriginal;
  const auto starts = [&](auto&& call) {
    d3d::g_device_calls_left = 1, g_originals = 0;
    PPCContext ctx = Seed();
    ctx.r3.u64 = kDevice;
    call(ctx);
    CHECK(d3d::g_device_calls_left == -1 && g_originals == 1);
  };
  starts([](PPCContext& ctx) { hx::D3dSetShaderConstants(ctx, g_base, &CountOriginal); });
  starts([](PPCContext& ctx) { hx::D3dEndVertices(ctx, g_base, &CountOriginal, nullptr); });
  starts([](PPCContext& ctx) { hx::D3dDirtyConstants(ctx, g_base, &CountOriginal, 48); });
  starts([](PPCContext& ctx) { hx::D3dDirtyWords(ctx, g_base, &CountOriginal, 48); });
  starts([](PPCContext& ctx) { hx::D3dState<hx::d3d_state::BlendEnable>(ctx, g_base, &CountOriginal); });
  starts([](PPCContext& ctx) { hx::D3dState<hx::d3d_state::ViewportEnable>(ctx, g_base, &CountOriginal); });
  starts([](PPCContext& ctx) {
    hx::D3dState<hx::d3d_state::Field<any360::xdk::d3d_fields::kZFunc>>(ctx, g_base, &CountOriginal);
  });
  // A state native whose r3 is not the device starts nothing.
  {
    d3d::g_device_calls_left = 1, g_originals = 0;
    PPCContext ctx = Seed();
    hx::D3dState<hx::d3d_state::ResourceType>(ctx, g_base, &CountOriginal);
    CHECK(d3d::g_device_calls_left == 1 && g_originals == 1);
    d3d::g_device_calls_left = -1;
  }
  hx::g_mode = mode;

  using Turn = d3d::SelfTestTurn<CountingMutex>;
  CountingMutex mutex;
  const auto other = [&] {
    bool taken = false;
    std::thread([&] { taken = bool(Turn(mutex)); }).join();
    return taken;
  };
  {
    const Turn turn(mutex);
    CHECK(bool(turn) && mutex.tries == 1);
    {
      const Turn again(mutex);
      CHECK(!again && mutex.tries == 1);
    }
    CHECK(!Turn(mutex) && mutex.tries == 1);  // the refused one before it left the turn taken
    CHECK(!other() && mutex.tries == 2);
  }
  CHECK(other() && mutex.tries == 3);
  CHECK(bool(Turn(mutex)) && mutex.tries == 4);

  const std::string never = d3d::WaitingLine(12, false, 2000), few = d3d::WaitingLine(12, true, 2000);
  CHECK(never.find("12 cases") != std::string::npos && never.find("no bound function that can start it") != std::string::npos);
  for (const char* name : {"D3dSetShaderConstants", "D3dEndVertices", "D3dDirtyConstants", "D3dDirtyWords", "D3dState"}) {
    CHECK(never.find(name) != std::string::npos);
  }
  CHECK(few.find("fewer than 2000 calls") != std::string::npos && few.find("no bound function") == std::string::npos);
}

// A case started on one of the title's threads and gone on with on another, while the first is inside one of the title's
// critical sections (its heap's): the calls of the second are not let in.
void TestSliceThread() {
  const any360::sys::Guest g{g_base};
  constexpr uint32_t kFirst = kScratch, kSecond = kScratch + 0x400, kSection = kScratch + 0x800;
  constexpr uint32_t kCurrentThread = 0x100;
  g.Store32(kFirst + kCurrentThread, 0x40001000u);
  g.Store32(kSecond + kCurrentThread, 0x40002000u);
  any360::sys::RtlInitializeCriticalSection(g, kSection);
  PPCContext first = Seed(), second = Seed();
  first.r13.u64 = kFirst, second.r13.u64 = kSecond;
  second.r1.u64 = kStack - 0x100;
  PPCContext seed = first;
  CHECK(any360::sys::RtlTryEnterCriticalSection(g, first.r13.u32, kSection) == 1);
  d3d::RunOnThread(seed, second);
  CHECK(seed.r13.u64 == kSecond && seed.r1.u64 == kStack);
  CHECK(any360::sys::RtlTryEnterCriticalSection(g, seed.r13.u32, kSection) == 0);
  any360::sys::RtlLeaveCriticalSection(g, first.r13.u32, kSection);
  CHECK(any360::sys::RtlTryEnterCriticalSection(g, seed.r13.u32, kSection) == 1);
  any360::sys::RtlLeaveCriticalSection(g, seed.r13.u32, kSection);
  d3d::RunOnThread(seed, first);
  CHECK(seed.r13.u64 == kFirst);
}

}  // namespace

int main() {
  ReserveGuest();
#ifdef _WIN32
  SetUnhandledExceptionFilter(&ReportFault);
#endif
  hx::g_memory.base = g_base;
  hx::g_memory.physical_offset = 0;
  d3d::g_selftest_memory = hx::g_memory;
#define RUN(test) g_test = #test, g_case = "", g_word = -1, test()
  RUN(TestWordsInPlace);
  RUN(TestMissingFields);
  RUN(TestMovedDirty);
  RUN(TestCompared);
  RUN(TestSignallingNan);
  RUN(TestPhysical);
  RUN(TestWaits);
  RUN(TestAllocator);
  RUN(TestHelpersEntered);
  RUN(TestDrawUpForms);
  RUN(TestCharacters);
  RUN(TestStrings);
  RUN(TestStart);
  RUN(TestSliceThread);
#undef RUN
  std::printf("host_d3d_selftest_tests: %ld checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
