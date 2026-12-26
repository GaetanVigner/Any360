// The self-test's case DrawVerticesUP (d3d_cases.h, DrawUps) on Test Drive Unlimited's own code: DrawVerticesUP 82676C48,
// BeginVertices 82676778, the call through the device's pair (sub_8267F9E8), the two functions the pair may name (the
// ring's sub_8267F7E0, an open segment's sub_82681958) and the ring's wait sub_8267F158, all as models of the title's
// recompiled code (tools/ppc_model.py). The title's device is as its runtime leaves it between two frames: the pair names
// the ring's function and that device, the open segment is a lap ahead of a GPU that has done all it was given.
// - Without the title's pair in the layout (l.allocator), the case takes room in the title's own ring and reaches the
//   runtime's GPU wait: the call returns, is stopped, and the next one runs.
// - With it, no call reaches a wait, both sides are the same and the title's device and ring keep every byte.
// Run: host_d3d_selftest_waits_tests
#include <xmmintrin.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "any360/host/d3d_cases.h"
#include "any360/host/d3d_selftest_call.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace any360::xdk::ppc_model {
struct Ctx;
}
namespace {
void Outside(any360::xdk::ppc_model::Ctx& ctx, uint32_t address);
void ThroughPair(any360::xdk::ppc_model::Ctx& ctx, uint32_t address);
}  // namespace
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) ThroughPair(ctx, target)
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) std::abort()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) Outside(ctx, address)
#include "any360/xdk/ppc_model.h"
#include "tdu_draw_up_model.h"
#include "tdu_d3d_layout.h"

namespace {

namespace d3d = any360::host::rexglue::d3d;
namespace hx = any360::host::rexglue::xdk;
namespace xs = any360::host::rexglue::xdk::d3d_state;
namespace tdu = any360::xdk::reference::tdu_draw_up;
using any360::xdk::ppc_model::Ctx;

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

constexpr uint32_t kDevice = 0x40010000u, kScratch = 0x40100000u, kStack = 0x40200000u;
constexpr uint32_t kTitle = 0x40400000u, kRing = 0x40500000u, kRingBytes = 0x40000, kFences = 0x40600000u;
uint8_t* g_base = nullptr;

void ReserveGuest() {
#ifdef _WIN32
  g_base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_READWRITE));
  const auto commit = [](uint32_t at, uint32_t bytes) { VirtualAlloc(g_base + at, bytes, MEM_COMMIT, PAGE_READWRITE); };
#else
  g_base = static_cast<uint8_t*>(
      mmap(nullptr, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  const auto commit = [](uint32_t at, uint32_t bytes) { mprotect(g_base + at, bytes, PROT_READ | PROT_WRITE); };
#endif
  commit(kDevice, d3d::kDeviceBytes), commit(kScratch, d3d::kScratchBytes), commit(kStack - 0x4000, 0x6000);
  commit(kTitle, d3d::kDeviceBytes), commit(kRing, kRingBytes), commit(kFences, 0x1000);
}
void Put(uint32_t at, uint32_t value) { any360::xdk::detail::Set32(g_base + at, value); }

// The title's functions on the runtime's context.
Ctx ToModel(const PPCContext& c) {
  Ctx m;
#define ANY360_COPY(n) m.r##n.u64 = c.r##n.u64, m.f##n.u64 = c.f##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  m.fpscr.csr = c.fpscr.csr;
  return m;
}
void FromModel(const Ctx& m, PPCContext& c) {
#define ANY360_COPY(n) c.r##n.u64 = m.r##n.u64, c.f##n.u64 = m.f##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  c.fpscr.csr = m.fpscr.csr;
}
void DrawVerticesUp(PPCContext& c, uint8_t*) {
  Ctx m = ToModel(c);
  tdu::sub_82676C48(m, hx::g_memory);
  FromModel(m, c);
}
struct Seen {
  uint32_t ring = 0, segment = 0, steps = 0, room = 0, shaders = 0, blocks = 0, none = 0, other = 0;
};
Seen g_seen;
void BeginVertices(PPCContext& c, uint8_t*) {
  Ctx m = ToModel(c);
  tdu::sub_82676778(m, hx::g_memory);
  FromModel(m, c);
  ++(c.r3.u32 ? g_seen.blocks : g_seen.none);
}
void VertexCopy(PPCContext&, uint8_t*) { std::abort(); }

void ThroughPair(Ctx& ctx, uint32_t address) {
  switch (address) {
    case 0x8267F7E0: ++g_seen.ring; return tdu::sub_8267F7E0(ctx, hx::g_memory);
    case 0x82681958: ++g_seen.segment; return tdu::sub_82681958(ctx, hx::g_memory);
    default: ++g_seen.other, ctx.r3.u64 = 0;
  }
}
// The step's own code while the GPU has not moved: the wait goes on.
void StepGoesOn(PPCContext& c, uint8_t*) { c.r3.u64 = 1; }
void Outside(Ctx& ctx, uint32_t address) {
  switch (address) {
    case 0x826737B8: {
      PPCContext c{};
      ++g_seen.steps;
      hx::D3dGpuWaitStep(c, g_base, &StepGoesOn);
      ctx.r3.u64 = c.r3.u64;
      if (g_seen.steps > 1000000) {
        std::printf("FAILED: a wait that never ends\n");
        std::exit(1);
      }
      return;
    }
    case 0x82673520: case 0x82673550: return;
    case 0x82645BF0:
      std::memcpy(g_base + ctx.r3.u32, g_base + ctx.r4.u32, ctx.r5.u32);
      return;
    case 0x82680758:
      ++g_seen.room;
      ctx.r3.u64 = any360::xdk::detail::At32(g_base + ctx.r3.u32 + tdu_d3d::kLayout.command_cursor);
      return;
    case 0x8268EA38: ++g_seen.shaders; ctx.r3.u64 = 0; return;
    default: ++g_seen.other;
  }
}

// The title's device between two frames (the ring's words as sub_8267F7E0 and sub_8267F158 read them).
void TitleDevice() {
  std::memset(g_base + kTitle, 0, d3d::kDeviceBytes);
  std::memset(g_base + kRing, 0x11, kRingBytes);
  const any360::xdk::D3dLayout& l = tdu_d3d::kLayout;
  Put(kTitle + 13164, 0x8267F7E0u), Put(kTitle + 13168, kTitle);
  Put(kTitle + l.command_cursor, kRing + 0x200), Put(kTitle + l.command_limit, kRing + 0x2000);
  Put(kTitle + l.command_end, kRing + 0x1F00);
  Put(kTitle + 13512, kRing), Put(kTitle + 13516, kRing + kRingBytes), Put(kTitle + 13520, 0x8000);
  Put(kTitle + l.segment_top, 0), Put(kTitle + 13528, 1), Put(kTitle + 13532, kRing), Put(kTitle + 13536, kRing + 0x100);
  Put(kTitle + 13544, 0x100000);
  Put(kTitle + l.gpu_done_frame, kFences);
  Put(kFences, 0), Put(kFences + 4, (kRing + 0x3C000) | 0);
}

struct Played {
  int calls = 0, same = 0, waited = 0;
  std::string line;
  d3d::Result r;
};
// The case as src/d3d_selftest.cpp plays it, on a copy of the title's device; at most `most` calls.
Played Play(int most) {
  d3d::Case c;
  using Kind = d3d::State<xs::DrawVerticesUp, d3d::state::DrawUps>;
  c.name = "DrawVerticesUP", c.original = &DrawVerticesUp, c.native = &Kind::Native, c.setup = &Kind::Setup;
  c.differs = Kind::Differs;
  g_seen = {};
  std::memcpy(g_base + kDevice, g_base + kTitle, d3d::kDeviceBytes);
  std::mt19937_64 rng(0x82676C48);
  d3d::CallSetup s;
  s.base = g_base, s.device = kDevice, s.scratch = kScratch, s.stack = kStack, s.rng = &rng;
  const d3d::CallMemory memory = d3d::MemoryOf(c, s);
  PPCContext seed{};
  seed.fpscr.csr = _mm_getcsr(), seed.r1.u64 = kStack;
  Played p;
  p.r.name = c.name;
  CHECK(d3d::Rehearse(c, s, seed, memory));
  for (; p.calls < most; ++p.calls) {
    for (uint32_t at = 0; at < d3d::kScratchBytes; at += 8) {
      const uint64_t v = rng();
      std::memcpy(g_base + kScratch + at, &v, 8);
    }
    PPCContext call = seed;
    c.setup(s, call);
    call.r1.u64 = kStack;
    const std::vector<uint8_t> before = d3d::Read(memory.restored);
    const d3d::Compared how = d3d::CompareCall(c, s, g_base, memory, call, uint32_t(p.calls), p.r);
    CHECK(d3d::Read(memory.restored) == before);
    p.same += how == d3d::Compared::kSame;
    if (how == d3d::Compared::kWaited) {
      ++p.waited;
      p.line = d3d::WaitedLine(c.name, uint32_t(p.calls), false, s.waited);
      break;
    }
  }
  CHECK(!hx::D3dWatchedWaits().on);
  return p;
}
std::vector<uint8_t> OfTheTitle() { return d3d::Read({{kTitle, d3d::kDeviceBytes}, {kRing, kRingBytes}, {kFences, 0x1000}}); }

}  // namespace

int main() {
  ReserveGuest();
  hx::g_memory.base = g_base, hx::g_memory.physical_offset = 0;
  d3d::g_selftest_memory = hx::g_memory;
  hx::SetD3dLayout(tdu_d3d::kLayout);
  xs::g_begin_vertices = &BeginVertices, xs::g_vertex_copy = &VertexCopy;
  CHECK(xs::g_draw_up_form.end == any360::xdk::D3dDrawUpEnd::kTail);
  CHECK(xs::g_allocator.at == 13164 && xs::g_allocator.segment == 0x82681958u);

  // As before the pair was read.
  const any360::xdk::D3dAllocator pair = xs::g_allocator;
  xs::g_allocator = {};
  TitleDevice();
  const std::vector<uint8_t> title = OfTheTitle();
  Played p = Play(3000);
  std::printf("  without the pair: stopped at call %d; %u calls through the pair, %u to the ring's function; %s", p.calls,
              g_seen.ring + g_seen.segment, g_seen.ring, p.line.c_str());
  CHECK(p.waited == 1 && g_seen.steps == 1 && g_seen.segment == 0 && g_seen.ring > 0);
  CHECK(p.line.find("reached the runtime's GPU wait") != std::string::npos);
  CHECK(OfTheTitle() != title);
  // The next case still runs, and soon stops the same way: the title's ring stays used up.
  p = Play(3000);
  CHECK(p.waited == 1 && p.calls < 100);

  // With it.
  xs::g_allocator = pair;
  TitleDevice();
  const std::vector<uint8_t> whole = OfTheTitle();
  p = Play(3000);
  std::printf("  with the pair: %d calls, %d the same, %llu different, %llu declined, %d waits; blocks given %u, none %u; "
              "room asked %u, shader helper %u\n",
              p.calls, p.same, static_cast<unsigned long long>(p.r.different + p.r.once),
              static_cast<unsigned long long>(p.r.declined), p.waited, g_seen.blocks, g_seen.none, g_seen.room, g_seen.shaders);
  if (!p.r.first_difference.empty()) std::printf("  first: %s\n", p.r.first_difference.c_str());
  CHECK(p.calls == 3000 && p.same == 3000 && p.r.declined == 0 && p.waited == 0 && g_seen.steps == 0);
  CHECK(g_seen.ring == 0 && g_seen.segment > 0 && g_seen.blocks > 0 && g_seen.none > 0);
  CHECK(g_seen.room == 0 && g_seen.shaders == 0 && g_seen.other == 0);
  CHECK(OfTheTitle() == whole);
  std::printf("host_d3d_selftest_waits_tests: %ld checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
