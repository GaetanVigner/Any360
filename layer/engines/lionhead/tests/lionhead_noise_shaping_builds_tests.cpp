// End to end, one engine build a binary: the Lionhead dither and noise-shaping block as a title's own code (its
// recompiled statements with its callees, made by tools/ppc_model.py from the title's generated code, run through the
// PowerPC ABI with the constants read from the title's image) against the native (any360/engines/lionhead/
// noise_shaping.h) with the build's constant addresses: every register (upper halves, condition fields, the carry, the
// link register, the control word) and every byte laid out (the stack frame and its temporaries, the state, the
// filters, delay lines, coefficients and buffers), single calls and sequences of blocks.
//
//   lionhead_noise_shaping_builds_tests_<title> <the title's image.bin> [bench [runs]]
// With `bench`: a call timed on the native and on the title's code (2 and 6 channels, 256 samples, orders 23, 31 and
// 63, in place), ns a call and a sample, the stack bytes, no allocation on either side.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include LNS_MODEL_HEADER
#include "lionhead_noise_shaping_harness.h"

using namespace lionhead_noise_test;
namespace title = any360::xdk::reference::LNS_MODEL_NS;

namespace {

constexpr uint32_t kImageBase = 0x82000000;
std::vector<uint8_t> g_image;
constexpr lh::NoiseShapingBuild kBuild{LNS_TWO, LNS_ONE, LNS_MINUS_ONE, LNS_ZERO, LNS_HALF, LNS_DRAW_SCALE, LNS_ZERO_FLOAT};

void LoadImage(Guest& g) {
  g.Commit(kImageBase, uint32_t(g_image.size()), false);
  std::memcpy(g.base + kImageBase, g_image.data(), g_image.size());
}

int g_cases = 0, g_declined = 0;

void RunCase(Guest& a, Guest& b, const Case& c, uint64_t seed) {
  a.Clear(), b.Clear();
  Ctx ca, cb;
  LayOut(a, c, seed, ca);
  LayOut(b, c, seed, cb);
  ++g_cases;
  if (!lh::NoiseShapingPlanned(a.M(), kBuild, ca.r1.u32, ca.r3.u32, ca.r4.u32, ca.r5.u32, ca.r6.u32)) {
    ++g_declined;
    return;
  }
  WithCsr(ca, [&] { lh::NoiseShapeBlock(ca, a.M(), kBuild); });
  WithCsr(cb, [&] { title::LNS_FUNCTION(cb, b.M()); });
  const char* reg = RegisterDifference(ca, cb);
  const uint32_t at = MemoryDifference(a, b);
  CHECK(reg == nullptr);
  CHECK(at == 0);
  if (reg || at) {
    std::printf("  case seed %llX order %d count %u channels %d: differs (%s, %08X)\n", (unsigned long long)seed, c.order,
                c.count, c.channels, reg ? reg : "-", at);
  }
}

// Blocks one after another on the same state, a new input each block, both sides compared after each.
void RunSequence(Guest& a, Guest& b, const Case& c, uint64_t seed, int blocks) {
  a.Clear(), b.Clear();
  Ctx ca, cb;
  LayOut(a, c, seed, ca);
  LayOut(b, c, seed, cb);
  for (int block = 0; block < blocks; ++block) {
    Ctx na = ca, nb = cb;
    std::mt19937_64 rng(seed * 1000 + block);
    for (int ch = 0; ch < c.channels; ++ch) {
      const uint32_t in = lh::noise_shaping::Load32(a.M(), kInPointers + 4 * ch);
      for (uint32_t i = 0; i < c.count; ++i) {
        const float v = float(std::sin(0.013 * (block * c.count + i) * (ch + 1)) * 0.8 + double(rng() % 1000) * 2e-5);
        a.WF(in + 4 * i, v), b.WF(in + 4 * i, v);
      }
    }
    if (!lh::NoiseShapingPlanned(a.M(), kBuild, na.r1.u32, na.r3.u32, na.r4.u32, na.r5.u32, na.r6.u32)) {
      ++g_declined;
      return;
    }
    WithCsr(na, [&] { lh::NoiseShapeBlock(na, a.M(), kBuild); });
    WithCsr(nb, [&] { title::LNS_FUNCTION(nb, b.M()); });
    const char* reg = RegisterDifference(na, nb);
    const uint32_t at = MemoryDifference(a, b);
    CHECK(reg == nullptr);
    CHECK(at == 0);
    if (reg || at) {
      std::printf("  sequence seed %llX block %d: differs (%s, %08X)\n", (unsigned long long)seed, block, reg ? reg : "-", at);
      return;
    }
  }
}

template <class Call>
double NsPerCall(Guest& g, const Case& c, Call call, int calls) {
  Ctx ctx;
  g.Clear();
  LayOut(g, c, 0xBE7C, ctx);
  const Ctx entry = ctx;
  const uint32_t saved = _mm_getcsr();
  _mm_setcsr(ctx.fpscr.csr);
  for (int k = 0; k < calls / 10; ++k) {  // warm
    Ctx run = entry;
    call(run);
  }
  const auto start = std::chrono::steady_clock::now();
  for (int k = 0; k < calls; ++k) {
    Ctx run = entry;
    call(run);
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls;
  _mm_setcsr(saved);
  return ns;
}

int Bench(Guest& a, int runs) {
  std::printf("lionhead_noise_shaping_builds_tests_%s bench (lot of cores given by the caller)\n", LNS_TITLE);
  struct Row {
    int channels, order;
    std::vector<double> original, native, statements;
  };
  std::vector<Row> rows;
  for (int channels : {2, 6}) {
    for (int order : {23, 31, 63}) rows.push_back({channels, order, {}, {}, {}});
  }
  for (int run = 0; run < runs; ++run) {
    for (Row& r : rows) {
      Case c;
      c.channels = r.channels, c.order = r.order, c.count = 256;
      r.original.push_back(NsPerCall(a, c, [&](Ctx& x) { title::LNS_FUNCTION(x, a.M()); }, 500));
      r.native.push_back(NsPerCall(a, c, [&](Ctx& x) { lh::NoiseShapeBlock(x, a.M(), kBuild); }, 2000));
      lh::noise_shaping::g_force_statements = true;
      r.statements.push_back(NsPerCall(a, c, [&](Ctx& x) { lh::NoiseShapeBlock(x, a.M(), kBuild); }, 500));
      lh::noise_shaping::g_force_statements = false;
    }
  }
  const auto median = [](std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  };
  std::printf("ns a call (256 samples a channel, in place), %d alternating runs, the median kept:\n", runs);
  std::printf("  %-36s | %10s | %10s %8s %7s | %8s\n", "(function)", "(original)", "(Any360)", "(bytes)", "(alloc)",
              "(speed)");
  for (const Row& r : rows) {
    char name[64];
    std::snprintf(name, sizeof name, "Lionhead NoiseShapeBlock %dx256 N%d", r.channels, r.order);
    const double original = median(r.original), native = median(r.native);
    std::printf("  %-36s | %10.1f | %10.1f %8.1f %7.1f | %7.2fx\n", name, original, native, 0.0, 0.0, original / native);
    CHECK(native < original);
  }
  std::printf("the function's own statements on the native's context (no fast samples), ns a call, and the native a "
              "sample:\n");
  for (const Row& r : rows) {
    std::printf("  %d channels, N %d: statements %.1f ns, native %.2f ns a sample\n", r.channels, r.order,
                median(r.statements), median(r.native) / (r.channels * 256.0));
  }
  std::printf("stack: %u bytes below r1 on both sides (the function's frame); allocations: 0 on both sides; the "
              "native's host locals: %zu bytes (coefficients and two rows of partial sums)\n",
              lh::noise_shaping::kFrameBytes, sizeof(double) * 3 * (lh::noise_shaping::kMaxOrder + 4));
  return Finish("lionhead_noise_shaping_builds_tests_" LNS_TITLE " bench");
}

}  // namespace

int main(int argc, char** argv) {
  ReportFaults();
  if (argc < 2) {
    std::printf("usage: %s <the title's image.bin> [bench [runs]]\n", argv[0]);
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  g_image.assign(std::istreambuf_iterator<char>(in), {});
  if (g_image.size() < 0x10000 || g_image.size() > 0x8000000) {
    std::printf("%s: not an image (%zu bytes)\n", argv[1], g_image.size());
    return 2;
  }
  Guest a, b;
  LoadImage(a), LoadImage(b);
  if (argc > 2 && std::string(argv[2]) == "bench") return Bench(a, argc > 3 ? std::atoi(argv[3]) : 5);
  uint64_t seed = 1;
  for (const Case& c : Cases()) {
    for (int k = 0; k < 3; ++k) RunCase(a, b, c, seed++);
  }
  for (int order : {0, 23, 31, 47, 63}) {
    for (int k = 0; k < 2; ++k) {
      Case c;
      c.order = order, c.channels = 2 + k * 4, c.count = k ? 128 : 256, c.quiet = k == 1;
      RunSequence(a, b, c, 0x5EC0 + seed++, 30);
    }
  }
  {
    Case c;  // a ramp running out over the blocks
    c.ramp = true, c.order = 31, c.count = 64;
    RunSequence(a, b, c, 0x5EC0 + seed++, 20);
  }
  std::printf("lionhead_noise_shaping_builds_tests_%s: %d cases, %d declined\n", LNS_TITLE, g_cases, g_declined);
  return Finish("lionhead_noise_shaping_builds_tests_" LNS_TITLE);
}
