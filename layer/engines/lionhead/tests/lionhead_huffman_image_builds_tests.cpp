// End to end, one engine build a binary: the Lionhead engine's two Huffman block image decoders as a title's own code
// does them (its recompiled statements made into a model by tools/ppc_model.py at build time, the vector growths
// stubbed, run through the PowerPC ABI on the title's image: its block kinds, colour deltas and the level tables its
// own code makes) against the native (any360/engines/lionhead/huffman_image.h) with the build's globals
// (LH_BUILD_*), and against the reference model; streams made by the reference model (lionhead_huffman_harness.h),
// every byte outside the stack below r1 compared, the image's globals and tables included.
//
//   lionhead_huffman_image_builds_tests_<title> <the title's image.bin> [bench [runs]]
// With `bench`: a call timed on the native and on the title's code, images of 0x0 (the header and the trees only),
// 16x16, 64x64 and 256x256 texels with the title's kind of weights (the destination and the frames below r1 put
// back untimed before each call), alternating runs; ns, bytes and allocations a call, each side's memory compared
// with the other's after its last timed call, and the call's floor on this host: its dependent steps (the longest tree build's pop levels, each
// level's address the last compare's result; then each symbol decoded, a lookup that needs the previous symbol's
// length) times the host's dependent load latency, measured.
#include <chrono>
#include <fstream>
#include <memory>
#include <string>

#include "lionhead_huffman_harness.h"
#include "xdk_xaudio_builds_bench.h"

#include LH_MODEL_HEADER

using namespace lionhead_test;

namespace {

namespace model = any360::xdk::reference::LH_MODEL_NS;
constexpr uint32_t kImageBase = 0x82000000u;
constexpr lh::HuffmanImageBuild kBuild{LH_HEAP_TABLE,   LH_LEVELS_READY, LH_ALPHA_LEVELS,  LH_NIBBLE_LEVELS,
                                       LH_SMALL_LEVELS, LH_ALPHA_TABLES, LH_BLOCK_KINDS,   LH_COLOUR_DELTAS};
// The title's globals the calls write or read and its level tables' guard.
constexpr uint32_t kWindowBegin = (std::min({LH_HEAP_TABLE, LH_LEVELS_READY, LH_ALPHA_LEVELS, LH_NIBBLE_LEVELS,
                                             LH_SMALL_LEVELS, LH_ALPHA_TABLES}) & ~0xFFFu);
constexpr uint32_t kWindowEnd = (std::max({LH_HEAP_TABLE, LH_LEVELS_READY, LH_ALPHA_LEVELS, LH_NIBBLE_LEVELS,
                                           LH_SMALL_LEVELS, LH_ALPHA_TABLES}) + 0x1000) & ~0xFFFu;

std::vector<uint8_t> g_image;

struct TitleSide : Side {
  TitleSide() {
    guest.Commit(kImageBase, uint32_t(g_image.size()));
    std::memcpy(At(kImageBase), g_image.data(), g_image.size());
    // The level tables as the title's code makes them (the guard set).
    any360::xdk::ppc_model::Ctx ctx;
    ctx.r1.u64 = kStack;
    model::sub_82B8BEA0(ctx, m);
  }
};

void RunDxt1Model(Side& s, const Dxt1Call& c) {
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = c.r1, ctx.r3.u64 = c.r3, ctx.r4.u64 = c.r4, ctx.r7.u64 = c.r7, ctx.r8.u64 = c.r8;
  ctx.r9.u64 = c.r9, ctx.r10.u64 = c.r10;
  model::LH_DXT1_FUNCTION(ctx, s.m);
}
void RunAlphaModel(Side& s, const AlphaCall& c) {
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = c.r1, ctx.r3.u64 = c.r3, ctx.r4.u64 = c.r4, ctx.r5.u64 = c.r5, ctx.r6.u64 = c.r6;
  ctx.r7.u64 = c.r7, ctx.r8.u64 = c.r8, ctx.r9.u64 = c.r9, ctx.r10.u64 = kBuild.alpha_tables;
  model::LH_ALPHA_FUNCTION(ctx, s.m);
}

TitleSide* g_native;
TitleSide* g_title;
TitleSide* g_reference;
TitleSide* g_scratch;
const std::vector<std::pair<uint32_t, uint32_t>> kWindow{{kWindowBegin, kWindowEnd}};

void CopyAll(Side& to, const Side& from) {
  Copy(to, from);
  std::memcpy(to.At(kWindowBegin), from.At(kWindowBegin), kWindowEnd - kWindowBegin);
}

// A call the native declines: its memory as it found it, and the title's code on the same memory.
bool Declined(bool done, const char* what) {
  CHECK(!done);
  const bool same = Same(*g_native, *g_reference, what, kWindow);
  CHECK(same);
  return !done && same;
}

bool Dxt1Case(std::mt19937& rng, uint32_t seed, Dxt1Call c, Weights w, Placement where = Placement::kAsPlaced) {
  Randomize(*g_native, seed);
  PlaceDxt1(*g_native, rng, c);
  CopyAll(*g_scratch, *g_native);
  const MakeBits bits = MakeDxt1(*g_scratch, rng, kBuild, c, w);
  bits.Write(*g_native, c.r3, seed);
  if (where != Placement::kAsPlaced) {
    lh::huffman::Ranges plan;
    CHECK(lh::HuffmanDxt1Image(g_native->m, kBuild, c.r1, c.r3, c.r4, c.r7, c.r8, c.r9, c.r10, &plan));
    if (Move(c, PlanOf(plan, c.r3), where, 4 * bits.words.size())) bits.Write(*g_native, c.r3, seed);
  }
  CopyAll(*g_title, *g_native);
  CopyAll(*g_reference, *g_native);
  const bool done = lh::HuffmanDxt1Image(g_native->m, kBuild, c.r1, c.r3, c.r4, c.r7, c.r8, c.r9, c.r10);
  if (where == Placement::kInsideBound || where == Placement::kOverlap) return Declined(done, "colour declined: memory");
  CHECK(done);
  RunDxt1Model(*g_title, c);
  lh::reference::GuestBits src{&g_reference->m, c.r3};
  lh::reference::HuffmanDxt1Image(g_reference->m, kBuild, c.r1, src, c.r4, c.r7, c.r8, c.r9, c.r10);
  const bool same = Same(*g_native, *g_title, "colour: native / title", kWindow);
  CHECK(same);
  CHECK(Same(*g_reference, *g_title, "colour: model / title", kWindow));
  if (!same) std::printf("  colour %ux%u, steps %d %d, weights %d\n", c.width, c.height, int32_t(c.r7), int32_t(c.r8), int(w));
  return same;
}

bool AlphaCase(std::mt19937& rng, uint32_t seed, AlphaCall c, Weights w, Placement where = Placement::kAsPlaced) {
  Randomize(*g_native, seed);
  PlaceAlpha(*g_native, rng, c, kBuild);
  CopyAll(*g_scratch, *g_native);
  const MakeBits bits = MakeAlpha(*g_scratch, rng, kBuild, c, w);
  bits.Write(*g_native, c.r3, seed);
  if (where != Placement::kAsPlaced) {
    lh::huffman::Ranges plan;
    CHECK(lh::HuffmanAlphaImage(g_native->m, kBuild, c.r1, c.r3, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9, &plan));
    const bool exact = where == Placement::kAtStreamEnd || where == Placement::kInsideStreamEnd;
    if (Move(c, PlanOf(plan, c.r3), exact ? Placement::kAfterStream : where, 4 * bits.words.size())) {
      bits.Write(*g_native, c.r3, seed);
    }
    if (exact) {
      CHECK(lh::HuffmanAlphaImage(g_native->m, kBuild, c.r1, c.r3, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9, &plan));
      const Plan p = PlanOf(plan, c.r3);
      CHECK(p.stream_end >= c.r3 + 4 * bits.words.size());
      CHECK(p.stream_end <= c.r3 + 4 * bits.words.size() + 16);
      Move(c, p, where);
    }
  }
  CopyAll(*g_title, *g_native);
  CopyAll(*g_reference, *g_native);
  const bool done = lh::HuffmanAlphaImage(g_native->m, kBuild, c.r1, c.r3, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9);
  if (where == Placement::kInsideBound || where == Placement::kOverlap || where == Placement::kInsideStreamEnd) {
    return Declined(done, "alpha declined: memory");
  }
  CHECK(done);
  RunAlphaModel(*g_title, c);
  lh::reference::GuestBits src{&g_reference->m, c.r3};
  lh::reference::HuffmanAlphaImage(g_reference->m, kBuild, c.r1, src, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9);
  const bool same = Same(*g_native, *g_title, "alpha: native / title", kWindow);
  CHECK(same);
  CHECK(Same(*g_reference, *g_title, "alpha: model / title", kWindow));
  if (!same) {
    std::printf("  alpha %dx%d, format %d, steps %d %d, weights %d\n", int32_t(c.r6), int32_t(c.r7), int32_t(c.r5),
                int32_t(c.r8), int32_t(c.r9), int(w));
  }
  return same;
}

// The dependent steps of a tree's build as the engine's heap makes it: each level a pop sifts down (the next level's
// address is the compare's result; the heap's state is part of what the call writes, so its order of operations is
// kept), the pushes not counted (their path does not depend on a load).
uint64_t PopLevels(const uint32_t* weights, uint32_t n) {
  std::vector<uint32_t> w(weights, weights + n), heap;
  w.reserve(2 * n);
  const auto push = [&](uint32_t node) {
    heap.push_back(node);
    for (size_t i = heap.size() - 1; i != 0;) {
      const size_t p = (i - 1) >> 1;
      if (w[heap[p]] < w[heap[i]]) break;
      std::swap(heap[i], heap[p]);
      i = p;
    }
  };
  uint64_t levels = 0;
  const auto pop = [&] {
    const uint32_t out = heap[0];
    heap[0] = heap.back();
    heap.pop_back();
    for (size_t i = 0;; ++levels) {
      const size_t c1 = 2 * i + 1, c2 = c1 + 1;
      if (c2 < heap.size()) {
        if (w[heap[i]] < w[heap[c1]] && w[heap[i]] < w[heap[c2]]) break;
        const size_t c = w[heap[c2]] < w[heap[c1]] ? c2 : c1;
        std::swap(heap[i], heap[c]);
        i = c;
      } else {
        if (c1 < heap.size() && !(w[heap[i]] < w[heap[c1]])) std::swap(heap[i], heap[c1]);
        break;
      }
    }
    return out;
  };
  for (uint32_t i = 0; i < n; ++i) push(i);
  while (heap.size() > 1) {
    const uint32_t a = pop(), b = pop();
    w.push_back(w[a] + w[b]);
    push(uint32_t(w.size() - 1));
  }
  return levels + 1;
}
// The longest of a call's tree builds (independent of each other: they can run side by side), from the weights its
// stream gives (`preset`: the header's reads, the weight bytes from `first`, tables of `sizes`).
uint64_t LongestBuild(const std::vector<uint32_t>& preset, size_t first, std::initializer_list<uint32_t> sizes) {
  uint64_t most = 0;
  size_t at = first;
  for (const uint32_t n : sizes) {
    uint32_t w[256];
    for (uint32_t i = 0; i < n; ++i) w[i] = lh::huffman::Weight(preset[at + i]);
    at += n;
    most = std::max(most, PopLevels(w, n));
  }
  return most;
}

// The host's latency of a load whose address the previous load gave (a chase through 4 KB, in L1).
double LoadLatencyNs() {
  std::vector<uint32_t> next(1024);
  for (uint32_t i = 0; i < 1024; ++i) next[i] = (i * 389 + 1) % 1024;
  uint32_t at = 0;
  double best = 1e30;
  for (int r = 0; r < 20; ++r) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000000; ++i) at = next[at];
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 1e6);
  }
  if (at == 12345678) std::printf(" ");
  return best;
}

int Bench(int runs) {
  std::printf("lionhead_huffman_image_builds_tests_%s bench (lot of cores given by the caller)\n", LH_TITLE);
  const double latency = LoadLatencyNs();
  std::printf("  dependent load latency on this host: %.3f ns\n", latency);
  struct Row {
    std::string name;
    double original, native, bytes, allocs, bound;
  };
  std::vector<Row> rows;
  for (const int size : {0, 16, 64, 256}) {
    for (const bool alpha : {false, true}) {
      std::mt19937 rng(uint32_t(size * 7 + alpha));
      Randomize(*g_native, 31 + size);
      Dxt1Call dc;
      AlphaCall ac;
      MakeBits bits{&rng};
      if (alpha) {
        ac.r6 = ac.r7 = uint32_t(size), ac.r5 = 2, ac.r9 = 8 * uint32_t(size / 4);
        PlaceAlpha(*g_native, rng, ac, kBuild, false);
        CopyAll(*g_scratch, *g_native);
        bits = MakeAlpha(*g_scratch, rng, kBuild, ac, Weights::kTypical);
      } else {
        dc.width = dc.height = uint32_t(size), dc.r8 = 8 * uint32_t(size / 4);
        PlaceDxt1(*g_native, rng, dc, false);
        CopyAll(*g_scratch, *g_native);
        bits = MakeDxt1(*g_scratch, rng, kBuild, dc, Weights::kTypical);
      }
      bits.Write(*g_native, kStream, 5);
      {
        lh::huffman::Ranges plan;
        const bool planned =
            alpha ? lh::HuffmanAlphaImage(g_native->m, kBuild, ac.r1, ac.r3, ac.r4, ac.r5, ac.r6, ac.r7, ac.r8, ac.r9, &plan)
                  : lh::HuffmanDxt1Image(g_native->m, kBuild, dc.r1, dc.r3, dc.r4, dc.r7, dc.r8, dc.r9, dc.r10, &plan);
        CHECK(planned);
        std::printf("  %s %dx%d: stream %zu bytes, the native's bound %llu bytes\n", alpha ? "alpha" : "colour", size,
                    size, 4 * bits.words.size(), (unsigned long long)(PlanOf(plan, kStream).stream_end - kStream));
      }
      CopyAll(*g_title, *g_native);
      const uint32_t image_bytes = 8 * uint32_t(size / 4) * uint32_t(size / 4);
      std::vector<uint8_t> start(g_native->At(kImageLow), g_native->At(kImageLow) + (kImageEnd - kImageLow));
      const std::vector<uint8_t> frames(g_native->At(kStack - 0x1000), g_native->At(kStack));
      const auto reset = [&](TitleSide& s) {
        std::memcpy(s.At(kImage - 0x2000), start.data() + (kImage - 0x2000 - kImageLow), image_bytes + 0x4000);
        std::memcpy(s.At(kStack - 0x1000), frames.data(), frames.size());
      };
      const auto native = [&](int) {
        alpha ? (void)lh::HuffmanAlphaImage(g_native->m, kBuild, ac.r1, ac.r3, ac.r4, ac.r5, ac.r6, ac.r7, ac.r8, ac.r9)
              : (void)lh::HuffmanDxt1Image(g_native->m, kBuild, dc.r1, dc.r3, dc.r4, dc.r7, dc.r8, dc.r9, dc.r10);
      };
      const auto title = [&](int) { alpha ? RunAlphaModel(*g_title, ac) : RunDxt1Model(*g_title, dc); };
      const int calls = size == 256 ? 40 : size == 64 ? 200 : 1000;
      double best_native = 1e30, best_title = 1e30;
      xdk_bench::Allocated al{};
      for (int r = 0; r < runs; ++r) {
        xdk_bench::g_allocated = {};
        const auto n = xaudio_builds_bench::Timed(calls, [&](int) { reset(*g_native); }, native);
        al.calls += xdk_bench::g_allocated.calls, al.bytes += xdk_bench::g_allocated.bytes;
        al.count += xdk_bench::g_allocated.count;
        const auto o = xaudio_builds_bench::Timed(calls, [&](int) { reset(*g_title); }, title);
        best_native = std::min(best_native, n.median), best_title = std::min(best_title, o.median);
      }
      const bool same = Same(*g_native, *g_title, alpha ? "bench, alpha: native / title" : "bench, colour: native / title", kWindow);
      CHECK(same);
      const uint64_t build = alpha ? LongestBuild(bits.preset, 4, {64, 32, 64, 32}) : LongestBuild(bits.preset, 2, {256, 62, 122});
      rows.push_back({std::string("Lionhead ") + (alpha ? "HuffmanAlphaImage " : "HuffmanDxt1Image ") +
                          std::to_string(size) + "x" + std::to_string(size),
                      best_title, best_native, double(al.bytes) / double(al.calls ? al.calls : 1),
                      double(al.count) / double(al.calls ? al.calls : 1), latency * double(bits.decodes + build)});
    }
  }
  std::printf("ns a call, %d alternating runs, the fastest median kept:\n", runs);
  std::printf("  %-36s | %10s | %10s %8s %6s | %8s\n", "(function)", "(original)", "(Any360)", "(bytes)", "(alloc)", "(speed)");
  for (const Row& r : rows) {
    std::printf("  %-36s | %10.1f | %10.1f %8.1f %6.1f | %8.2fx\n", r.name.c_str(), r.original, r.native, r.bytes,
                r.allocs, r.original / r.native);
  }
  std::printf("floor (dependent steps x load latency: the longest tree build's pop levels, then each symbol decoded):\n");
  for (const Row& r : rows) {
    std::printf("  %-36s bound %10.1f ns, Any360 at %5.1fx the bound, the bound %7.1fx under the original\n",
                r.name.c_str(), r.bound, r.native / r.bound, r.original / r.bound);
  }
  return Finish("lionhead_huffman_image_builds_tests_" LH_TITLE " bench");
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
  auto native = std::make_unique<TitleSide>(), title = std::make_unique<TitleSide>(),
       reference = std::make_unique<TitleSide>(), scratch = std::make_unique<TitleSide>();
  g_native = native.get(), g_title = title.get(), g_reference = reference.get(), g_scratch = scratch.get();
  CHECK(*g_native->At(kBuild.levels_ready) == 1);
  if (argc > 2 && std::string(argv[2]) == "bench") return Bench(argc > 3 ? std::atoi(argv[3]) : 5);
  std::mt19937 rng(0x2B8C);
  int cases = 0;
  static const uint32_t dxt1_sizes[][2] = {{4, 4}, {8, 8}, {13, 7}, {32, 32}, {64, 16}, {3, 40}, {0, 0}, {40, 28},
                                           {256, 256}, {256, 64}, {64, 256}, {128, 32}, {36, 200}};
  for (int i = 0; i < 78; ++i, ++cases) {
    Dxt1Call c;
    const auto& s = dxt1_sizes[i % std::size(dxt1_sizes)];
    c.width = s[0], c.height = s[1];
    c.r7 = i % 3 == 2 ? 16 : 8;
    c.r8 = c.r7 * (c.width / 4) + (i % 2 ? 0 : 64);
    c.r4 = kImage + 0x800;
    if (!Dxt1Case(rng, 2000 + i, c, Weights(i % int(Weights::kCount)))) break;
  }
  static const int32_t alpha_sizes[][2] = {{4, 4},     {8, 8},    {13, 7},   {32, 32},  {64, 16},
                                           {3, 40},    {0, 0},    {16, 2},   {256, 256}, {256, 64},
                                           {64, 256},  {128, 32}, {36, 200}};
  static const int32_t formats[] = {1, 2, 3, 0};
  for (int i = 0; i < 156; ++i, ++cases) {
    AlphaCall c;
    const auto& s = alpha_sizes[i % std::size(alpha_sizes)];
    c.r6 = uint32_t(s[0]), c.r7 = uint32_t(s[1]);
    c.r5 = uint32_t(formats[i / std::size(alpha_sizes) % 4]);
    c.value_bits = i % 3 ? 1 : 8;
    const uint32_t columns = uint32_t(s[0] / 4);
    c.r8 = c.r5 == 1 || c.r5 == 2 ? 8 : 1;
    c.r9 = c.r5 == 1 || c.r5 == 2 ? 8 * columns : 4 * columns + 3;
    if (!AlphaCase(rng, 6000 + i, c, Weights(i % int(Weights::kCount)))) break;
  }
  for (int i = 0; i < 24; ++i, ++cases) {
    const auto where = Placement(1 + i % 4);
    const auto w = Weights(i / 4 % int(Weights::kCount));
    if (i % 8 < 4) {
      Dxt1Call c;
      c.width = 64, c.height = 40, c.r7 = 8, c.r8 = 128;
      Dxt1Case(rng, 7000 + i, c, w, where);
    } else {
      AlphaCall c;
      c.r6 = 64, c.r7 = 40, c.r5 = uint32_t(1 + i % 3), c.r8 = c.r5 == 3 ? 1 : 8, c.r9 = c.r5 == 3 ? 64 : 128;
      AlphaCase(rng, 7500 + i, c, w, where);
    }
  }
  for (int i = 0; i < 12; ++i, ++cases) {
    AlphaCall c;
    c.r6 = 64, c.r7 = 40, c.r5 = uint32_t(1 + i % 3), c.r8 = c.r5 == 3 ? 1 : 8, c.r9 = c.r5 == 3 ? 64 : 128;
    AlphaCase(rng, 7800 + i, c, Weights(i % int(Weights::kCount)), Placement::kAfterStream);
  }
  for (int i = 0; i < 24; ++i, ++cases) {
    AlphaCall c;
    c.r6 = 64, c.r7 = 40, c.r5 = uint32_t(1 + i % 3), c.r8 = c.r5 == 3 ? 1 : 8, c.r9 = c.r5 == 3 ? 64 : 128;
    AlphaCase(rng, 7900 + i, c, Weights(i / 2 % int(Weights::kCount)),
              i % 2 ? Placement::kInsideStreamEnd : Placement::kAtStreamEnd);
  }
  std::printf("  %s: %d calls against the title's code (sub_%s, sub_%s)\n", LH_TITLE, cases, LH_DXT1_NAME, LH_ALPHA_NAME);
  return Finish("lionhead_huffman_image_builds_tests_" LH_TITLE);
}
