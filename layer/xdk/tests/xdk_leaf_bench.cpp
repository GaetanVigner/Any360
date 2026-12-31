// The array iterators, GetProcessHeap, XAudio's 128 and 16384 fills and Lua's small functions: each title's own
// function (tools/ppc_model.py) against Any360's native called with the same registers. The functions they call are
// stand-ins that do nothing, the same on both sides.
// Run: xdk_leaf_bench [repeats]
#include <cstdint>
#include <cstdio>
#include <bit>
#include <cstdlib>

#include "any360/xdk/crt_vector_iterator.h"
#include "any360/xdk/lua_leaf.h"
#include "any360/xdk/ppc_model.h"
#include "any360/xdk/xapi_heap.h"
#include "any360/xdk/xaudio.h"

namespace {
__attribute__((noinline)) void Callee(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory&) {
  asm volatile("" : : "r"(&ctx) : "memory");
}
}
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) ::Callee(ctx, base)
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) ::Callee(ctx, base)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_lua_leaf_models.h"
#include "xdk_vector_iterator_models.h"
#include "xdk_xapi_heap_models.h"
#include "xdk_xaudio_fill_counts_models.h"
#include "xdk_bench.h"
#include "xdk_leaf_space.h"

namespace {

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;
namespace ref = any360::xdk::reference;

constexpr uint32_t kData = 0x40000000, kStackAt = 0x70000000, kStack = kStackAt + 0x800, kNil = 0x820407A8,
                   kHeapGlobal = 0x82A78CF4;
constexpr uint32_t kState = kData + 0x100, kGlobal = kData + 0x200, kTable = kData + 0x500, kKey = kData + 0x800,
                   kNodes = kData + 0x1000, kObject = kData + 0x780, kUpvalue = kData + 0x600,
                   kValue = kData + 0x700, kBlock = kData + 0x10000, kElements = kData + 0x8000;

Memory g_memory;

void Put(uint32_t at, uint32_t v) { xdk::detail::StoreBig32(g_memory, at, v); }

template <class Title, class Native>
void Row(const char* function, const char* variant, uint32_t bytes, uint32_t repeats, Title title, Native native) {
  std::vector<xdk_bench::Call> calls(1024, xdk_bench::Call{0, 0, bytes});
  static Ctx ctx;
  ctx.r1.u64 = kStack;
  const uint32_t rounds = xdk_bench::Rounds(calls);
  double ns[2] = {1e30, 1e30};
  xdk_bench::Allocated spent[2];
  for (uint32_t r = 0; r < repeats; ++r) {
    for (int side = 0; side < 2; ++side) {
      xdk_bench::g_allocated = spent[side];
      const double one = side ? xdk_bench::Run(calls, rounds, [&](const xdk_bench::Call&) { return native(ctx); })
                              : xdk_bench::Run(calls, rounds, [&](const xdk_bench::Call&) { return title(ctx); });
      spent[side] = xdk_bench::g_allocated;
      ns[side] = std::min(ns[side], one);
    }
  }
  for (int side = 0; side < 2; ++side) {
    std::printf("xdk_leaf_bench: %s, %s%s: %.2f ns a call, %.4f allocations and %.2f bytes a call\n", function,
                side ? "Any360" : "title's code", variant, ns[side],
                double(spent[side].count) / double(spent[side].calls),
                double(spent[side].bytes) / double(spent[side].calls));
  }
}

template <void (*Original)(Ctx&, const Memory&)>
NOINLINE uint32_t Title(Ctx& ctx) {
  Original(ctx, g_memory);
  return ctx.r3.u32;
}

void Arguments(Ctx& ctx, uint32_t r3, uint32_t r4 = 0, uint32_t r5 = 0, uint32_t r6 = 0) {
  ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5, ctx.r6.u64 = r6;
}

template <bool Backwards>
NOINLINE uint32_t Iterator(Ctx& ctx) {
  const auto call = [&](uint32_t) { Callee(ctx, g_memory); };
  if constexpr (Backwards) return xdk::CrtVectorDestructorIterator(g_memory, ctx, 0x820EA730, call);
  return xdk::CrtVectorConstructorIterator(g_memory, ctx, 0x820E62E8, call);
}

template <uint32_t Floats>
NOINLINE uint32_t Fill(Ctx& ctx) {
  uint32_t bits = 0;
  if (!xdk::XAudioFill(g_memory, ctx.r3.u32, Floats, bits)) std::abort();
  ctx.f0.f64 = double(std::bit_cast<float>(bits));
  return bits;
}

NOINLINE uint32_t Heap(Ctx& ctx) {
  if (!xdk::XapiGetProcessHeap(g_memory, kHeapGlobal, ctx.r3.u64)) std::abort();
  return ctx.r3.u32;
}
NOINLINE uint32_t Index2Adr(Ctx& ctx) {
  if (!xdk::LuaIndex2Adr(g_memory, ctx.r3.u64, ctx.r4.u32, kNil, ctx.r3.u64)) std::abort();
  return ctx.r3.u32;
}
NOINLINE uint32_t GetStr(Ctx& ctx) {
  if (!xdk::LuaHGetStr(g_memory, ctx.r3.u32, ctx.r4.u32, kNil, ctx.r3.u64)) std::abort();
  return ctx.r3.u32;
}
NOINLINE uint32_t GetTm(Ctx& ctx) {
  if (!xdk::LuaTGetTm(g_memory, ctx.r1.u32, uint32_t(ctx.lr), ctx.r30.u64, ctx.r31.u64, ctx.r3.u32, ctx.r4.u32,
                      ctx.r5.u32, kNil, ctx.r3.u64))
    std::abort();
  ctx.r12.u64 = uint32_t(ctx.lr);
  return ctx.r3.u32;
}
uint64_t Mark(Ctx& ctx, uint64_t g, uint64_t object) {
  ctx.r3.u64 = g, ctx.r4.u64 = object;
  Callee(ctx, g_memory);
  return ctx.r3.u64;
}
NOINLINE uint32_t BarrierF(Ctx& ctx) {
  if (!xdk::LuaBarrierF(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u64, ctx.r3.u64,
                        [&](uint64_t g, uint64_t o) { return Mark(ctx, g, o); }))
    std::abort();
  return ctx.r3.u32;
}
NOINLINE uint32_t LinkUpvalue(Ctx& ctx) {
  if (!xdk::LuaLinkUpvalue(g_memory, ctx.r3.u64, ctx.r4.u32,
                           [&](uint64_t g, uint64_t o) { return Mark(ctx, g, o); }))
    std::abort();
  return ctx.r3.u32;
}

template <void (*Set)(Ctx&), uint32_t (*Run)(Ctx&)>
uint32_t With(Ctx& ctx) {
  Set(ctx);
  return Run(ctx);
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t repeats = argc > 1 ? uint32_t(std::atoi(argv[1])) : 21;
  if (!leaf_space::Reserve(g_memory) || !leaf_space::Commit(g_memory, kData, 0x40000) ||
      !leaf_space::Commit(g_memory, kStackAt, 0x1000) || !leaf_space::Commit(g_memory, kNil & ~0xFFFu, 0x1000) ||
      !leaf_space::Commit(g_memory, kHeapGlobal & ~0xFFFu, 0x1000)) {
    std::printf("xdk_leaf_bench: could not map the guest memory\n");
    return 1;
  }
  Put(kHeapGlobal, 0x00120000), Put(kNil + 8, 0);
  Put(kState + 8, kData + 0x3100), Put(kState + 12, kData + 0x3000), Put(kState + 16, kGlobal);
  *g_memory.Host(kTable + 7) = 0;
  Put(kTable + 16, kNodes), Put(kNodes + 16, kKey), Put(kNodes + 24, 4), Put(kNodes + 28, 0), Put(kNodes + 8, 3);
  Put(kKey + 8, 0);
  Put(kUpvalue + 8, kValue), Put(kValue, kObject), Put(kValue + 8, 5), Put(kBlock + 4, 0x3F800000);
  std::printf("xdk_leaf_bench: %u runs, the fastest\n", repeats);

  using Function = void (*)(Ctx&);
  constexpr Function kElementsArgs = [](Ctx& c) { Arguments(c, kElements, 16, 16, 0x82345678); };
  Row("vector constructor iterator (candidate)", ", 16 elements", 0, repeats,
      With<kElementsArgs, Title<ref::nfsmw_vector_iterator::sub_820E62E8>>, With<kElementsArgs, Iterator<false>>);
  Row("vector destructor iterator (candidate)", ", 16 elements", 0, repeats,
      With<kElementsArgs, Title<ref::nfsmw_vector_iterator::sub_820EA730>>, With<kElementsArgs, Iterator<true>>);
  constexpr Function kFillArgs = [](Ctx& c) { Arguments(c, kBlock); };
  Row("XAudio fill 128", "", 512, repeats, With<kFillArgs, Title<ref::nfsmw_xaudio_fill::sub_828613B8>>,
      With<kFillArgs, Fill<128>>);
  Row("XAudio fill 16384", "", 65536, repeats, With<kFillArgs, Title<ref::nfsmw_xaudio_fill::sub_828612E8>>,
      With<kFillArgs, Fill<16384>>);
  constexpr Function kNone = [](Ctx&) {};
  Row("GetProcessHeap", "", 0, repeats, With<kNone, Title<ref::forza2_heap::sub_824117B8>>, With<kNone, Heap>);
  constexpr Function kIndexArgs = [](Ctx& c) { Arguments(c, kState, 2); };
  Row("index2adr", ", a positive index", 0, repeats, With<kIndexArgs, Title<ref::forza2_lua_leaf::sub_824B6518>>,
      With<kIndexArgs, Index2Adr>);
  constexpr Function kStrArgs = [](Ctx& c) { Arguments(c, kTable, kKey); };
  Row("luaH_getstr", ", found at the first node", 0, repeats,
      With<kStrArgs, Title<ref::forza2_lua_leaf::sub_824BEAE0>>, With<kStrArgs, GetStr>);
  constexpr Function kTmArgs = [](Ctx& c) { Arguments(c, kTable, 1, kKey); };
  Row("luaT_gettm", ", found at the first node", 0, repeats,
      With<kTmArgs, Title<ref::forza2_lua_leaf::sub_824BC6B8>>, With<kTmArgs, GetTm>);
  constexpr Function kBarrierArgs = [](Ctx& c) { Arguments(c, kState, kObject, kValue); };
  *g_memory.Host(kGlobal + 21) = 2;
  Row("luaC_barrierf", ", whitened", 0, repeats, With<kBarrierArgs, Title<ref::forza2_lua_leaf::sub_824BB2C8>>,
      With<kBarrierArgs, BarrierF>);
  constexpr Function kLinkArgs = [](Ctx& c) {
    Arguments(c, kState, kUpvalue);
    *g_memory.Host(kUpvalue + 5) = 0;
  };
  Row("luaC_linkupval", ", whitened", 0, repeats, With<kLinkArgs, Title<ref::forza2_lua_leaf::sub_824BB348>>,
      With<kLinkArgs, LinkUpvalue>);
  return 0;
}
