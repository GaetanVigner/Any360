// The Lionhead dither and noise-shaping block, native (any360/engines/lionhead/noise_shaping.h), against its reference
// model (noise_shaping_reference.h: the filter in its direct form, recomputed for every sample) on every byte the call
// writes outside its frame; and the native with its samples run fast against the native with every sample through the
// function's statements, every register and every byte (the frame included), the samples run fast counted.
#include <cstdio>

#include "any360/engines/lionhead/noise_shaping_reference.h"
#include "lionhead_noise_shaping_harness.h"

using namespace lionhead_noise_test;

namespace {

// A case is plain enough that every sample but each channel's last runs fast.
bool AllFast(const Case& c) {
  return c.shaping && c.values == Values::kAudio && !c.ramp && !c.sick_line &&
         (c.layout == Layout::kInPlace || c.layout == Layout::kApart || c.layout == Layout::kOutBelowIn ||
          c.layout == Layout::kOutAboveIn) &&
         c.scale >= 1.0 && c.scale <= 2147483648.0;
}

int g_declined = 0, g_cases = 0;

void RunCase(Guest& a, Guest& b, const lh::NoiseShapingBuild& build, const Case& c, uint64_t seed) {
  a.Clear(), b.Clear();
  Ctx ca, cb;
  LayOut(a, c, seed, ca);
  LayOut(b, c, seed, cb);
  ++g_cases;
  if (!lh::NoiseShapingPlanned(a.M(), build, ca.r1.u32, ca.r3.u32, ca.r4.u32, ca.r5.u32, ca.r6.u32)) {
    ++g_declined;
    return;
  }
  // The native against the model.
  const uint64_t fast_before = lh::noise_shaping::g_fast_samples.load();
  const uint64_t parallel_before = lh::noise_shaping::g_parallel_channels.load();
  WithCsr(ca, [&] { lh::NoiseShapeBlock(ca, a.M(), build); });
  const uint64_t fast = lh::noise_shaping::g_fast_samples.load() - fast_before;
  const uint64_t parallel = lh::noise_shaping::g_parallel_channels.load() - parallel_before;
  Ctx unused = cb;
  unused.fpscr.csr &= ~0x8040u;  // (the function clears the flush bit first)
  WithCsr(unused, [&] { lh::reference::NoiseShapeBlock(b.M(), build, cb.r3.u32, cb.r4.u32, cb.r5.u32, cb.r6.u32); });
  std::memcpy(b.base + c.r1 - 0x1000, a.base + c.r1 - 0x1000, 0x1100);  // (the model keeps no frame)
  const uint32_t model_at = MemoryDifference(a, b);
  CHECK(model_at == 0);
  if (model_at) std::printf("  case seed %llX order %d count %u: the model differs at %08X\n", (unsigned long long)seed, c.order, c.count, model_at);
  if (AllFast(c)) {
    const uint64_t expected = c.count > 1 ? uint64_t(c.channels) * (c.count - 1) : 0;
    CHECK(fast == expected);
    // Every channel after the first runs beside it.
    const uint64_t beside = c.count > 1 && c.channels > 1 ? uint64_t(c.channels - 1) : 0;
    CHECK(parallel == beside);
    if (parallel != beside) std::printf("  case seed %llX: %llu channels beside, %llu expected\n", (unsigned long long)seed, (unsigned long long)parallel, (unsigned long long)beside);
    if (fast != expected) {
      std::printf("  case seed %llX: %llu fast samples, %llu expected; scale %g, last outputs", (unsigned long long)seed, (unsigned long long)fast, (unsigned long long)expected, c.scale);
      for (int ch = 0; ch < c.channels; ++ch) std::printf(" %g", std::bit_cast<double>(lh::noise_shaping::Load64(a.M(), kState + 88 + 8 * ch)));
      std::printf("\n");
    }
  }
  // Channels that share a filter, or whose writes reach another channel's input or delay line, never run side by side.
  if (c.layout == Layout::kChained || c.layout == Layout::kSharedFilter || c.layout == Layout::kOutOverNextLine) {
    CHECK(parallel == 0);
  }
  // The native with every sample through the statements.
  b.Clear();
  LayOut(b, c, seed, cb);
  lh::noise_shaping::g_force_statements = true;
  WithCsr(cb, [&] { lh::NoiseShapeBlock(cb, b.M(), build); });
  lh::noise_shaping::g_force_statements = false;
  const char* reg = RegisterDifference(ca, cb);
  const uint32_t at = MemoryDifference(a, b);
  CHECK(reg == nullptr);
  CHECK(at == 0);
  if (reg || at) std::printf("  case seed %llX order %d count %u: fast and statements differ (%s, %08X)\n", (unsigned long long)seed, c.order, c.count, reg ? reg : "-", at);
}

}  // namespace

int main() {
  ReportFaults();
  Guest a, b;
  const lh::NoiseShapingBuild build = LayOutConstants(a);
  LayOutConstants(b);
  const std::vector<Case> cases = Cases();
  uint64_t seed = 1;
  for (const Case& c : cases) {
    for (int k = 0; k < 3; ++k) RunCase(a, b, build, c, seed++);
  }
  // Blocks in sequence: the state one call leaves is the next call's (the generator, the delay lines, the last outputs).
  {
    Case c;
    c.channels = 2, c.count = 256, c.order = 31;
    a.Clear(), b.Clear();
    Ctx ca, cb;
    LayOut(a, c, 0x5E0, ca);
    LayOut(b, c, 0x5E0, cb);
    for (int block = 0; block < 40; ++block) {
      Ctx na = ca, nb = cb;
      std::mt19937_64 rng(block);
      for (int ch = 0; ch < c.channels; ++ch) {
        const uint32_t in = kIns + ch * kChannelStride + 32;
        for (uint32_t i = 0; i < c.count; ++i) {
          const float v = float(std::sin(0.01 * (block * 256 + i) * (ch + 1)) * 0.7 + (rng() % 1000) * 1e-5);
          a.WF(in + 4 * i, v), b.WF(in + 4 * i, v);
        }
      }
      WithCsr(na, [&] { lh::NoiseShapeBlock(na, a.M(), build); });
      Ctx unused = nb;
      WithCsr(unused, [&] { lh::reference::NoiseShapeBlock(b.M(), build, nb.r3.u32, nb.r4.u32, nb.r5.u32, nb.r6.u32); });
      std::memcpy(b.base + c.r1 - 0x1000, a.base + c.r1 - 0x1000, 0x1100);
      CHECK(MemoryDifference(a, b) == 0);
    }
  }
  std::printf("lionhead_noise_shaping_tests: %d cases, %d declined\n", g_cases, g_declined);
  return Finish("lionhead_noise_shaping_tests");
}
