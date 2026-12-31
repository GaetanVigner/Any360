// The array construction and destruction helpers (any360/xdk/crt_vector_iterator.h) against Need for Speed: Most
// Wanted's own two functions, modelled by tools/ppc_model.py at build time. The function they call is a stand-in, the
// same on both sides: it notes the registers it receives, spills them below its r1 and changes the element. Compared:
// every byte, the calls in order, and the registers after.
// Control: the native given another helper address, so another return address for its calls.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#include "any360/xdk/crt_vector_iterator.h"
#include "any360/xdk/ppc_model.h"

namespace {
void Callee(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory& memory, uint32_t target);
}
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) ::Callee(ctx, base, target)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_vector_iterator_models.h"
#include "xdk_test.h"

namespace {

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;
namespace title = any360::xdk::reference::nfsmw_vector_iterator;

constexpr uint32_t kElements = 0x10000, kFunction = 0x82345678;

struct Note {
  uint64_t target, r1, r3, lr, r28, r29, r30, r31;
  bool operator==(const Note&) const = default;
};
std::vector<Note> g_notes;

void Callee(Ctx& ctx, const Memory& memory, uint32_t target) {
  using namespace any360::xdk::ppc_model;
  g_notes.push_back({target, ctx.r1.u64, ctx.r3.u64, ctx.lr, ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64});
  Store32(memory, ctx.r1.u32 - 8, uint32_t(ctx.lr));
  Store64(memory, ctx.r1.u32 - 16, ctx.r31.u64);
  Store64(memory, ctx.r1.u32 - 24, ctx.r29.u64);
  const uint32_t element = ctx.r3.u32 & 0xFFFFC;
  Store32(memory, element, Load32(memory, element) * 33 + uint32_t(g_notes.size()));
  ctx.r3.u64 = g_notes.size() * 0x1111;
  ctx.r11.u64 = ~ctx.r11.u64;
  ctx.r12.u64 += 3;
}

struct Result {
  uint64_t different = 0, calls = 0;
};

bool SameRegisters(const Ctx& a, const Ctx& b) {
  return a.r1.u64 == b.r1.u64 && a.r3.u64 == b.r3.u64 && a.r11.u64 == b.r11.u64 && a.r12.u64 == b.r12.u64 &&
         a.r28.u64 == b.r28.u64 && a.r29.u64 == b.r29.u64 && a.r30.u64 == b.r30.u64 && a.r31.u64 == b.r31.u64 &&
         a.lr == b.lr && a.ctr.u64 == b.ctr.u64 && a.cr6.lt == b.cr6.lt && a.cr6.gt == b.cr6.gt &&
         a.cr6.eq == b.cr6.eq;
}

template <bool Backwards>
void Run(xdk_test::Pair& pair, std::mt19937_64& rng, uint32_t size, uint32_t count, uint32_t wrong, Result& result) {
  Ctx start{};
  start.r1.u64 = xdk_test::kStack;
  start.r3.u64 = kElements + uint32_t(rng() % 64) * 4;
  start.r4.u64 = size, start.r5.u64 = count, start.r6.u64 = kFunction;
  start.r11.u64 = rng(), start.r28.u64 = rng(), start.r29.u64 = rng(), start.r30.u64 = rng(), start.r31.u64 = rng();
  start.lr = uint32_t(rng());

  Ctx original = start;
  g_notes.clear();
  if constexpr (Backwards) {
    title::sub_820EA730(original, pair.b);
  } else {
    title::sub_820E62E8(original, pair.b);
  }
  const std::vector<Note> expected = g_notes;

  Ctx native = start;
  g_notes.clear();
  const uint32_t at = (Backwards ? 0x820EA730u : 0x820E62E8u) + wrong;
  const auto call = [&](uint32_t target) { Callee(native, pair.a, target); };
  const bool taken = Backwards ? xdk::CrtVectorDestructorIterator(pair.a, native, at, call)
                               : xdk::CrtVectorConstructorIterator(pair.a, native, at, call);
  CHECK(taken);
  result.calls += expected.size();
  if (g_notes != expected || !SameRegisters(native, original) || !pair.SameEverywhere()) ++result.different;
  pair.native = pair.model;
}

template <bool Backwards>
void Check(xdk_test::Pair& pair) {
  std::mt19937_64 rng(Backwards ? 0x820EA730 : 0x820E62E8);
  Result result, control;
  for (uint32_t size : {0u, 4u, 8u, 12u, 36u, 112u}) {
    for (uint32_t count = 0; count <= 40; ++count) Run<Backwards>(pair, rng, size, count, 0, result);
    Run<Backwards>(pair, rng, size, 0xFFFFFFFF, 0, result);
    Run<Backwards>(pair, rng, size, 0xFFFFFF00, 0, result);
  }
  for (uint32_t count = 1; count <= 40; ++count) Run<Backwards>(pair, rng, 16, count, 4, control);
  std::printf("%s: %llu calls, %llu different; control %llu different\n", Backwards ? "destructor" : "constructor",
              (unsigned long long)result.calls, (unsigned long long)result.different,
              (unsigned long long)control.different);
  CHECK(!result.different && result.calls > 1000);
  CHECK(control.different == 40);

  const uint32_t refused[][3] = {{64, 2, kFunction}, {xdk_test::kStack, 2, 0}, {0x7F000100, 2, kFunction}};
  for (const auto& [r1, count, function] : refused) {
    Ctx ctx{};
    ctx.r1.u64 = r1, ctx.r3.u64 = kElements, ctx.r4.u64 = 8, ctx.r5.u64 = count, ctx.r6.u64 = function;
    const Ctx before = ctx;
    g_notes.clear();
    const auto call = [&](uint32_t target) { Callee(ctx, pair.a, target); };
    CHECK(!(Backwards ? xdk::CrtVectorDestructorIterator(pair.a, ctx, 0x820EA730, call)
                      : xdk::CrtVectorConstructorIterator(pair.a, ctx, 0x820E62E8, call)));
    CHECK(g_notes.empty() && SameRegisters(ctx, before) && pair.SameEverywhere());
  }
}

}  // namespace

int main() {
  xdk_test::Pair pair(0x820E62E8);
  Check<false>(pair);
  Check<true>(pair);
  return xdk_test::Finish("xdk_crt_vector_iterator_tests");
}
