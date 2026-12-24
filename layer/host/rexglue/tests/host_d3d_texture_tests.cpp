// D3DDevice_CreateTexture's native (any360/host/xdk_natives.h texture::CreateTexture, any360/xdk/d3d_texture.h)
// against the titles' own functions, end to end through the PowerPC ABI: for each title module whose generated code is
// on this machine, its recompiled CreateTexture with its header function and helpers (tools/d3d_texture_models.py:
// their statements on any360/xdk/ppc_model.h's context) and the native run on two copies of a guest arena from the
// same registers, with stand-ins for what both call (the title's allocator, its free, Crackdown's scoped free), which
// store frames as the titles' do and log each call's registers. Compared: every byte of the arena (the header, the
// texel bits table, CreateTexture's own frame and everything above it) except the dead frames of the calls below it,
// r1, r3, r12, lr, r13, r14-r31, and every call with its arguments, stack pointer and return address (the sizes and
// attributes the allocator is asked for). Inputs: every type (2D, volume, cube, array, line, and types the function
// does not handle), sizes around every power of two and random ones, every level count, usages, formats with their
// flag bits, tables of every texel size, a refused header, base or mip allocation. Then the handlers: native with
// any360_xdk_unchecked, the title's own code without, and the verify mode (0 different on the title's result, 1 on a
// wrong one).
// Run: host_d3d_texture_tests [--bench [calls] [label]]: then, per title module, a call of the title's code, of the
// native and of the bound (the three allocator calls with the guest bytes every implementation writes: the register
// save, the frame's words, the header filled from a layout computed beforehand), each run's average, median, 10% and 1% lows (over
// batches of 256 calls), the process CPU%, and the native's host bytes and allocations a call. Capped at `calls` a
// variant a run and 50 s of wall clock in all.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

#include "any360/host/xdk_natives.h"
#include "any360/sys/alloc_meter.h"
#include "any360/xdk/ppc_model.h"

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

using namespace any360::host::rexglue::xdk;
namespace ax = any360::xdk;
using any360::xdk::ppc_model::Ctx;

// The arena: 4 MB from the table's megabyte (the table, the stack, the header pool). Texture memory is handed out
// above it and never touched.
constexpr uint32_t kSize = 0x400000u;
constexpr uint32_t kStackOffset = 0x200000u, kHeaderOffset = 0x300000u, kTextureMemory = 0xA0000000u;
uint32_t g_arena = 0;

struct Side {
  std::vector<uint8_t> arena = std::vector<uint8_t>(kSize);
  ax::Memory memory;
  std::vector<uint32_t> log;
  uint32_t next_header = 0, next_memory = kTextureMemory;
  int calls = 0, fail_call = -1;
  bool logging = true;
};
Side g_sides[2];
Side* g_side = &g_sides[0];

void Put32(Side& s, uint32_t at, uint32_t v) { ax::detail::StoreBig32(s.memory, at, v); }
uint32_t Get32(Side& s, uint32_t at) { return ax::detail::GuestWord(s.memory, at); }
void Put64(Side& s, uint32_t at, uint64_t v) {
  Put32(s, at, uint32_t(v >> 32));
  Put32(s, at + 4, uint32_t(v));
}

// The allocator: r28-r31 and the return address saved, the back chain, then a header from the pool (the header's
// attributes) or texture memory, 4 KB aligned; 0 for the call the test refuses.
template <typename C>
[[gnu::noinline]] void Alloc(C& ctx) {
  Side& s = *g_side;
  const uint32_t r1 = ctx.r1.u32;
  const uint64_t saved[4] = {ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64};
  for (int i = 0; i < 4; ++i) Put64(s, r1 - 40 + 8 * i, saved[i]);
  Put32(s, r1 - 8, uint32_t(ctx.lr));
  Put32(s, r1 - 128, r1);
  if (s.logging) s.log.insert(s.log.end(), {1, ctx.r3.u32, ctx.r4.u32, r1, uint32_t(ctx.lr)});
  if (s.calls++ == s.fail_call) {
    ctx.r3.u64 = 0;
    return;
  }
  if (ctx.r4.u32 == ax::kD3dTextureHeaderAttributes) {
    ctx.r3.u64 = s.next_header;
    s.next_header += 64;
    return;
  }
  ctx.r3.u64 = s.next_memory;
  s.next_memory += (ctx.r3.u32 + 4095u) & ~4095u;
}
template <typename C>
[[gnu::noinline]] void Free(C& ctx) {
  Side& s = *g_side;
  const uint32_t r1 = ctx.r1.u32;
  Put32(s, r1 - 8, uint32_t(ctx.lr));
  Put64(s, r1 - 16, ctx.r31.u64);
  Put32(s, r1 - 112, r1);
  if (s.logging) s.log.insert(s.log.end(), {2, ctx.r3.u32, ctx.r4.u32, r1, uint32_t(ctx.lr)});
}
// Crackdown's scoped free: the object (r3) given the pointer (r4) and its flag (r5), then released.
template <typename C>
[[gnu::noinline]] void ScopePut(C& ctx) {
  Side& s = *g_side;
  Put32(s, ctx.r3.u32, ctx.r4.u32);
  Put32(s, ctx.r3.u32 + 4, ctx.r5.u32);
  Put32(s, ctx.r1.u32 - 8, uint32_t(ctx.lr));
  if (s.logging) s.log.insert(s.log.end(), {3, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r1.u32, uint32_t(ctx.lr)});
}
template <typename C>
[[gnu::noinline]] void ScopeEnd(C& ctx) {
  Side& s = *g_side;
  Put32(s, ctx.r3.u32 + 8, 0xEEEEEEEEu);
  Put32(s, ctx.r1.u32 - 8, uint32_t(ctx.lr));
  if (s.logging) s.log.insert(s.log.end(), {4, ctx.r3.u32, ctx.r1.u32, uint32_t(ctx.lr)});
}

uint32_t g_alloc = 0, g_free = 0, g_scope_put = 0, g_scope_end = 0;
void External(Ctx& ctx, uint32_t address) {
  if (address == g_alloc) return Alloc(ctx);
  if (g_scope_put && address == g_scope_put) return ScopePut(ctx);
  if (g_scope_end && address == g_scope_end) return ScopeEnd(ctx);
  if (g_free && address == g_free) return Free(ctx);
  std::abort();
}
const char* g_where = "";
uint64_t g_trap_regs[8] = {};
[[noreturn]] void Trap(int line) {
  std::printf("FAILED: the title's code trapped (model line %d, %s; r3 %08llX r4 %08llX r5 %08llX r6 %08llX r7 %08llX r8 %08llX r10 %08llX)\n",
              line, g_where, (unsigned long long)g_trap_regs[0], (unsigned long long)g_trap_regs[1],
              (unsigned long long)g_trap_regs[2], (unsigned long long)g_trap_regs[3], (unsigned long long)g_trap_regs[4],
              (unsigned long long)g_trap_regs[5], (unsigned long long)g_trap_regs[6]);
  std::exit(2);
}

}  // namespace

#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) External(ctx, address)
#define ANY360_CPU_TRAP(ctx, base, type) Trap(__LINE__)
#include "d3d_texture_models.h"

namespace {

const D3dTextureModel* g_model = nullptr;

void AllocNative(PPCContext& ctx, uint8_t*) { Alloc(ctx); }
void FreeNative(PPCContext& ctx, uint8_t*) { Free(ctx); }
void ScopePutNative(PPCContext& ctx, uint8_t*) { ScopePut(ctx); }
void ScopeEndNative(PPCContext& ctx, uint8_t*) { ScopeEnd(ctx); }
int g_header_calls = 0;
void HeaderUnused(PPCContext& ctx, uint8_t*) {
  ++g_header_calls;
  ctx.r3.u64 = 0;
}

D3dTextureBuild BuildOf(const D3dTextureModel& m) {
  return {&AllocNative,
          m.free ? &FreeNative : nullptr,
          m.scope_put ? &ScopePutNative : nullptr,
          m.scope_end ? &ScopeEndNative : nullptr,
          &HeaderUnused,
          m.function,
          m.frame,
          m.table,
          m.scope_object,
          m.header_alloc,
          m.base_alloc,
          m.mip_alloc,
          m.header_call,
          {m.first_free[0], m.first_free[1]},
          {m.second_free[0], m.second_free[1]},
          m.header_free_tag,
          m.memory_free_tag,
          m.line_as_2d};
}

void ToCtx(const PPCContext& p, Ctx& c) {
#define ANY360_COPY(n) c.r##n.u64 = p.r##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  c.lr = p.lr;
}
void FromCtx(const Ctx& c, PPCContext& p) {
#define ANY360_COPY(n) p.r##n.u64 = c.r##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  p.lr = c.lr;
}

bool g_spoil = false;
void CreateOriginal(PPCContext& p, uint8_t*) {
  Ctx c;
  ToCtx(p, c);
  g_model->create(c, g_side->memory);
  FromCtx(c, p);
  if (g_spoil && p.r3.u32) Put32(*g_side, p.r3.u32 + 44, Get32(*g_side, p.r3.u32 + 44) ^ 0x40u);
}
int g_unused_calls = 0;
void Unused(PPCContext& ctx, uint8_t*) {
  ++g_unused_calls;
  ctx.r3.u64 = 0xD15EA5ED;
}

uint32_t StackPointer() { return g_arena + kStackOffset; }

// What a call can write: the table's pages, the stack, the header pool (each round sets them; the whole arena is
// compared once a title module is done).
std::vector<std::pair<uint32_t, uint32_t>> Regions() {
  const uint32_t table = (g_model->table - g_arena) & ~4095u;
  return {{table, 0x2000}, {kStackOffset - 0x8000, 0x9000}, {kHeaderOffset, 0x2000}};
}

// Both arenas from the same seed: random bytes, the texel bits table (`bits` a format; 0 some of them), the stand-ins'
// state.
void Setup(uint64_t seed, const uint8_t (&bits)[64], int fail_call) {
  std::mt19937_64 fill(seed);
  const uint32_t header = g_arena + kHeaderOffset + uint32_t(fill() % 64) * 64;
  for (Side& s : g_sides) {
    s.memory.base = s.arena.data() - g_arena;
    s.log.clear();
    s.next_header = header;
    s.next_memory = kTextureMemory;
    s.calls = 0, s.fail_call = fail_call;
  }
  Side& a = g_sides[0];
  for (uint32_t i = kStackOffset - 0x8000; i < kStackOffset + 0x1000; i += 8) {
    const uint64_t v = fill();
    std::memcpy(&a.arena[i], &v, 8);
  }
  for (uint32_t i = kHeaderOffset; i < kHeaderOffset + 0x2000; i += 8) {
    const uint64_t v = fill();
    std::memcpy(&a.arena[i], &v, 8);
  }
  uint8_t* table = a.memory.Host(g_model->table);
  for (uint32_t f = 0; f < 64; ++f) table[2 * f] = uint8_t(fill()), table[2 * f + 1] = bits[f];
  for (const auto& [at, size] : Regions()) std::memcpy(&g_sides[1].arena[at], &a.arena[at], size);
}

PPCContext Entry(std::mt19937_64& rng) {
  PPCContext ctx{};
#define ANY360_RANDOM(n) ctx.r##n.u64 = rng();
  ANY360_PPC_MODEL_REGS(ANY360_RANDOM)
#undef ANY360_RANDOM
  ctx.r1.u64 = StackPointer();
  ctx.lr = 0x82100000u + (rng() & 0xFFFC);
  return ctx;
}

// The bytes compared after a call: the regions but the dead frames below CreateTexture's own.
bool SameArena(uint32_t frame_bottom) {
  const uint32_t live = frame_bottom - g_arena;
  const auto& a = g_sides[0].arena;
  const auto& b = g_sides[1].arena;
  for (const auto& [at, size] : Regions()) {
    if (at == kStackOffset - 0x8000) {
      if (std::memcmp(a.data() + live, b.data() + live, at + size - live) != 0) return false;
    } else if (std::memcmp(a.data() + at, b.data() + at, size) != 0) {
      return false;
    }
  }
  return true;
}
// Once a module is done: every byte of the arena outside the stack's dead frames.
bool SameWholeArena() {
  const auto& a = g_sides[0].arena;
  const auto& b = g_sides[1].arena;
  const uint32_t dead = kStackOffset - 0x8000;
  return std::memcmp(a.data(), b.data(), dead) == 0 &&
         std::memcmp(a.data() + kStackOffset, b.data() + kStackOffset, kSize - kStackOffset) == 0;
}

// One call on both sides: side 0 the native, side 1 the title's own function. False: the native declined (the title's
// code is not run).
int g_first_difference = 0;
bool Both(const PPCContext& entry, const D3dTextureBuild& b, uint32_t* result = nullptr) {
  g_side = &g_sides[0];
  g_memory = g_sides[0].memory;
  PPCContext native = entry;
  if (!texture::CreateTexture(native, nullptr, b)) {
    CHECK(g_sides[0].log.empty() && native.r1.u64 == entry.r1.u64 && native.r3.u64 == entry.r3.u64);
    return false;
  }
  g_side = &g_sides[1];
  Ctx c;
  ToCtx(entry, c);
  g_where = g_model->title;
  const uint64_t regs[8] = {entry.r3.u64, entry.r4.u64, entry.r5.u64, entry.r6.u64, entry.r7.u64, entry.r8.u64, entry.r10.u64, 0};
  std::memcpy(g_trap_regs, regs, sizeof regs);
  g_model->create(c, g_sides[1].memory);
  PPCContext own = entry;
  FromCtx(c, own);
  g_side = &g_sides[0];
  const int before = g_failures;
  CHECK(native.r3.u64 == own.r3.u64);
  CHECK(native.r12.u64 == own.r12.u64 && native.r12.u64 == uint32_t(entry.lr));
  CHECK(native.lr == own.lr);
  CHECK(native.r1.u64 == entry.r1.u64 && own.r1.u64 == entry.r1.u64);
  CHECK(native.r13.u64 == own.r13.u64);
#define ANY360_SAVED(n) CHECK(native.r##n.u64 == own.r##n.u64 && own.r##n.u64 == entry.r##n.u64);
  ANY360_SAVED(14) ANY360_SAVED(15) ANY360_SAVED(16) ANY360_SAVED(17) ANY360_SAVED(18) ANY360_SAVED(19)
  ANY360_SAVED(20) ANY360_SAVED(21) ANY360_SAVED(22) ANY360_SAVED(23) ANY360_SAVED(24) ANY360_SAVED(25)
  ANY360_SAVED(26) ANY360_SAVED(27) ANY360_SAVED(28) ANY360_SAVED(29) ANY360_SAVED(30) ANY360_SAVED(31)
#undef ANY360_SAVED
  CHECK(g_sides[0].log == g_sides[1].log);
  CHECK(SameArena(entry.r1.u32 - b.frame));
  if (g_failures != before && g_first_difference++ < 6) {
    std::printf("  %s %s: r3 %08X r4 %08X r5 %08X r6 %08X r7 %08X r8 %08X r10 %08X fail %d: native r3 %08X own %08X\n",
                g_model->title, g_model->module, entry.r3.u32, entry.r4.u32, entry.r5.u32, entry.r6.u32,
                entry.r7.u32, entry.r8.u32, entry.r10.u32, g_sides[0].fail_call, native.r3.u32, own.r3.u32);
    const auto& x = g_sides[0].arena;
    const auto& y = g_sides[1].arena;
    for (uint32_t i = 0, shown = 0; i < kSize && shown < 6; i += 4) {
      if (std::memcmp(&x[i], &y[i], 4) && (i < kStackOffset - 0x8000 || g_arena + i >= entry.r1.u32 - b.frame)) {
        std::printf("    %08X: native %08X own %08X\n", g_arena + i, ax::detail::GuestWord(g_sides[0].memory, g_arena + i),
                    ax::detail::GuestWord(g_sides[1].memory, g_arena + i));
        ++shown;
      }
    }
    for (int k = 0; k < 2; ++k) {
      std::printf("    log %s:", k ? "own" : "native");
      for (uint32_t v : g_sides[k].log) std::printf(" %X", v);
      std::printf("\n");
    }
  }
  if (result) *result = native.r3.u32;
  return true;
}

void Tables(std::mt19937_64& rng, uint8_t (&bits)[64], bool zeros) {
  static constexpr uint8_t kBits[] = {1, 4, 8, 16, 32, 64, 128, 2, 24, 96};
  for (uint8_t& b : bits) b = kBits[rng() % (zeros ? 10 : 7)];
  if (zeros) bits[rng() % 64] = 0;
}

uint32_t Size(std::mt19937_64& rng) {
  static constexpr uint32_t kEdges[] = {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100, 127, 128, 129,
                                        255, 256, 257, 480, 512, 640, 720, 1000, 1024, 1280, 2048, 4096, 8192};
  switch (rng() % 4) {
    case 0: return uint32_t(rng() % 2048) + 1;
    case 1: return uint32_t(rng() % 64) + 1;
    default: return kEdges[rng() % std::size(kEdges)];
  }
}

void Compare(const D3dTextureModel& m) {
  g_model = &m;
  g_arena = m.table & 0xFFF00000u;
  g_alloc = m.alloc, g_free = m.free, g_scope_put = m.scope_put, g_scope_end = m.scope_end;
  const D3dTextureBuild b = BuildOf(m);
  std::mt19937_64 rng(m.function);
  static constexpr uint32_t kTypes[] = {3, 3, 3, 17, 18, 19, 20, 3, 17, 18, 19, 0, 1, 4, 21};
  int made = 0, refused = 0, declined = 0;
  uint8_t bits[64];
  for (int round = 0; round < 3000; ++round) {
    Tables(rng, bits, round % 10 == 9);
    const int fail = round % 11 == 5 ? 0 : round % 11 == 6 ? 1 : round % 11 == 7 ? 2 : -1;
    Setup(rng(), bits, fail);
    PPCContext ctx = Entry(rng);
    const uint32_t type = kTypes[rng() % std::size(kTypes)];
    const uint64_t high = round % 3 == 0 ? (rng() & 0xFFFFFFFF00000000ull) : 0;
    ctx.r3.u64 = high | Size(rng);
    ctx.r4.u64 = high | (type == 20 ? 1 : Size(rng));
    static constexpr uint32_t kDepths[] = {1, 1, 1, 2, 3, 4, 5, 6, 8, 16, 17, 64, 0};
    ctx.r5.u64 = high | (type == 17 ? Size(rng) % 1024 + 1 : kDepths[rng() % std::size(kDepths)]);
    static constexpr uint32_t kLevels[] = {0, 0, 0, 1, 1, 2, 3, 4, 13, 14, 32, 33};
    ctx.r6.u64 = high | (rng() % 3 ? kLevels[rng() % std::size(kLevels)] : uint32_t(rng() % 16));
    static constexpr uint32_t kUsages[] = {0, 4, 0x200, 0x204, 1, 8, 0x40000000u};
    ctx.r7.u64 = high | (rng() % 4 ? kUsages[rng() % std::size(kUsages)] : uint32_t(rng()));
    uint32_t format = uint32_t(rng() % 64);
    if (rng() % 2) format |= uint32_t(rng()) & 0xFFFFFFC0u;
    if (rng() % 4 == 0) format |= 0x100u;
    ctx.r8.u64 = high | format;
    ctx.r10.u64 = high | type;
    uint32_t result = 0;
    if (!Both(ctx, b, &result)) {
      ++declined;
    } else if (result) {
      ++made;
    } else {
      ++refused;
    }
  }
  CHECK(SameWholeArena());
  std::printf("  %s %s: 3000 calls: %d made, %d refused by the allocator, %d declined, the same\n", m.title, m.module,
              made, refused, declined);
}

void Handlers(const D3dTextureModel& m) {
  g_model = &m;
  g_arena = m.table & 0xFFF00000u;
  g_alloc = m.alloc, g_free = m.free, g_scope_put = m.scope_put, g_scope_end = m.scope_end;
  const D3dTextureBuild b = BuildOf(m);
  std::mt19937_64 rng(7);
  uint8_t bits[64];
  Tables(rng, bits, false);
  bits[6] = 32;
  const auto entry = [&] {
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = 256, ctx.r4.u64 = 128, ctx.r5.u64 = 1, ctx.r6.u64 = 0, ctx.r7.u64 = 0, ctx.r8.u64 = 6,
    ctx.r10.u64 = 3;
    return ctx;
  };
  for (const bool unchecked : {true, false}) {
    Setup(1, bits, -1);
    g_side = &g_sides[0];
    g_memory = g_sides[0].memory;
    g_mode = Mode::kNative;
    g_unchecked = unchecked;
    g_unused_calls = 0;
    PPCContext ctx = entry();
    D3dCreateTexture(ctx, nullptr, &Unused, &b);
    CHECK(g_unused_calls == (unchecked ? 0 : 1));
    if (unchecked) CHECK(ctx.r3.u32 == g_sides[0].next_header - 64 && g_sides[0].log.size() == 15);
    // A type the native does not take runs the title's code.
    g_unused_calls = 0;
    PPCContext other = entry();
    other.r10.u64 = 1;
    D3dCreateTexture(other, nullptr, &Unused, &b);
    CHECK(g_unused_calls == 1);
  }
  g_mode = Mode::kVerify;
  for (const bool spoil : {false, true}) {
    Setup(2, bits, -1);
    g_side = &g_sides[0];
    g_memory = g_sides[0].memory;
    g_spoil = spoil;
    const Counters before = GetCounters();
    PPCContext ctx = entry();
    D3dCreateTexture(ctx, nullptr, &CreateOriginal, &b);
    const Counters after = GetCounters();
    CHECK(after.verified == before.verified + 1 && after.different == before.different + (spoil ? 1 : 0));
    CHECK(ctx.r3.u32 != 0 && g_sides[0].log.size() == 15);
  }
  g_spoil = false;
  g_mode = Mode::kNative;
  g_unchecked = true;
}

// --bench: each variant `calls` calls a run in batches of 256 (the same inputs: a 256x256 texture with its mips, the
// stand-ins reset each call), the variants alternating run by run.
struct Stats {
  double average, median, low10, low1;
};
Stats StatsOf(std::vector<double>& batches) {
  std::sort(batches.begin(), batches.end());
  double sum = 0;
  for (double v : batches) sum += v;
  const size_t n = batches.size();
  return {sum / n, batches[n / 2], batches[std::min(n - 1, n * 90 / 100)], batches[std::min(n - 1, n * 99 / 100)]};
}
double CpuSeconds() {
#ifdef _WIN32
  FILETIME c, e, k, u;
  GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
  const auto t = [](FILETIME f) { return (uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) * 1e-7; };
  return t(k) + t(u);
#else
  return double(std::clock()) / CLOCKS_PER_SEC;
#endif
}
std::chrono::steady_clock::time_point g_bench_start;
bool g_aborted = false;

template <typename F>
void Batches(int calls, std::vector<double>& out, F&& f) {
  constexpr int kBatch = 256;
  out.clear();
  for (int done = 0; done < calls && !g_aborted; done += kBatch) {
    const auto a = std::chrono::steady_clock::now();
    for (int i = 0; i < kBatch; ++i) f();
    const auto z = std::chrono::steady_clock::now();
    out.push_back(std::chrono::duration<double, std::nano>(z - a).count() / kBatch);
    if (z - g_bench_start > std::chrono::seconds(50)) g_aborted = true;
  }
}

void Bench(const D3dTextureModel& m, int calls, int runs) {
  g_model = &m;
  g_arena = m.table & 0xFFF00000u;
  g_alloc = m.alloc, g_free = m.free, g_scope_put = m.scope_put, g_scope_end = m.scope_end;
  const D3dTextureBuild b = BuildOf(m);
  std::mt19937_64 rng(5);
  uint8_t bits[64];
  Tables(rng, bits, false);
  bits[6] = 32;
  Setup(3, bits, -1);
  Side& s = g_sides[0];
  g_side = &s;
  g_memory = s.memory;
  s.logging = false;
  PPCContext entry = Entry(rng);
  entry.r3.u64 = 256, entry.r4.u64 = 256, entry.r5.u64 = 1, entry.r6.u64 = 0, entry.r7.u64 = 0, entry.r8.u64 = 6,
  entry.r10.u64 = 3;
  const uint32_t header = s.next_header;
  const auto reset = [&] { s.next_header = header, s.next_memory = kTextureMemory, s.calls = 0; };
  const auto inputs = [&](auto& c) {
    c.r1.u64 = entry.r1.u64, c.r3.u64 = entry.r3.u64, c.r4.u64 = entry.r4.u64, c.r5.u64 = entry.r5.u64;
    c.r6.u64 = entry.r6.u64, c.r7.u64 = entry.r7.u64, c.r8.u64 = entry.r8.u64, c.r10.u64 = entry.r10.u64;
    c.lr = entry.lr;
  };
  Ctx own_ctx;
  ToCtx(entry, own_ctx);
  PPCContext native_ctx = entry, bound_ctx = entry;
  volatile uint32_t sink = 0;
  const auto own_call = [&] {
    reset();
    inputs(own_ctx);
    m.create(own_ctx, s.memory);
    sink = own_ctx.r3.u32;
  };
  const auto native_call = [&] {
    reset();
    inputs(native_ctx);
    texture::CreateTexture(native_ctx, nullptr, b);
    sink = native_ctx.r3.u32;
  };
  ax::D3dTextureLayout layout;
  const ax::D3dTextureRequest request{256, 256, 1, 0, 0, 6, 3};
  ax::D3dTextureLayoutOf(s.memory, m.table, request, layout, m.line_as_2d);
  const auto bound_call = [&] {
    reset();
    PPCContext& c = bound_ctx;
    inputs(c);
    const uint32_t r1 = c.r1.u32, f = r1 - b.frame;
    SaveGprLr(c, 22);
    ax::detail::StoreBig32(g_memory, f, r1);
    c.r1.u32 = f;
    c.r3.u64 = ax::kD3dTextureHeaderBytes, c.r4.u64 = ax::kD3dTextureHeaderAttributes, c.lr = b.header_alloc;
    b.alloc(c, nullptr);
    const uint32_t header = c.r3.u32;
    ax::detail::StoreBig32(g_memory, f + 84, 0), ax::detail::StoreBig32(g_memory, f + 92, 0);
    ax::detail::StoreBig32(g_memory, f + 100, 0), ax::detail::StoreBig32(g_memory, f + 108, header);
    ax::detail::StoreBig32(g_memory, f + 116, f + 128), ax::detail::StoreBig32(g_memory, f + 124, f + 132);
    ax::D3dTextureHeaderFill(g_memory, header, request, layout);
    ax::detail::StoreBig32(g_memory, f + 128, layout.base_bytes), ax::detail::StoreBig32(g_memory, f + 132, layout.mip_bytes);
    c.r3.u64 = layout.base_bytes, c.r4.u64 = 0xAC800000u, c.lr = b.base_alloc;
    b.alloc(c, nullptr);
    const uint32_t memory = c.r3.u32;
    c.r3.u64 = layout.mip_bytes, c.r4.u64 = 0xAC800000u, c.lr = b.mip_alloc;
    b.alloc(c, nullptr);
    ax::D3dTextureHeaderAddresses(g_memory, header, memory, c.r3.u32);
    c.r1.u32 = r1;
    c.r3.u64 = header;
    sink = c.r3.u32;
  };
  std::vector<double> own, native, bound;
  for (std::vector<double>* v : {&own, &native, &bound}) v->reserve(calls / 256 + 1);
  for (int run = 0; run < runs && !g_aborted; ++run) {
    const double w0 = CpuSeconds();
    const auto t0 = std::chrono::steady_clock::now();
    Batches(calls, own, own_call);
    const auto before = any360::sys::ThreadAllocations();
    Batches(calls, native, native_call);
    const auto spent = any360::sys::ThreadAllocations() - before;
    Batches(calls, bound, bound_call);
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double cpu = 100.0 * (CpuSeconds() - w0) / wall;
    if (own.empty() || native.empty() || bound.empty()) break;
    const Stats o = StatsOf(own), n = StatsOf(native), d = StatsOf(bound);
    const double done = double(native.size()) * 256;
    std::printf("    %-12s %-13s run %d | original %7.1f %7.1f %7.1f %7.1f | Any360 %7.1f %7.1f %7.1f %7.1f | bound "
                "%6.1f %6.1f | %5.1f%% | %6.3f B %6.4f allocs | %5.2fx (median) at %4.2fx the bound\n",
                m.title, m.module, run + 1, o.average, o.median, o.low10, o.low1, n.average, n.median, n.low10, n.low1,
                d.average, d.median, cpu, double(spent.bytes) / done, double(spent.count) / done, o.median / n.median,
                n.median / d.median);
    const std::string name = std::string("CreateTexture (") + m.title + " " + m.module + ")";
    std::printf("  %-40s | %10.2f | %10.2f %9.3f %7.4f | %9.2fx\n", name.c_str(), o.median, n.median,
                double(spent.bytes) / done, double(spent.count) / done, o.median / n.median);
  }
  (void)sink;
  s.logging = true;
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::string(argv[1]) == "--bench";
  const int calls = std::min(argc > 2 ? std::atoi(argv[2]) : 200000, 4000000);
  g_mode = Mode::kNative;
  g_unchecked = true;
  int modules = 0;
  if (bench) {
    g_bench_start = std::chrono::steady_clock::now();
    std::printf("host_d3d_texture_tests --bench%s%s: ns a call (average, median, 10%% low, 1%% low over batches of 256), "
                "%d calls a variant a run; original = the title's recompiled CreateTexture through the ABI; bound = its "
                "three allocator calls and the guest bytes it writes, its layout computed beforehand\n", argc > 3 ? " " : "", argc > 3 ? argv[3] : "", calls);
  }
  for (const D3dTextureModel* m = kD3dTextureModels; m->title; ++m, ++modules) {
    if (bench) {
      Bench(*m, calls, 1);
      continue;
    }
    Compare(*m);
    Handlers(*m);
  }
  if (g_aborted) std::printf("host_d3d_texture_tests: stopped at 50 s of wall clock\n");
  if (!modules) std::printf("host_d3d_texture_tests: no title's generated code on this machine\n");
  std::printf("host_d3d_texture_tests: %d title modules, %ld checks, %d failing\n", modules, g_checks, g_failures);
  return g_failures ? 1 : 0;
}
