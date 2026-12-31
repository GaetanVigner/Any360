// zlib 1.2.3's inflate_fast (any360/xdk/zlib_123.h) against its model (any360/xdk/zlib_123_reference.h), byte for byte
// over the whole guest memory (the table entry left below r1 included), in every form the titles' builds have:
// - calls as inflate() makes them: random complete codes and the fixed ones, windows empty, part full and wrapped,
//   distances over the window's end and the output's beginning, copies over themselves, every end (input, room, end of
//   the block), and distances too far back;
// - tables with corrupted entries (invalid codes, wrapping bit counts, links anywhere, copies and distances of any
//   size): the same where the function ends;
// - every distance from 1 to 40 with every length, at the output's last bytes;
// - the calls it declines, which must leave the memory untouched.
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include "any360/xdk/zlib_123.h"
#include "any360/xdk/zlib_123_reference.h"
#include "xdk_test.h"
#include "xdk_zlib_123_calls.h"

namespace {

namespace xdk = any360::xdk;
using namespace xdk_zlib123;

bool Inside(uint32_t address, uint32_t size) { return address < kArena && kArena - address >= size; }

xdk::InflateFast123Build Build(uint32_t form) {
  xdk::InflateFast123Build b{0x100, 0x200, 0x300};
  b.value_first = form == 1;
  b.spills = form != 2;
  if (form == 3) b.bad_mode = 29, b.checks_sane = true;
  return b;
}

uint64_t g_compared = 0, g_declined = 0, g_endless = 0, g_errors = 0;

void Run(const Call& c, uint32_t form, uint32_t seed, bool valid, bool sane = true) {
  xdk_test::Pair pair(seed);
  const xdk::InflateFast123Build build = Build(form);
  for (const xdk::Memory& m : {pair.a, pair.b}) {
    Place(m, c, build.value_first);
    if (!sane) Put32(m, kState + 7104, 0);
  }
  if (!xdk::reference::InflateFast123(pair.b, kStream, Start(c), kStackPointer, build, Inside)) {
    CHECK(!valid);
    ++g_endless;
    return;
  }
  const std::vector<uint8_t> before = valid ? std::vector<uint8_t>() : pair.native;
  if (!xdk::InflateFast123(pair.a, kStream, Start(c), kStackPointer, build)) {
    CHECK(!valid);
    CHECK(pair.native == before);
    ++g_declined;
    return;
  }
  ++g_compared;
  g_errors += Get32(pair.b, kState) == build.bad_mode;
  const bool same = pair.SameEverywhere();
  CHECK(same);
  if (!same && xdk_test::g_failures < 10) {
    uint32_t count = 0, first = 0;
    for (uint32_t i = 0; i < kArena; ++i) {
      if (pair.native[i] != pair.model[i] && !count++) first = i;
    }
    std::printf("  seed %u form %u valid %d: %u bytes differ from %05X (native %02X model %02X)\n", seed, form, valid,
                count, first, pair.native[first], pair.model[first]);
    for (uint32_t at : {kStream, kStream + 4, kStream + 12, kStream + 16, kState, kState + 56, kState + 60}) {
      std::printf("    %05X: native %08X model %08X\n", at, Get32(pair.a, at), Get32(pair.b, at));
    }
  }
}

}  // namespace

int main() {
  std::mt19937 rng(0x1230);
  // Blocks that end: no error. Without their end the function reads on into the random bytes after the symbols, where
  // an invalid code is one.
  for (uint32_t i = 0; i < 1000; ++i) {
    CallShape shape = RandomShape(rng, false);
    shape.end_of_block = true;
    Run(MakeCall(rng, shape), i % 4, rng(), true);
  }
  CHECK(g_compared == 1000 && g_declined == 0 && g_errors == 0);
  for (uint32_t i = 0; i < 1000; ++i) Run(MakeCall(rng, RandomShape(rng, false)), i % 4, rng(), true);
  CHECK(g_compared == 2000 && g_declined == 0);
  // A block that ends at the call's first symbol.
  for (uint32_t i = 0; i < 2000; ++i) {
    CallShape shape = RandomShape(rng, false);
    shape.symbols = 0, shape.end_of_block = true, shape.fixed = i % 5 == 0;
    Run(MakeCall(rng, shape), i % 4, rng(), true);
  }
  CHECK(g_compared == 4000 && g_declined == 0);
  // Distances past what the window holds: the error with its message; in zlib 1.2.5's form with `sane` off, a copy of
  // whatever is there.
  for (uint32_t i = 0; i < 500; ++i) Run(MakeCall(rng, RandomShape(rng, true)), i % 4, rng(), true);
  CHECK(g_errors > 30);
  for (uint32_t i = 0; i < 200; ++i) Run(MakeCall(rng, RandomShape(rng, true)), 3, rng(), false, false);
  const uint64_t valid = g_compared;
  for (uint32_t i = 0; i < 2000; ++i) {
    Call c = MakeCall(rng, RandomShape(rng, i % 8 == 0));
    Corrupt(rng, c);
    Run(c, i % 4, rng(), false);
  }
  CHECK(g_compared > valid + 1000);
  // Copies of every length at every short distance, the room ending at each of the last symbols.
  for (uint32_t distance = 1; distance <= 40; ++distance) {
    CallShape s;
    s.fixed = true, s.symbols = 300, s.literal_share = 3, s.reach = distance, s.window = distance % 2 ? 32768 : 0;
    for (uint32_t i = 0; i < 12; ++i) Run(MakeCall(rng, s), i % 4, rng(), true);
  }
  // Declined, nothing written.
  {
    Call c;
    do c = MakeCall(rng, CallShape{});
    while (c.input.size() < 100);
    for (int variant = 0; variant < 14; ++variant) {
      xdk_test::Pair pair(7);
      const xdk::InflateFast123Build build = Build(0);
      Place(pair.a, c, false);
      uint32_t start = Start(c), r1 = kStackPointer;
      const auto put = [&](uint32_t at, uint32_t v) { Put32(pair.a, at, v); };
      switch (variant) {
        case 0: put(kStream + 4, 5); break;
        case 1: put(kStream + 16, 257), start = c.earlier + 257; break;
        case 2: start = c.avail_out - 1; break;
        case 3: put(kState + 60, 32); break;
        case 4: put(kState + 56, 0x80000000u); break;
        case 5: put(kState + 84, 11); break;
        case 6: put(kState + 88, 32); break;
        case 7: put(kState + 44, c.wsize + 1); break;
        case 8: put(kState + 48, c.wsize + 1); break;
        case 9: put(kStream + 0, 0x7EFFFFF0u); break;            // input reaching the GPU's registers
        case 10: put(kStream + 12, kInput + 20); break;          // output over the input
        case 11: put(kStream + 12, kState - 100 + c.earlier); break;
        case 12: put(kStream + 12, kWindow + 40); break;
        default: r1 = kOutput + c.earlier + 200; break;          // the stack's slots in the output
      }
      const std::vector<uint8_t> before = pair.native;
      CHECK(!xdk::InflateFast123(pair.a, kStream, start, r1, build));
      CHECK(pair.native == before);
    }
  }
  std::printf("xdk_zlib_123_tests: %llu calls compared (%llu as inflate() makes them, %llu ending on an error), %llu "
              "declined, %llu skipped (the function itself does not end, or leaves the memory)\n",
              (unsigned long long)g_compared, (unsigned long long)valid, (unsigned long long)g_errors,
              (unsigned long long)g_declined, (unsigned long long)g_endless);
  return xdk_test::Finish("xdk_zlib_123_tests");
}
