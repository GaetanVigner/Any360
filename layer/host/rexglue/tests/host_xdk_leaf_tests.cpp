// The array iterators, GetProcessHeap and Lua's small functions bound as a title binds them (any360/host/xdk_natives.h):
// each handler hands the registers to its native, makes the title's calls through the lookup, and runs the function's
// own code when the native declines or the natives are off. The natives themselves are held against the titles' code
// by xdk_crt_vector_iterator_tests, xdk_xapi_heap_tests and xdk_lua_leaf_tests.
// Run: host_xdk_leaf_tests
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "any360/host/xdk_natives.h"
#include "xdk_leaf_space.h"
#include "xdk_test.h"

namespace {

using any360::host::rexglue::GuestFunction;
using namespace any360::host::rexglue::xdk;
namespace ax = any360::xdk;

constexpr uint32_t kData = 0x40000000, kStackAt = 0x70000000, kStack = kStackAt + 0x800, kBad = 0x7F000000;
constexpr uint32_t kState = kData + 0x100, kGlobal = kData + 0x200, kTable = kData + 0x500, kKey = kData + 0x800,
                   kNodes = kData + 0x1000, kObject = kData + 0x780, kUpvalue = kData + 0x600,
                   kValue = kData + 0x700, kNil = kData + 0x2000, kMarkAt = 0x824B9F00, kElementCall = 0x82345678;

struct Seen {
  uint32_t target;
  uint64_t r3, r4;
  bool operator==(const Seen&) const = default;
};
std::vector<Seen> g_seen;
uint32_t g_lookups = 0, g_originals = 0;

void Mark(PPCContext& ctx, uint8_t*) {
  g_seen.push_back({kMarkAt, ctx.r3.u64, ctx.r4.u64});
  ctx.r3.u64 = 0x1234;
}
void Element(PPCContext& ctx, uint8_t*) { g_seen.push_back({kElementCall, ctx.r3.u64, 0}); }
struct TestLookup {
  static GuestFunction Function(uint32_t address) {
    ++g_lookups;
    return address == kMarkAt ? &Mark : &Element;
  }
};
void Original(PPCContext&, uint8_t*) { ++g_originals; }

void Put(uint32_t at, uint32_t v) { ax::detail::StoreBig32(g_memory, at, v); }
uint32_t Get(uint32_t at) { return ax::detail::LoadBig32(g_memory.Host(at)); }

PPCContext Entry(uint64_t r3, uint64_t r4 = 0, uint64_t r5 = 0, uint64_t r6 = 0) {
  PPCContext ctx{};
  ctx.r1.u64 = kStack, ctx.lr = 0x82001234;
  ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5, ctx.r6.u64 = r6;
  return ctx;
}

}  // namespace

int main() {
  if (!leaf_space::Reserve(g_memory) || !leaf_space::Commit(g_memory, kData, 0x4000) ||
      !leaf_space::Commit(g_memory, kStackAt, 0x1000)) {
    std::printf("host_xdk_leaf_tests: could not map the guest memory\n");
    return 1;
  }
  g_memory.physical_offset = 0;
  g_mode = Mode::kNative;
  g_unchecked = true;
  uint8_t* const base = g_memory.base;

  auto ctx = Entry(kData + 0x300, 16, 3, kElementCall);
  CrtVectorIteratorWith<TestLookup, false>(ctx, base, &Original, 0x820E62E8);
  CHECK((g_seen == std::vector<Seen>{{kElementCall, kData + 0x300, 0},
                                     {kElementCall, kData + 0x310, 0},
                                     {kElementCall, kData + 0x320, 0}}));
  CHECK(g_lookups == 1 && ctx.r1.u64 == kStack && g_originals == 0);
  g_seen.clear();
  ctx = Entry(kData + 0x300, 16, 2, kElementCall);
  CrtVectorIteratorWith<TestLookup, true>(ctx, base, &Original, 0x820EA730);
  CHECK((g_seen == std::vector<Seen>{{kElementCall, kData + 0x310, 0}, {kElementCall, kData + 0x300, 0}}));
  CHECK(g_originals == 0);

  Put(kData + 0x40, 0x00120000);
  ctx = Entry(7);
  XapiGetProcessHeap(ctx, base, &Original, kData + 0x40);
  CHECK(ctx.r3.u64 == 0x00120000 && g_originals == 0);

  Put(kState + 8, kData + 0x3100), Put(kState + 12, kData + 0x3000), Put(kState + 16, kGlobal);
  ctx = Entry(kState, 2);
  LuaIndex2Adr(ctx, base, &Original, kNil);
  CHECK(ctx.r3.u64 == kData + 0x3010 && g_originals == 0);

  *g_memory.Host(kTable + 7) = 0;
  Put(kTable + 16, kNodes), Put(kNodes + 16, kKey), Put(kNodes + 24, 4), Put(kNodes + 28, 0), Put(kNodes + 8, 3);
  ctx = Entry(kTable, kKey);
  LuaHGetStr(ctx, base, &Original, kNil);
  CHECK(ctx.r3.u64 == kNodes && g_originals == 0);
  ctx = Entry(kTable, 1, kKey);
  LuaTGetTm(ctx, base, &Original, kNil);
  CHECK(ctx.r3.u64 == kNodes && ctx.r12.u64 == 0x82001234 && ctx.r1.u64 == kStack && g_originals == 0);

  g_seen.clear();
  *g_memory.Host(kGlobal + 21) = 1;
  ctx = Entry(kState, kObject, kValue);
  LuaBarrierFWith<TestLookup>(ctx, base, &Original, kMarkAt);
  CHECK((g_seen == std::vector<Seen>{{kMarkAt, kGlobal, kValue}}) && ctx.r3.u64 == 0x1234 && g_originals == 0);

  g_seen.clear();
  Put(kGlobal + 28, 0);
  *g_memory.Host(kUpvalue + 5) = 0;
  Put(kUpvalue + 8, kValue), Put(kValue, kObject), Put(kValue + 8, 5);
  *g_memory.Host(kObject + 5) = 1;
  ctx = Entry(kState, kUpvalue);
  LuaLinkUpvalueWith<TestLookup>(ctx, base, &Original, kMarkAt);
  CHECK((g_seen == std::vector<Seen>{{kMarkAt, kGlobal, kObject}}) && ctx.r3.u64 == 0x1234);
  CHECK(Get(kGlobal + 28) == kUpvalue && g_originals == 0);

  const auto each = [&](uint64_t bad) {
    g_seen.clear();
    auto c = Entry(bad, 16, 1, 0);
    CrtVectorIteratorWith<TestLookup, false>(c, base, &Original, 0x820E62E8);
    c = Entry(bad, 16, 1, 0);
    CrtVectorIteratorWith<TestLookup, true>(c, base, &Original, 0x820EA730);
    c = Entry(bad);
    XapiGetProcessHeap(c, base, &Original, kBad);
    c = Entry(bad, 1);
    LuaIndex2Adr(c, base, &Original, kNil);
    c = Entry(bad, kKey);
    LuaHGetStr(c, base, &Original, kNil);
    c = Entry(bad, 1, kKey);
    LuaTGetTm(c, base, &Original, kNil);
    c = Entry(bad, kObject, kValue);
    LuaBarrierFWith<TestLookup>(c, base, &Original, kMarkAt);
    c = Entry(bad, kUpvalue);
    LuaLinkUpvalueWith<TestLookup>(c, base, &Original, kMarkAt);
    CHECK(g_seen.empty() && c.r3.u64 == bad);
  };
  each(kBad);
  CHECK(g_originals == 8);
  g_unchecked = false;
  g_seen.clear();
  auto off = Entry(kState, 2);
  LuaIndex2Adr(off, base, &Original, kNil);
  LuaBarrierFWith<TestLookup>(off, base, &Original, kMarkAt);
  CHECK(g_originals == 10 && g_seen.empty() && off.r3.u64 == kState);
  g_unchecked = true;
  g_mode = Mode::kOriginal;
  each(kState);
  CHECK(g_originals == 18);
  CHECK(XapiCalls("LuaIndex2Adr") == 2 && XapiCalls("XapiGetProcessHeap") == 2);
  return xdk_test::Finish("host_xdk_leaf_tests");
}
