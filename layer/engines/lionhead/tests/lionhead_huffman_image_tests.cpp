// The Lionhead engine's Huffman block image decoders (any360/engines/lionhead/huffman_image.h) against their reference
// model (huffman_image_reference.h), without any title: synthetic level tables, block kinds and deltas, the tables'
// vectors in every state a call can find them in, streams made by the model itself (random images, every weight
// shape: random, zero, equal, doubling, few values, the title's kind; code lengths to 255 bits; sizes not multiples
// of 4, empty images, every format and value width of the alpha decoder, steps of every sign). Every byte outside
// the stack below r1 compared. Then each condition the native declines on, memory left untouched.
#include <cstdio>
#include <memory>

#include "lionhead_huffman_harness.h"

using namespace lionhead_test;

namespace {

Side* g_native;
Side* g_reference;
Side* g_scratch;
uint32_t g_longest = 0;

void Prepare(std::mt19937& rng, uint32_t seed) {
  Randomize(*g_native, seed);
  SyntheticGlobals(*g_native, rng);
}

bool Declined(bool done, const char* what) {
  CHECK(!done);
  const bool same = Same(*g_native, *g_reference, what);
  CHECK(same);
  return !done && same;
}

bool Dxt1Case(std::mt19937& rng, uint32_t seed, Dxt1Call c, Weights w, Placement where = Placement::kAsPlaced) {
  Prepare(rng, seed);
  PlaceDxt1(*g_native, rng, c);
  Copy(*g_scratch, *g_native);
  MakeBits bits = MakeDxt1(*g_scratch, rng, kSyntheticBuild, c, w);
  bits.Write(*g_native, c.r3, seed);
  if (where != Placement::kAsPlaced) {
    lh::huffman::Ranges plan;
    CHECK(lh::HuffmanDxt1Image(g_native->m, kSyntheticBuild, c.r1, c.r3, c.r4, c.r7, c.r8, c.r9, c.r10, &plan));
    if (Move(c, PlanOf(plan, c.r3), where, 4 * bits.words.size())) bits.Write(*g_native, c.r3, seed);
  }
  Copy(*g_reference, *g_native);
  const bool done = lh::HuffmanDxt1Image(g_native->m, kSyntheticBuild, c.r1, c.r3, c.r4, c.r7, c.r8, c.r9, c.r10);
  if (where == Placement::kInsideBound || where == Placement::kOverlap) return Declined(done, "colour declined: memory");
  CHECK(done);
  lh::reference::GuestBits src{&g_reference->m, c.r3};
  lh::reference::HuffmanDxt1Image(g_reference->m, kSyntheticBuild, c.r1, src, c.r4, c.r7, c.r8, c.r9, c.r10);
  g_longest = std::max(g_longest, LongestCode(*g_reference, kT256, 256));
  const bool same = Same(*g_native, *g_reference, "colour: native / model");
  CHECK(same);
  if (!same) std::printf("  colour %ux%u, steps %d %d, weights %d\n", c.width, c.height, int32_t(c.r7), int32_t(c.r8), int(w));
  return same;
}

bool AlphaCase(std::mt19937& rng, uint32_t seed, AlphaCall c, Weights w, Placement where = Placement::kAsPlaced) {
  Prepare(rng, seed);
  PlaceAlpha(*g_native, rng, c, kSyntheticBuild);
  Copy(*g_scratch, *g_native);
  MakeBits bits = MakeAlpha(*g_scratch, rng, kSyntheticBuild, c, w);
  bits.Write(*g_native, c.r3, seed);
  if (where != Placement::kAsPlaced) {
    lh::huffman::Ranges plan;
    CHECK(lh::HuffmanAlphaImage(g_native->m, kSyntheticBuild, c.r1, c.r3, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9, &plan));
    if (Move(c, PlanOf(plan, c.r3), where, 4 * bits.words.size())) bits.Write(*g_native, c.r3, seed);
  }
  Copy(*g_reference, *g_native);
  const bool done =
      lh::HuffmanAlphaImage(g_native->m, kSyntheticBuild, c.r1, c.r3, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9);
  if (where == Placement::kInsideBound || where == Placement::kOverlap) return Declined(done, "alpha declined: memory");
  CHECK(done);
  lh::reference::GuestBits src{&g_reference->m, c.r3};
  lh::reference::HuffmanAlphaImage(g_reference->m, kSyntheticBuild, c.r1, src, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9);
  g_longest = std::max(g_longest, LongestCode(*g_reference, kAlphaTables, 64));
  const bool same = Same(*g_native, *g_reference, "alpha: native / model");
  CHECK(same);
  if (!same) {
    std::printf("  alpha %dx%d, format %d, steps %d %d, weights %d\n", int32_t(c.r6), int32_t(c.r7), int32_t(c.r5),
                int32_t(c.r8), int32_t(c.r9), int(w));
  }
  return same;
}

Dxt1Call RandomDxt1(std::mt19937& rng) {
  static const uint32_t sizes[][2] = {{4, 4}, {8, 8}, {13, 7}, {32, 32}, {64, 16}, {3, 40}, {0, 0}, {16, 2}, {40, 28}};
  Dxt1Call c;
  const auto& s = sizes[rng() % std::size(sizes)];
  c.width = s[0], c.height = s[1];
  const uint32_t columns = c.width / 4;
  switch (rng() % 4) {
    case 0: c.r7 = 8, c.r8 = 8 * columns; break;
    case 1: c.r7 = 16, c.r8 = 16 * columns + 32; break;
    case 2: c.r7 = 8, c.r8 = uint32_t(-int32_t(8 * columns + 8)); break;
    default: c.r7 = uint32_t(-8), c.r8 = 8 * columns + 64; break;
  }
  return c;
}

AlphaCall RandomAlpha(std::mt19937& rng) {
  static const int32_t sizes[][2] = {{4, 4}, {8, 8}, {13, 7}, {32, 32}, {64, 16}, {3, 40}, {0, 0}, {16, 2}, {-8, 12}};
  static const int32_t formats[] = {1, 2, 3, 0, 5, -1};
  AlphaCall c;
  const auto& s = sizes[rng() % std::size(sizes)];
  c.r6 = uint32_t(s[0]), c.r7 = uint32_t(s[1]);
  c.r5 = uint32_t(formats[rng() % std::size(formats)]);
  c.value_bits = rng() % 2 ? 1 : rng() % 16;
  const uint32_t columns = uint32_t(std::max(s[0], 0) / 4);
  if (c.r5 == 1 || c.r5 == 2) {
    c.r8 = 8, c.r9 = rng() % 2 ? 8 * columns : 8 * columns + 24;
  } else if (rng() % 2) {
    c.r8 = 1, c.r9 = 4 * columns + (rng() % 2 ? 0 : 5);
  } else {
    c.r8 = 2, c.r9 = uint32_t(-int32_t(8 * columns + 2));
  }
  return c;
}

// Each condition the native declines on: false, and nothing written.
void Declines() {
  std::mt19937 rng(77);
  const auto declined_dxt1 = [&](const char* what, auto&& spoil) {
    Prepare(rng, 900);
    Dxt1Call c;
    c.width = 16, c.height = 16, c.r8 = 32;
    PlaceDxt1(*g_native, rng, c, false);
    Copy(*g_scratch, *g_native);
    MakeDxt1(*g_scratch, rng, kSyntheticBuild, c, Weights::kTypical).Write(*g_native, c.r3, 900);
    spoil(*g_native, c);
    Copy(*g_reference, *g_native);
    const bool done = lh::HuffmanDxt1Image(g_native->m, kSyntheticBuild, c.r1, c.r3, c.r4, c.r7, c.r8, c.r9, c.r10);
    CHECK(!done);
    CHECK(Same(*g_native, *g_reference, what));
    if (done) std::printf("  colour: not declined: %s\n", what);
  };
  declined_dxt1("entries too few", [](Side& s, Dxt1Call& c) { s.Put32(c.r9 + 8, s.Get32(c.r9 + 4) + 16 * 255); });
  declined_dxt1("nodes with no room", [](Side& s, Dxt1Call& c) { s.Put32(c.r10 + 0x1C, s.Get32(c.r10 + 0x14) + 12 * 242); });
  declined_dxt1("nodes not whole", [](Side& s, Dxt1Call&) { s.Put32(kT62 + 0x18, s.Get32(kT62 + 0x14) + 13); });
  declined_dxt1("no node vector", [](Side& s, Dxt1Call&) { s.Put32(kT62 + 0x14, 0), s.Put32(kT62 + 0x18, 0); });
  declined_dxt1("heap too small", [](Side& s, Dxt1Call&) { s.Put32(kHeap + 12, s.Get32(kHeap + 4) + 2 * 255); });
  declined_dxt1("heap not whole", [](Side& s, Dxt1Call&) { s.Put32(kHeap + 8, s.Get32(kHeap + 4) + 3); });
  declined_dxt1("image over a table", [](Side&, Dxt1Call& c) { c.r4 = kStorage + 64; });
  declined_dxt1("image over the stream", [](Side&, Dxt1Call& c) { c.r4 = c.r3 + 0x40; });
  declined_dxt1("two tables the same", [](Side&, Dxt1Call& c) { c.r10 = c.r9; });
  declined_dxt1("image in the GPU's registers", [](Side&, Dxt1Call& c) { c.r4 = 0x7F000000; });
  declined_dxt1("image past the 32-bit space", [](Side&, Dxt1Call& c) { c.r4 = 0xFFFFFFC0; });

  const auto declined_alpha = [&](const char* what, auto&& spoil) {
    Prepare(rng, 901);
    AlphaCall c;
    c.r6 = 16, c.r7 = 16, c.r9 = 32;
    PlaceAlpha(*g_native, rng, c, kSyntheticBuild, false);
    Copy(*g_scratch, *g_native);
    MakeAlpha(*g_scratch, rng, kSyntheticBuild, c, Weights::kTypical).Write(*g_native, c.r3, 901);
    spoil(*g_native, c);
    Copy(*g_reference, *g_native);
    const bool done =
        lh::HuffmanAlphaImage(g_native->m, kSyntheticBuild, c.r1, c.r3, c.r4, c.r5, c.r6, c.r7, c.r8, c.r9);
    CHECK(!done);
    CHECK(Same(*g_native, *g_reference, what));
    if (done) std::printf("  alpha: not declined: %s\n", what);
  };
  declined_alpha("levels not made", [](Side& s, AlphaCall&) { *s.At(kSyntheticBuild.levels_ready) = 0; });
  declined_alpha("run table's nodes with no room", [](Side& s, AlphaCall&) { s.Put32(kT32 + 0x1C, s.Get32(kT32 + 0x14) + 12 * 62); });
  declined_alpha("heap too small", [](Side& s, AlphaCall&) { s.Put32(kHeap + 12, s.Get32(kHeap + 4) + 2 * 63); });
  declined_alpha("run table one of the alpha tables", [](Side& s, AlphaCall& c) { s.Put32(c.r1 + 0x64, kAlphaTables + 36); });
  declined_alpha("image over the heap", [](Side& s, AlphaCall& c) { c.r4 = s.Get32(kHeap + 4) - 16; });
  declined_alpha("texels over the stream", [](Side&, AlphaCall& c) { c.r4 = c.r3 + 0x40, c.r5 = 3; });
}

}  // namespace

int main() {
  ReportFaults();
  auto native = std::make_unique<Side>(), reference = std::make_unique<Side>(), scratch = std::make_unique<Side>();
  g_native = native.get(), g_reference = reference.get(), g_scratch = scratch.get();
  std::mt19937 rng(0x1E4D);
  int cases = 0;
  for (int i = 0; i < 160; ++i, ++cases) {
    Dxt1Call c = RandomDxt1(rng);
    const auto w = Weights(i % int(Weights::kCount));
    if (!Dxt1Case(rng, 1000 + i, c, w)) break;
  }
  for (int i = 0; i < 240; ++i, ++cases) {
    AlphaCall c = RandomAlpha(rng);
    const auto w = Weights(i % int(Weights::kCount));
    if (!AlphaCase(rng, 5000 + i, c, w)) break;
  }
  // The stream and the image side by side: accepted right after the stream's bound and right before the stream,
  // declined inside the bound and over the stream, at every weight shape (the bound follows the trees' longest codes).
  for (int i = 0; i < 40; ++i, ++cases) {
    const auto where = Placement(1 + i % 4);
    const auto w = Weights(i / 4 % int(Weights::kCount));
    if (i % 8 < 4) {
      Dxt1Call c;
      c.width = 32, c.height = 24, c.r7 = 8, c.r8 = 64;
      if (!Dxt1Case(rng, 9000 + i, c, w, where)) std::printf("  colour placement %d, weights %d\n", int(where), int(w));
    } else {
      AlphaCall c;
      c.r6 = 32, c.r7 = 24, c.r5 = uint32_t(1 + i % 3), c.r8 = c.r5 == 3 ? 1 : 8, c.r9 = c.r5 == 3 ? 32 : 64;
      if (!AlphaCase(rng, 9500 + i, c, w, where)) std::printf("  alpha placement %d, weights %d\n", int(where), int(w));
    }
  }
  for (int i = 0; i < 12; ++i, ++cases) {
    AlphaCall c;
    c.r6 = 64, c.r7 = 32, c.r5 = uint32_t(1 + i % 3), c.r8 = c.r5 == 3 ? 1 : 8, c.r9 = c.r5 == 3 ? 64 : 128;
    const auto w = Weights(i % int(Weights::kCount));
    if (!AlphaCase(rng, 9800 + i, c, w, Placement::kAfterStream)) std::printf("  alpha after its stream, weights %d\n", int(w));
  }
  std::printf("  %d calls against the model, longest code %u bits\n", cases, g_longest);
  CHECK(g_longest > 64);
  Declines();
  return Finish("lionhead_huffman_image_tests");
}
