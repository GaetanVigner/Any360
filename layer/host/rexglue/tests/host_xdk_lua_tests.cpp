// Lua's collector step bound as a title binds it (any360/host/lua_natives.h) on Lua 5.1.1 heaps: it does what the
// model called directly does (xdk_lua_gc_tests holds that against the title's code), calls the title's functions with
// their arguments under a frame with its back chain, and returns with r1 as it was; with the natives off or without
// any360_xdk_unchecked the title's code runs.
// Run: host_xdk_lua_tests
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

#include "any360/host/xdk_natives.h"
#include "xdk_lua_gc_heap.h"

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
  std::printf("host_xdk_lua_tests: %llu steps, %llu calls of the title, %ld checks, %d failed\n",
              (unsigned long long)steps, (unsigned long long)g_calls, g_checks, g_failures);
  return g_failures ? 1 : 0;
}
