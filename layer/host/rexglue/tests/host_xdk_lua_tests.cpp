// Lua's collector step bound as a title binds it (any360/host/lua_natives.h) on Lua 5.1.1 heaps: it does what the
// model called directly does (xdk_lua_gc_tests holds that against the title's code), calls the title's functions with
// their arguments under a frame with its back chain, and returns with r1 as it was; with the natives off or without
// any360_xdk_unchecked the title's code runs. Under any360_xdk_verify (lua_verify.cpp), with the model standing for the
// title's code: the native writes none of the real heap, every step and call compares equal, one step in N is compared,
// and another amount of work or a byte the native does not write is reported.
// Run: host_xdk_lua_tests
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include <rex/cvar.h>

#include "any360/host/xdk_natives.h"
#include "xdk_lua_gc_heap.h"

REXCVAR_DECLARE(int32_t, any360_lua_gc_verify_step);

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

using any360::host::rexglue::GuestFunction;
using namespace any360::host::rexglue::xdk;
using namespace lua_heap;
namespace ax = any360::xdk;

constexpr uint32_t kHeapBytes = 0x100000, kStackAt = 0x70000000, kStackBytes = 0x10000, kEntry = kStackAt + 0x8000;
constexpr LuaCallees kCallees{0x824BAD00, 0x824BADD8, 0x824BAB50, 0x824BF370, 0x824C0298, 0x824C02C8, 0x824B89E8,
                              0x824B88A8, 0x824BF8D8, 0x824BFA88, 0x824B9C08, 0x824BFB60, 0x824BE988};

Outside g_alone, g_bound;
uint64_t g_calls = 0, g_originals = 0, g_wrong_frames = 0;

void Callee(PPCContext& ctx, uint8_t*) {
  ++g_calls;
  uint32_t back_chain;
  std::memcpy(&back_chain, g_memory.Host(ctx.r1.u32), 4);
  g_wrong_frames += ctx.r1.u32 != kEntry - kLuaStepFrame || __builtin_bswap32(back_chain) != kEntry;
  Leave(g_bound, ctx, ctx.ctr.u32);
}
struct TestLookup {
  static GuestFunction Function(uint32_t) { return &Callee; }
};
void Original(PPCContext&, uint8_t*) { ++g_originals; }

// The title's step under the verify: the model on the real heap, its calls through the bound ones.
enum class Title { kSame, kMoreWork, kOtherByte };
Title g_title = Title::kSame;
std::vector<uint8_t> g_head_before, g_objects_before;
uint64_t g_written_before_title = 0;

void TitleCallee(PPCContext& ctx, uint8_t*) { Leave(g_bound, ctx, ctx.ctr.u32); }

struct Hooked {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t Call(LuaCallee what, uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
    static constexpr uint32_t LuaCallees::* kAt[kLuaCalleeCount] = {
        &LuaCallees::mark_root,    &LuaCallees::atomic,       &LuaCallees::finalise,     &LuaCallees::resize_strings,
        &LuaCallees::too_big,      &LuaCallees::realloc,      &LuaCallees::resize_calls, &LuaCallees::resize_stack,
        &LuaCallees::free_upvalue, &LuaCallees::free_prototype, &LuaCallees::free_thread, &LuaCallees::free_closure,
        &LuaCallees::free_table};
    ctx.r3.u64 = a, ctx.r4.u64 = b, ctx.r5.u64 = c, ctx.r6.u64 = d, ctx.ctr.u64 = kCallees.*kAt[what];
    RunLuaCalleeSlow(ctx, base, &TitleCallee, what);
    return ctx.r3.u32;
  }
  void MarkRoot(uint32_t l) { Call(kLuaMarkRoot, l); }
  void Atomic(uint32_t l) { Call(kLuaAtomic, l); }
  void Finalise(uint32_t l) { Call(kLuaFinalise, l); }
  void ResizeStrings(uint32_t l, uint32_t size) { Call(kLuaResizeStrings, l, size); }
  uint32_t TooBig(uint32_t l) { return Call(kLuaTooBig, l); }
  uint32_t Realloc(uint32_t l, uint32_t block, uint32_t from, uint32_t to) { return Call(kLuaRealloc, l, block, from, to); }
  void ResizeCalls(uint32_t l, uint32_t size) { Call(kLuaResizeCalls, l, size); }
  void ResizeStack(uint32_t l, uint32_t size) { Call(kLuaResizeStack, l, size); }
  void FreeUpvalue(uint32_t l, uint32_t o) { Call(kLuaFreeUpvalue, l, o); }
  void FreePrototype(uint32_t l, uint32_t o) { Call(kLuaFreePrototype, l, o); }
  void FreeThread(uint32_t l, uint32_t o) { Call(kLuaFreeThread, l, o); }
  void FreeClosure(uint32_t l, uint32_t o) { Call(kLuaFreeClosure, l, o); }
  void FreeTable(uint32_t l, uint32_t o) { Call(kLuaFreeTable, l, o); }
};

void VerifiedOriginal(PPCContext& ctx, uint8_t* base) {
  g_written_before_title +=
      std::memcmp(g_memory.Host(0x40000000), g_head_before.data(), g_head_before.size()) != 0 ||
      std::memcmp(g_memory.Host(kObjects), g_objects_before.data(), g_objects_before.size()) != 0;
  const uint32_t state = ctx.r3.u32, work = kGlobalState + lua::kStepMultiplier, own = Get(g_memory, work);
  if (g_title == Title::kMoreWork) Put(g_memory, work, own + 400);
  Hooked calls{ctx, base};
  ax::LuaStep(g_memory, calls, state);
  if (g_title == Title::kMoreWork) Put(g_memory, work, own);
  if (g_title == Title::kOtherByte) *g_memory.Host(kGlobalState + 240) ^= 1;
}

// `heaps` collections from `rng` under the verify, the model alone beside them: the steps run, and those left unequal.
uint64_t Verify(Heap& heap, Heap& bound, std::mt19937_64& rng, uint32_t heaps, uint64_t& unequal, bool hooked = true) {
  uint64_t steps = 0;
  for (uint32_t i = 0; i < heaps; ++i) {
    Shape shape;
    shape.objects = 1 + uint32_t(rng() % 400);
    shape.collecting = i & 1;
    heap.Build(rng, shape);
    const uint32_t head = kHash + 4 * kHashSize - 0x40000000, bytes = heap.end - kObjects;
    std::memcpy(bound.memory.Host(0x40000000), heap.memory.Host(0x40000000), head);
    std::memcpy(bound.memory.Host(kObjects), heap.memory.Host(kObjects), bytes);
    for (uint32_t step = 0; step < 4000; ++step) {
      g_alone.notes.clear(), g_bound.notes.clear();
      g_alone.heap = g_bound.heap = &heap, g_alone.memory = &heap.memory, g_bound.memory = &bound.memory;
      ax::LuaStep(heap.memory, g_alone, kState);
      g_head_before.assign(g_memory.Host(0x40000000), g_memory.Host(0x40000000) + head);
      g_objects_before.assign(g_memory.Host(kObjects), g_memory.Host(kObjects) + bytes);
      PPCContext ctx{};
      ctx.r1.u64 = kEntry, ctx.r3.u64 = kState;
      LuaStepWith<TestLookup>(ctx, bound.memory.base, &VerifiedOriginal, kCallees, hooked);
      ++steps;
      if (g_title != Title::kSame) break;
      const bool same = !std::memcmp(heap.memory.Host(0x40000000), bound.memory.Host(0x40000000), head) &&
                        !std::memcmp(heap.memory.Host(kObjects), bound.memory.Host(kObjects), bytes) &&
                        g_alone.notes == g_bound.notes && ctx.r1.u64 == kEntry;
      unequal += !same;
      if (!same || heap.memory.Host(kGlobalState + lua::kGcState)[0] == lua::kPause) break;
    }
  }
  return steps;
}

}  // namespace

int main() {
  Heap heap, bound;
  if (!heap.Reserve(kHeapBytes) || !bound.Reserve(kHeapBytes)) return 1;
  if (!VirtualAlloc(bound.memory.Host(kStackAt), kStackBytes, MEM_COMMIT, PAGE_READWRITE)) return 1;
  g_memory.base = bound.memory.base;
  g_memory.physical_offset = 0;
  g_mode = Mode::kNative;
  g_unchecked = true;
  std::mt19937_64 rng(0x824BB158);
  uint64_t steps = 0, ended = 0;
  for (uint32_t i = 0; i < 400; ++i) {
    Shape shape;
    shape.objects = 1 + uint32_t(rng() % 400);
    shape.collecting = i & 1;
    heap.Build(rng, shape);
    std::memcpy(bound.memory.Host(0x40000000), heap.memory.Host(0x40000000), kHash + 4 * kHashSize - 0x40000000);
    std::memcpy(bound.memory.Host(kObjects), heap.memory.Host(kObjects), heap.end - kObjects);
    for (uint32_t step = 0; step < 4000; ++step) {
      g_alone.notes.clear(), g_bound.notes.clear();
      g_alone.heap = g_bound.heap = &heap, g_alone.memory = &heap.memory, g_bound.memory = &bound.memory;
      ax::LuaStep(heap.memory, g_alone, kState);
      PPCContext ctx{};
      ctx.r1.u64 = kEntry, ctx.r3.u64 = kState;
      LuaStepWith<TestLookup>(ctx, bound.memory.base, &Original, kCallees);
      ++steps;
      const bool same = !std::memcmp(heap.memory.Host(0x40000000), bound.memory.Host(0x40000000),
                                     kHash + 4 * kHashSize - 0x40000000) &&
                        !std::memcmp(heap.memory.Host(kObjects), bound.memory.Host(kObjects), heap.end - kObjects) &&
                        g_alone.notes == g_bound.notes;
      CHECK(same && ctx.r1.u64 == kEntry);
      if (!same) break;
      if (heap.memory.Host(kGlobalState + lua::kGcState)[0] == lua::kPause) {
        ++ended;
        break;
      }
    }
  }
  CHECK(ended == 400 && g_calls > 1000 && g_wrong_frames == 0 && g_originals == 0);
  PPCContext ctx{};
  ctx.r1.u64 = kEntry, ctx.r3.u64 = kState;
  g_unchecked = false;
  LuaStepWith<TestLookup>(ctx, bound.memory.base, &Original, kCallees);
  g_unchecked = true;
  g_mode = Mode::kOriginal;
  LuaStepWith<TestLookup>(ctx, bound.memory.base, &Original, kCallees);
  CHECK(g_originals == 2);
  CHECK(XapiCalls("LuaStep") == steps);

  g_mode = Mode::kVerify;
  uint64_t unequal = 0;
  const uint64_t whole = Verify(heap, bound, rng, 200, unequal);
  LuaVerifyCounts counts = LuaVerifyTotals();
  CHECK(counts.steps == whole && counts.compared == whole && !counts.different && !counts.unverified && counts.calls > 500);
  CHECK(!unequal && !g_written_before_title);

  g_title = Title::kMoreWork;
  Verify(heap, bound, rng, 100, unequal);
  CHECK(LuaVerifyTotals().different > 30);
  g_title = Title::kOtherByte;
  const uint64_t before_byte = LuaVerifyTotals().different;
  Verify(heap, bound, rng, 20, unequal);
  CHECK(LuaVerifyTotals().different == before_byte + 20);
  g_title = Title::kSame;

  REXCVAR_SET(any360_lua_gc_verify_step, 7);
  counts = LuaVerifyTotals();
  const uint64_t sampled = Verify(heap, bound, rng, 100, unequal);
  const uint64_t compared = LuaVerifyTotals().compared - counts.compared;
  CHECK(compared >= sampled / 7 && compared <= sampled / 7 + 1 && !unequal);
  REXCVAR_SET(any360_lua_gc_verify_step, 1);

  counts = LuaVerifyTotals();
  const uint64_t unhooked = Verify(heap, bound, rng, 5, unequal, false);
  CHECK(LuaVerifyTotals().unverified == counts.unverified + unhooked && LuaVerifyTotals().compared == counts.compared);
  CHECK(!unequal && !g_written_before_title);
  std::printf("host_xdk_lua_tests: %llu steps, %llu calls of the title, %ld checks, %d failed\n",
              (unsigned long long)steps, (unsigned long long)g_calls, g_checks, g_failures);
  return g_failures ? 1 : 0;
}
