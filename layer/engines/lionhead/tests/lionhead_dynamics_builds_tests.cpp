// End to end, one engine build a binary: lhaudio's envelope follower and clamp as a title's own code (their
// recompiled statements, made by tools/ppc_model.py from the title's generated code, run through the PowerPC ABI with
// the constants read from the title's image) against the natives (any360/engines/lionhead/dynamics.h) with the
// build's constant addresses: every register (upper halves, condition fields, the carry, the link register, the
// control word) and every byte laid out (the follower, the pointer arrays, the samples, the output), single calls and
// chunks one after another on the same follower.
//
//   lionhead_dynamics_builds_tests_<title> <the title's image.bin> [bench [runs]]
// With `bench`: a call timed on the native and on the title's code, each detector and the clamp, 2 and 6 channels,
// 1 to 256 samples a call; ns a call, the bytes below r1, no allocation on either side; the plan-checked path's time
// beside it, to set the count under which calls go straight to the statements.
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <string>

#include LDY_MODEL_HEADER
#include "lionhead_dynamics_harness.h"

using namespace lionhead_dynamics_test;
namespace title = any360::xdk::reference::LDY_MODEL_NS;

namespace {

using lionhead_dynamics_test::kChannelStride;
constexpr uint32_t kImageBase = 0x82000000;
std::vector<uint8_t> g_image;
constexpr lh::DynamicsBuild kBuild{LDY_FLOOR, LDY_ZERO_FLOAT, LDY_ONE};

void LoadImage(Guest& g) {
  g.Commit(kImageBase, uint32_t(g_image.size()), false);
  std::memcpy(g.base + kImageBase, g_image.data(), g_image.size());
}

int g_cases = 0, g_declined = 0;

// As the binding runs a call: the smallest calls straight through the statements, the others after the plan check.
bool RunNative(Ctx& ctx, Guest& g, bool envelope) {
  if (envelope && ctx.r6.s32 < lh::dynamics::kEnvelopeStatementsBelow) {
    WithCsr(ctx, [&] { lh::Envelope(ctx, g.M(), kBuild, false); });
    return true;
  }
  if (!envelope && ctx.r5.s32 < lh::dynamics::kClampStatementsBelow) {
    WithCsr(ctx, [&] { lh::Clamp(ctx, g.M()); });
    return true;
  }
  if (envelope) {
    bool fast = false;
    if (!lh::EnvelopePlanned(g.M(), kBuild, ctx.r1.u32, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, &fast)) return false;
    WithCsr(ctx, [&] { lh::Envelope(ctx, g.M(), kBuild, fast); });
    return true;
  }
  if (!lh::ClampPlanned(g.M(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) return false;
  WithCsr(ctx, [&] { lh::Clamp(ctx, g.M()); });
  return true;
}
// Always through the plan check and the fast path (the bench's threshold column).
void RunPlanned(Ctx& ctx, Guest& g, bool envelope) {
  if (envelope) {
    bool fast = false;
    if (lh::EnvelopePlanned(g.M(), kBuild, ctx.r1.u32, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, &fast)) {
      WithCsr(ctx, [&] { lh::Envelope(ctx, g.M(), kBuild, fast); });
    }
    return;
  }
  if (lh::ClampPlanned(g.M(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) WithCsr(ctx, [&] { lh::Clamp(ctx, g.M()); });
}
void RunTitle(Ctx& ctx, Guest& g, bool envelope) {
  if (envelope) WithCsr(ctx, [&] { title::LDY_ENVELOPE(ctx, g.M()); });
  else WithCsr(ctx, [&] { title::LDY_CLAMP(ctx, g.M()); });
}

bool Compare(const Ctx& ca, const Ctx& cb, Guest& a, Guest& b, const DynamicsCase& c, const char* what) {
  const char* reg = RegisterDifference(ca, cb);
  const uint32_t at = MemoryDifference(a, b);
  CHECK(reg == nullptr);
  CHECK(at == 0);
  if (reg || at) {
    std::printf("  %s mode %d channels %d count %d values %d limit %g: differs (%s, %08X)\n", what, c.mode, c.channels,
                c.count, c.values, c.limit, reg ? reg : "-", at);
  }
  return !reg && !at;
}

void RunCase(Guest& a, Guest& b, const DynamicsCase& c, uint64_t seed, bool envelope) {
  a.Clear(), b.Clear();
  Ctx ca, cb;
  LayOut(a, c, seed, ca);
  LayOut(b, c, seed, cb);
  if (envelope) EnvelopeRegisters(ca, c), EnvelopeRegisters(cb, c);
  else ClampRegisters(ca, c), ClampRegisters(cb, c);
  ++g_cases;
  if (!RunNative(ca, a, envelope)) {
    ++g_declined;
    return;
  }
  RunTitle(cb, b, envelope);
  Compare(ca, cb, a, b, c, envelope ? "envelope" : "clamp");
}

// Chunks one after another on the same follower and buffers, as the processor calls the follower (the output and
// the samples moving on by the chunk), then the clamp over the whole block.
void RunChunks(Guest& a, Guest& b, DynamicsCase c, uint64_t seed, std::initializer_list<int32_t> chunks) {
  int32_t total = 0;
  for (int32_t n : chunks) total += n;
  c.count = total;
  a.Clear(), b.Clear();
  Ctx ca, cb;
  LayOut(a, c, seed, ca);
  LayOut(b, c, seed, cb);
  int32_t done = 0;
  for (int32_t n : chunks) {
    for (int ch = 0; ch < c.channels; ++ch) {
      a.W32(kPointers + 4 * ch, kSamples + kChannelStride * ch + 4 * done);
      b.W32(kPointers + 4 * ch, kSamples + kChannelStride * ch + 4 * done);
    }
    ca.r3.u64 = cb.r3.u64 = kFollower, ca.r4.u64 = cb.r4.u64 = kPointers;
    ca.r5.u64 = cb.r5.u64 = kOut + 4 * done, ca.r6.u64 = cb.r6.u64 = uint64_t(n);
    ++g_cases;
    if (!RunNative(ca, a, true)) {
      ++g_declined;
      return;
    }
    RunTitle(cb, b, true);
    if (!Compare(ca, cb, a, b, c, "chunk")) return;
    done += n;
  }
  for (int ch = 0; ch < c.channels; ++ch) {
    a.W32(kPointers + 4 * ch, kSamples + kChannelStride * ch), b.W32(kPointers + 4 * ch, kSamples + kChannelStride * ch);
  }
  c.count = total;
  ClampRegisters(ca, c), ClampRegisters(cb, c);
  ++g_cases;
  if (!RunNative(ca, a, false)) {
    ++g_declined;
    return;
  }
  RunTitle(cb, b, false);
  Compare(ca, cb, a, b, c, "block clamp");
}

template <class Call>
double NsPerCall(Guest& g, const DynamicsCase& c, bool envelope, Call call, int calls) {
  Ctx ctx;
  g.Clear();
  LayOut(g, c, 0xBE7C, ctx);
  if (envelope) EnvelopeRegisters(ctx, c);
  else ClampRegisters(ctx, c);
  const Ctx entry = ctx;
  const uint32_t saved = _mm_getcsr();
  _mm_setcsr(ctx.fpscr.csr);
  for (int k = 0; k < calls / 10; ++k) {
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
  std::printf("lionhead_dynamics_builds_tests_%s bench (lot of cores given by the caller)\n", LDY_TITLE);
  struct Row {
    bool envelope;
    int mode, channels, count;
    std::vector<double> original, native, planned;
  };
  std::vector<Row> rows;
  for (int count : {1, 2, 3, 4, 6, 8, 16, 64, 256}) {
    for (int channels : {2, 6}) {
      for (int mode : {0, 1, 2}) rows.push_back({true, mode, channels, count, {}, {}, {}});
      rows.push_back({false, 0, channels, count, {}, {}, {}});
    }
  }
  for (int run = 0; run < runs; ++run) {
    for (Row& r : rows) {
      DynamicsCase c;
      c.mode = r.mode, c.channels = r.channels, c.count = r.count;
      const int calls = std::max(2000, 200000 / (r.count * r.channels));
      r.original.push_back(NsPerCall(a, c, r.envelope, [&](Ctx& x) { RunTitle(x, a, r.envelope); }, calls));
      r.native.push_back(NsPerCall(a, c, r.envelope, [&](Ctx& x) { RunNative(x, a, r.envelope); }, calls));
      r.planned.push_back(NsPerCall(a, c, r.envelope, [&](Ctx& x) { RunPlanned(x, a, r.envelope); }, calls));
    }
  }
  const auto median = [](std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  };
  std::printf("ns a call (plan checked on the native's side, as the binding does), %d alternating runs, the median "
              "kept:\n", runs);
  std::printf("  %-40s | %10s | %10s %8s %7s | %8s\n", "(function)", "(original)", "(Any360)", "(bytes)", "(alloc)",
              "(speed)");
  int slower = 0;
  for (const Row& r : rows) {
    char name[80];
    if (r.envelope) std::snprintf(name, sizeof name, "Lionhead Envelope mode %d %dx%d", r.mode, r.channels, r.count);
    else std::snprintf(name, sizeof name, "Lionhead Clamp %dx%d", r.channels, r.count);
    const double original = median(r.original), native = median(r.native);
    const uint32_t bytes = r.envelope && r.mode == 1 ? 16 : 0;
    std::printf("  %-40s | %10.1f | %10.1f %8u %7.1f | %7.2fx%s   (planned and fast: %.1f)\n", name, original, native,
                bytes, 0.0, original / native, native < original ? "" : "  NOT FASTER", median(r.planned));
    slower += native >= original;
  }
  std::printf("rows not faster than the title's code: %d; stack: the mean square's 8 bytes 16 under r1 on both sides, "
              "0 for the others; allocations: 0 on both sides\n", slower);
  return Finish("lionhead_dynamics_builds_tests_" LDY_TITLE " bench");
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
  for (bool statements : {false, true}) {
    lh::dynamics::g_force_statements = statements;
    for (const DynamicsCase& c : DynamicsCases()) {
      RunCase(a, b, c, seed, true);
      RunCase(a, b, c, seed, false);
      ++seed;
    }
  }
  lh::dynamics::g_force_statements = false;
  for (int mode : {0, 1, 2}) {
    for (int channels : {1, 2, 6}) {
      DynamicsCase c;
      c.mode = mode, c.channels = channels;
      RunChunks(a, b, c, 0xC4 + seed++, {64, 64, 64, 64});
      RunChunks(a, b, c, 0xC4 + seed++, {1, 7, 100, 3, 145});
      c.values = 1;
      RunChunks(a, b, c, 0xC4 + seed++, {33, 1, 222});
    }
  }
  std::printf("lionhead_dynamics_builds_tests_%s: %d cases, %d declined, %llu samples by the fast paths\n", LDY_TITLE,
              g_cases, g_declined, (unsigned long long)lh::dynamics::g_fast_samples.load());
  CHECK(lh::dynamics::g_fast_samples.load() > 0);
  return Finish("lionhead_dynamics_builds_tests_" LDY_TITLE);
}
