// Scratch: the native's variants timed on the same title-free calls (native only), each checked against the model.
#include <chrono>
#include <memory>
#include <string>
#include "lionhead_huffman_harness.h"
using namespace lionhead_test;
int main(int argc, char** argv) {
  const char* name = argc > 1 ? argv[1] : "?";
  const int runs = argc > 2 ? std::atoi(argv[2]) : 7;
  auto work = std::make_unique<Side>(), ref = std::make_unique<Side>(), scratch = std::make_unique<Side>();
  for (const bool alpha : {false, true}) {
    for (const int size : {0, 16, 64, 256}) {
      std::mt19937 rng(uint32_t(size * 7 + alpha));
      Randomize(*work, 31 + size);
      SyntheticGlobals(*work, rng);
      Dxt1Call dc;
      AlphaCall ac;
      if (alpha) {
        ac.r6 = ac.r7 = uint32_t(size), ac.r5 = 2, ac.r9 = 8 * uint32_t(size / 4);
        PlaceAlpha(*work, rng, ac, kSyntheticBuild, false);
        Copy(*scratch, *work);
        MakeAlpha(*scratch, rng, kSyntheticBuild, ac, Weights::kTypical).Write(*work, kStream, 5);
      } else {
        dc.width = dc.height = uint32_t(size), dc.r8 = 8 * uint32_t(size / 4);
        PlaceDxt1(*work, rng, dc, false);
        Copy(*scratch, *work);
        MakeDxt1(*scratch, rng, kSyntheticBuild, dc, Weights::kTypical).Write(*work, kStream, 5);
      }
      Copy(*ref, *work);
      const auto call = [&] {
        return alpha ? lh::HuffmanAlphaImage(work->m, kSyntheticBuild, ac.r1, ac.r3, ac.r4, ac.r5, ac.r6, ac.r7, ac.r8, ac.r9)
                     : lh::HuffmanDxt1Image(work->m, kSyntheticBuild, dc.r1, dc.r3, dc.r4, dc.r7, dc.r8, dc.r9, dc.r10);
      };
      CHECK(call());
      lh::reference::GuestBits src{&ref->m, kStream};
      if (alpha) lh::reference::HuffmanAlphaImage(ref->m, kSyntheticBuild, ac.r1, src, ac.r4, ac.r5, ac.r6, ac.r7, ac.r8, ac.r9);
      else lh::reference::HuffmanDxt1Image(ref->m, kSyntheticBuild, dc.r1, src, dc.r4, dc.r7, dc.r8, dc.r9, dc.r10);
      CHECK(Same(*work, *ref, "variant / model"));
      const int calls = size == 256 ? 60 : size == 64 ? 300 : 2000;
      double best = 1e30;
      std::vector<double> t(calls);
      for (int r = 0; r < runs; ++r) {
        for (int k = 0; k < calls; ++k) {
          const auto t0 = std::chrono::steady_clock::now();
          call();
          t[k] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        }
        std::sort(t.begin(), t.end());
        best = std::min(best, t[calls / 2]);
      }
      std::printf("%-10s %-6s %3dx%-3d %10.1f ns\n", name, alpha ? "alpha" : "colour", size, size, best);
#ifdef LH_STAGES2
      if (!alpha) {
        auto& g = lh::huffman::g_part;
        const double n = double(lh::huffman::g_part_calls);
        std::printf("  builds (ticks a call): heaps %.0f, codes %.0f, lookups %.0f\n", g[0] / n, g[1] / n, g[2] / n);
        g[0] = g[1] = g[2] = 0, lh::huffman::g_part_calls = 0;
      }
#endif
#ifdef LH_STAGES
      if (!alpha) {
        auto& g = lh::huffman::g_stage[0];
        const double n = double(lh::huffman::g_stage_calls[0]);
        std::printf("  stages (ticks a call): header+weights %.0f, builds %.0f, bound+checks %.0f, stores %.0f, decode %.0f\n",
                    g[0] / n, g[1] / n, g[2] / n, g[3] / n, g[4] / n);
        for (auto& x : g) x = 0;
        lh::huffman::g_stage_calls[0] = 0;
      }
#endif
    }
  }
  return Finish(name);
}
