// XAPI's QueryPerformanceCounter (any360/xdk/xapi.h) against the title's own function (tools/xdk_title_models.py, from
// its generated code), on a scripted time base: the same count stored, the same reads of the clock, the same r3, no
// other byte written. The control runs the other build's form, which must be caught.
// Run: xdk_xapi_clock_tests <title>   (77: the title has none here)
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
uint64_t g_script[4];
uint32_t g_reads = 0;
uint64_t NextTick() { return g_script[g_reads++ & 3]; }
}  // namespace
#define ANY360_CPU_QUERY_TIMEBASE() ::NextTick()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) ((void)0)

#include "any360/xdk/xapi.h"
#include "xdk_test.h"
#include "xdk_xapi_clock_models.h"

using namespace xdk_test;

namespace {

struct Sides {
  uint32_t calls = 0, different = 0;
};

Sides Compare(const TitleModel& model, bool rereads_zero, uint32_t seed) {
  Pair memory(seed);
  std::mt19937_64 rng(seed);
  Sides out;
  static constexpr uint64_t kEdges[] = {0, 1, 0xFFFFFFFF, 0x100000000, 0x100000001, 0xFFFFFFFF00000000, ~0ull, 0x80000000};
  for (uint32_t call = 0; call < 20000; ++call) {
    for (uint64_t& t : g_script) {
      t = rng();
      if (rng() % 4 == 0) t = kEdges[rng() % 8];
      if (rng() % 4 == 0) t &= 0xFFFFFFFF00000000ull;
    }
    const uint32_t counter = uint32_t(4096 + rng() % 65536) & (call % 5 ? ~7u : ~0u);
    any360::xdk::ppc_model::Ctx ctx;
    ctx.r3.u64 = counter;
    g_reads = 0;
    model.run(ctx, memory.b);
    const uint32_t reads = g_reads;
    g_reads = 0;
    uint64_t r3 = 0;
    const bool taken = any360::xdk::XapiQueryPerformanceCounter(memory.a, counter, rereads_zero, r3, NextTick);
    ++out.calls;
    if (!taken || r3 != ctx.r3.u64 || g_reads != reads || !memory.Same(counter, counter + 8)) {
      ++out.different;
      std::memcpy(memory.a.Host(counter), memory.b.Host(counter), 8);
    }
  }
  if (!memory.SameEverywhere()) ++out.different;
  return out;
}

void Declines() {
  uint8_t none = 0;
  const any360::xdk::Memory memory{&none, 0};
  for (const uint32_t at : {0x7F000000u, 0x7FFFFFF8u, 0x7EFFFFFCu, 0xDFFFFFFCu, 0xFFFFFFFCu}) {
    g_reads = 0;
    uint64_t r3 = 5;
    CHECK(!any360::xdk::XapiQueryPerformanceCounter(memory, at, true, r3, NextTick) && r3 == 5 && !g_reads);
  }
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "";
  uint32_t found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (*title && std::strcmp(title, m->title)) continue;
    ++found;
    const Sides ours = Compare(*m, m->flag, 11), other = Compare(*m, !m->flag, 11);
    std::printf("%s %s %08X, %s: %u calls, %u different; control, the other build's form: %u different\n", m->title,
                m->module, m->address, m->flag ? "reads again after a low half of 0" : "one read", ours.calls,
                ours.different, other.different);
    CHECK(ours.different == 0);
    CHECK(other.different > 1000);
  }
  if (!found) {
    std::printf("xdk_xapi_clock_tests: no function of %s here\n", title);
    return 77;
  }
  Declines();
  return Finish("xdk_xapi_clock_tests");
}
