// Lua's small functions (any360/xdk/lua_leaf.h) against Forza Motorsport 2's own, modelled by tools/ppc_model.py at
// build time, on random structures. reallymarkobject is a stand-in, the same on both sides, its calls noted.
// Compared: every byte of the structures and the stack, r3 (all 64 bits), the registers luaT_gettm restores, the
// stand-in's calls.
// Controls: the native given another nil object, another event, another value, object or upvalue.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "any360/xdk/lua_leaf.h"
#include "any360/xdk/ppc_model.h"

namespace {
void Callee(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory& memory);
}
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) ::Callee(ctx, base)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_lua_leaf_models.h"
#include "xdk_leaf_space.h"
#include "xdk_test.h"

namespace {

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;
namespace title = any360::xdk::reference::forza2_lua_leaf;

constexpr uint32_t kNil = 0x820407A8;
constexpr uint32_t kData = 0x40000000, kDataSize = 0x8000, kStackLow = 0x70000000, kStackSize = 0x1000,
                   kStack = kStackLow + 0x800;
constexpr uint32_t kState = kData + 0x100, kGlobal = kData + 0x200, kCi = kData + 0x300, kFunc = kData + 0x340,
                   kClosure = kData + 0x400, kTable = kData + 0x500, kUpvalue = kData + 0x600,
                   kValue = kData + 0x700, kObject = kData + 0x780, kKeys = kData + 0x800, kNodes = kData + 0x1000,
                   kValues = kData + 0x4000;

Memory g_title, g_native;
std::vector<uint64_t> g_marks[2];
int g_side = 0;

uint64_t Mark(const Memory& memory, uint64_t g, uint64_t object) {
  g_marks[g_side].push_back(g);
  g_marks[g_side].push_back(object);
  *memory.Host(uint32_t(object) + 5) &= 0xFC;
  return 0x1234;
}
void Callee(Ctx& ctx, const Memory& memory) { ctx.r3.u64 = Mark(memory, ctx.r3.u64, ctx.r4.u64); }

void Put(uint32_t at, uint32_t v) { xdk::detail::StoreBig32(g_title, at, v); }

void Build(std::mt19937& rng) {
  for (uint32_t at = 0; at < kDataSize; at += 4) Put(kData + at, rng());
  Put(kState + 8, kValues + 16 * (rng() % 32));
  Put(kState + 12, kValues + 16 * (rng() % 8));
  Put(kState + 16, kGlobal);
  Put(kState + 20, kCi);
  Put(kCi + 4, kFunc);
  Put(kFunc, kClosure);
  *g_title.Host(kGlobal + 21) = uint8_t(rng() % 5);
  *g_title.Host(kTable + 7) = uint8_t(rng() % 7);
  Put(kTable + 16, kNodes);
  for (uint32_t i = 0; i < 64; ++i) {
    const uint32_t node = kNodes + 32 * i;
    Put(node + 8, rng() % 3 ? rng() % 9 : 0);
    Put(node + 16, kKeys + 32 * (rng() % 4));
    Put(node + 24, rng() % 4 ? 4 : rng() % 9);
    Put(node + 28, i < 63 && rng() % 3 ? kNodes + 32 * (i + 1 + rng() % (63 - i)) : 0);
  }
  Put(kUpvalue + 8, rng() % 2 ? kUpvalue + 16 : kValue);
  for (uint32_t v : {kUpvalue + 16, kValue}) {
    Put(v, kObject);
    Put(v + 8, rng() % 10 == 0 ? uint32_t(-1) : rng() % 9);
  }
  for (uint32_t at = 0; at < kStackSize; at += 4) Put(kStackLow + at, rng());
  Put(kNil + 8, 0);
  std::memcpy(g_native.Host(kData), g_title.Host(kData), kDataSize);
  std::memcpy(g_native.Host(kStackLow), g_title.Host(kStackLow), kStackSize);
  std::memcpy(g_native.Host(kNil & ~0xFFFu), g_title.Host(kNil & ~0xFFFu), 0x1000);
  g_marks[0].clear(), g_marks[1].clear();
}

bool Same() {
  return !std::memcmp(g_title.Host(kData), g_native.Host(kData), kDataSize) &&
         !std::memcmp(g_title.Host(kStackLow), g_native.Host(kStackLow), kStackSize) && g_marks[0] == g_marks[1];
}

struct Count {
  uint32_t calls = 0, different = 0;
  void Add(bool same) { ++calls, different += !same; }
};

void Index(std::mt19937& rng, bool wrong, Count& count) {
  Build(rng);
  const uint32_t pick = rng() % 8;
  const uint32_t index = pick == 0   ? 1 + rng() % 40
                         : pick == 1 ? 0u - rng() % 40
                         : pick == 2 ? uint32_t(-10000)
                         : pick == 3 ? uint32_t(-10001)
                         : pick == 4 ? uint32_t(-10002)
                         : pick == 5 ? uint32_t(-10003) - rng() % 300
                         : pick == 6 ? 0x80000000u
                                     : rng();
  Ctx ctx{};
  ctx.r3.u64 = kState, ctx.r4.u64 = index;
  g_side = 0;
  if (int32_t(index) > 0x100000) return;
  title::sub_824B6518(ctx, g_title);
  uint64_t r3 = 0;
  CHECK(xdk::LuaIndex2Adr(g_native, kState, index, wrong ? kNil + 16 : kNil, r3));
  count.Add(Same() && r3 == ctx.r3.u64);
}

void GetStr(std::mt19937& rng, bool wrong, Count& count) {
  Build(rng);
  const uint32_t key = kKeys + 32 * (rng() % 4);
  Ctx ctx{};
  ctx.r3.u64 = kTable, ctx.r4.u64 = key;
  title::sub_824BEAE0(ctx, g_title);
  uint64_t r3 = 0;
  CHECK(xdk::LuaHGetStr(g_native, kTable, key, wrong ? kNil + 16 : kNil, r3));
  count.Add(Same() && r3 == ctx.r3.u64);
}

void GetTm(std::mt19937& rng, bool wrong, Count& count) {
  Build(rng);
  const uint32_t name = kKeys + 32 * (rng() % 4), event = rng() % 16 ? rng() % 8 : 32 + rng() % 8;
  const uint32_t lr = rng();
  const uint64_t r30 = uint64_t(rng()) << 32 | rng(), r31 = uint64_t(rng()) << 32 | rng();
  Ctx ctx{};
  ctx.r1.u64 = kStack, ctx.lr = lr, ctx.r30.u64 = r30, ctx.r31.u64 = r31;
  ctx.r3.u64 = kTable, ctx.r4.u64 = event, ctx.r5.u64 = name;
  title::sub_824BC6B8(ctx, g_title);
  uint64_t r3 = 0;
  CHECK(xdk::LuaTGetTm(g_native, kStack, lr, r30, r31, kTable, wrong ? event + 1 : event, name, kNil, r3));
  count.Add(Same() && r3 == ctx.r3.u64 && ctx.r1.u64 == kStack && ctx.r30.u64 == r30 && ctx.r31.u64 == r31 &&
            ctx.lr == lr && ctx.r12.u64 == lr);
}

void Barrier(std::mt19937& rng, bool wrong, Count& count) {
  Build(rng);
  const uint32_t value = kValue + 32;
  Ctx ctx{};
  ctx.r3.u64 = kState, ctx.r4.u64 = kObject, ctx.r5.u64 = value;
  g_side = 0;
  title::sub_824BB2C8(ctx, g_title);
  g_side = 1;
  uint64_t r3 = 0;
  CHECK(xdk::LuaBarrierF(g_native, kState, wrong ? kObject + 32 : kObject, wrong ? value + 32 : value, r3,
                         [](uint64_t g, uint64_t o) { return Mark(g_native, g, o); }));
  count.Add(Same() && r3 == ctx.r3.u64);
}

void Link(std::mt19937& rng, bool wrong, Count& count) {
  Build(rng);
  if (rng() % 2) *g_title.Host(kUpvalue + 5) &= 0xF8, *g_native.Host(kUpvalue + 5) &= 0xF8;
  Ctx ctx{};
  ctx.r3.u64 = kState, ctx.r4.u64 = kUpvalue;
  g_side = 0;
  title::sub_824BB348(ctx, g_title);
  g_side = 1;
  uint64_t r3 = kState;
  const uint32_t upvalue = wrong ? kUpvalue + 64 : kUpvalue;
  if (wrong) Put(kUpvalue + 72, kValue), xdk::detail::StoreBig32(g_native, kUpvalue + 72, kValue);
  CHECK(xdk::LuaLinkUpvalue(g_native, r3, upvalue, [](uint64_t g, uint64_t o) { return Mark(g_native, g, o); }));
  count.Add(Same() && r3 == ctx.r3.u64);
}

void Run(const char* name, void (*one)(std::mt19937&, bool, Count&), uint32_t seed) {
  std::mt19937 rng(seed);
  Count count, control;
  for (uint32_t i = 0; i < 20000; ++i) one(rng, false, count);
  for (uint32_t i = 0; i < 2000; ++i) one(rng, true, control);
  std::printf("%s: %u calls, %u different; control %u of %u different\n", name, count.calls, count.different,
              control.different, control.calls);
  CHECK(count.calls > 10000 && !count.different);
  CHECK(control.different > 0);
}

void Declines() {
  std::mt19937 rng(7);
  Build(rng);
  constexpr uint32_t kBad = 0x7F000000;
  const auto mark = [](uint64_t g, uint64_t o) { return Mark(g_native, g, o); };
  g_side = 1;
  uint64_t r3 = 5;
  CHECK(!xdk::LuaHGetStr(g_native, kBad, kKeys, kNil, r3));
  CHECK(!xdk::LuaIndex2Adr(g_native, kBad, 1, kNil, r3));
  CHECK(!xdk::LuaTGetTm(g_native, 64, 0, 0, 0, kTable, 1, kKeys, kNil, r3));
  CHECK(!xdk::LuaTGetTm(g_native, kStack, 0, 0, 0, kBad, 1, kKeys, kNil, r3));
  CHECK(!xdk::LuaBarrierF(g_native, kState, kBad, kValue, r3, mark));
  r3 = kState;
  CHECK(!xdk::LuaLinkUpvalue(g_native, r3, kBad, mark));
  CHECK(!xdk::LuaLinkUpvalue(g_native, r3, kGlobal, mark));
  CHECK(r3 == kState);
  Put(kCi + 4, kBad), xdk::detail::StoreBig32(g_native, kCi + 4, kBad);
  CHECK(!xdk::LuaIndex2Adr(g_native, kState, uint32_t(-10001), kNil, r3));
  CHECK(Same());
}

}  // namespace

int main() {
  for (Memory* m : {&g_title, &g_native}) {
    if (!leaf_space::Reserve(*m) || !leaf_space::Commit(*m, kData, kDataSize) ||
        !leaf_space::Commit(*m, kStackLow, kStackSize) || !leaf_space::Commit(*m, kNil & ~0xFFFu, 0x1000)) {
      std::printf("xdk_lua_leaf_tests: could not map the guest memory\n");
      return 1;
    }
  }
  Run("index2adr", Index, 0x824B6518);
  Run("luaH_getstr", GetStr, 0x824BEAE0);
  Run("luaT_gettm", GetTm, 0x824BC6B8);
  Run("luaC_barrierf", Barrier, 0x824BB2C8);
  Run("luaC_linkupval", Link, 0x824BB348);
  Declines();
  return xdk_test::Finish("xdk_lua_leaf_tests");
}
