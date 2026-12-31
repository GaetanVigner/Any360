// xdk::XapiGetProcessHeap (any360/xdk/xapi_heap.h) against Forza Motorsport 2's own GetProcessHeap, modelled by
// tools/ppc_model.py at build time. Compared: r3 and the words around the global.
// Control: the native given the next word as the global.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

#include "any360/xdk/ppc_model.h"
#include "any360/xdk/xapi_heap.h"

#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_xapi_heap_models.h"
#include "xdk_leaf_space.h"
#include "xdk_test.h"

namespace {

using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;
namespace title = any360::xdk::reference::forza2_heap;

constexpr uint32_t kGlobal = 0x82A78CF4;

}  // namespace

int main() {
  xdk::Memory memory;
  if (!leaf_space::Reserve(memory) || !leaf_space::Commit(memory, kGlobal & ~0xFFFu, 0x1000)) {
    std::printf("xdk_xapi_heap_tests: could not map the guest memory\n");
    return 1;
  }
  std::mt19937 rng(17);
  uint32_t control = 0;
  for (uint32_t i = 0; i < 1000; ++i) {
    for (uint32_t at = kGlobal - 8; at <= kGlobal + 8; at += 4) xdk::detail::StoreBig32(memory, at, rng());
    uint8_t before[20];
    std::memcpy(before, memory.Host(kGlobal - 8), sizeof before);
    Ctx ctx{};
    ctx.r3.u64 = rng();
    title::sub_824117B8(ctx, memory);
    uint64_t r3 = 0;
    CHECK(xdk::XapiGetProcessHeap(memory, kGlobal, r3));
    CHECK(r3 == ctx.r3.u64);
    CHECK(!std::memcmp(before, memory.Host(kGlobal - 8), sizeof before));
    CHECK(xdk::XapiGetProcessHeap(memory, kGlobal + 4, r3));
    control += r3 != ctx.r3.u64;
  }
  CHECK(control > 900);
  uint64_t r3 = 5;
  CHECK(!xdk::XapiGetProcessHeap(memory, 0x7F000000, r3));
  CHECK(r3 == 5);
  return xdk_test::Finish("xdk_xapi_heap_tests");
}
