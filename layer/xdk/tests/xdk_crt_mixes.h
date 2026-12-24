// The titles' mixes of memcpy and memset sizes, as any360_xdk_bench measured them in game, for the benchmarks of
// crt.h's copies and fills (xdk_crt_bench, xdk_memcpy_word_order_bench_<title>).
#pragma once

#include <cstdint>
#include <vector>

#include "xdk_bench.h"

namespace xdk_bench {

// A title's calls by size: sizes `low` to `high` (one size when equal, any of them otherwise) and how many calls
// of each function had them, as any360_xdk_bench logs them: every size with 0.5% of a function's calls or more on
// its own, the others by power of two (sizes above 64 KB left out: under 0.01% of the calls).
struct Share {
  uint32_t low, high;
  uint32_t memcpy_calls, memset_calls;
};

// Test Drive Unlimited over its first 100 seconds (a gamepad connected: boot, title screen and the scenes after
// it). Half of its copies are 16 bytes and a third 64 bytes; two fills in three are 120 bytes.
inline const Share kTestDriveUnlimited[] = {
    {0, 0, 8642, 4}, {1, 1, 788, 2}, {2, 3, 4658, 6}, {4, 7, 22779, 15}, {8, 8, 184830, 0}, {8, 15, 1110, 339},
    {12, 12, 81485, 0}, {16, 16, 6578412, 24408}, {16, 31, 7153, 259}, {32, 32, 97333, 12582}, {32, 63, 89696, 899},
    {44, 44, 0, 18216}, {48, 48, 1230079, 0}, {60, 60, 157905, 0}, {64, 64, 4270977, 83756}, {64, 127, 42010, 620},
    {88, 88, 0, 5064}, {96, 96, 202800, 0}, {120, 120, 0, 461980}, {128, 128, 0, 37408}, {128, 255, 40659, 3528},
    {192, 192, 0, 6319}, {256, 511, 77139, 15030}, {512, 1023, 33990, 7826}, {1024, 2047, 34713, 644},
    {2048, 4095, 7686, 2059}, {4096, 8191, 24793, 31917}, {8192, 16383, 8207, 9}, {16384, 32767, 138, 9},
    {32768, 65535, 5374, 27},
};

// Crackdown over its first 150 seconds (a gamepad connected: boot, title screen, then play in the city). More
// than a quarter of its copies are 104 bytes, a seventh 12 and a tenth 64; two fills in five are 16 bytes and a
// third 48.
inline const Share kCrackdown[] = {
    {0, 0, 213965, 55}, {1, 1, 98671, 207}, {2, 3, 50683, 631}, {4, 4, 952766, 256808}, {4, 7, 64993, 1717},
    {8, 8, 228358, 391181}, {8, 15, 153057, 23143}, {12, 12, 4267724, 260740}, {14, 14, 1221733, 0},
    {16, 16, 1536250, 16551984}, {16, 31, 291689, 216078}, {28, 28, 213116, 0}, {30, 30, 277288, 0},
    {32, 32, 158963, 1057132}, {32, 63, 245394, 174225}, {36, 36, 259266, 0}, {40, 40, 2084225, 378175},
    {44, 44, 332412, 358642}, {48, 48, 374771, 13441119}, {56, 56, 183096, 0}, {58, 58, 0, 969879},
    {60, 60, 797279, 0}, {64, 64, 2949918, 0}, {64, 127, 219073, 631369}, {74, 74, 0, 342985}, {80, 80, 0, 229344},
    {96, 96, 1450769, 0}, {104, 104, 8430032, 0}, {108, 108, 242262, 0}, {128, 128, 0, 378265},
    {128, 255, 176346, 253245}, {168, 168, 918299, 0}, {256, 511, 512051, 144567}, {512, 1023, 770788, 88553},
    {1024, 2047, 7748, 1813427}, {2048, 4095, 13796, 212818}, {4096, 8191, 6791, 83540}, {8192, 16383, 4421, 25477},
    {16384, 32767, 802, 701}, {32768, 65535, 1348, 689},
};

// The Simpsons Game over its first 130 seconds (a gamepad connected: boot, menus and a level). Half of its copies
// are 64 bytes and two in five 12 bytes; three fills in five are 64 bytes and one in five between 1 and 2 KB.
inline const Share kTheSimpsonsGame[] = {
    {0, 0, 9214, 20}, {1, 1, 10331, 104}, {2, 3, 6076, 47}, {4, 7, 141607, 7382}, {8, 15, 110846, 11987},
    {12, 12, 16868618, 0}, {16, 16, 0, 168195}, {16, 31, 175393, 14424}, {24, 24, 0, 665233},
    {32, 63, 484068, 120675}, {48, 48, 0, 703531}, {64, 64, 21506284, 5172732}, {64, 127, 173965, 49013},
    {84, 84, 962440, 0}, {112, 112, 449323, 0}, {128, 255, 83459, 43253}, {192, 192, 1462674, 0},
    {256, 511, 43456, 42900}, {512, 1023, 581187, 79163}, {1024, 2047, 141557, 1591318}, {2048, 4095, 8753, 27797},
    {4096, 8191, 1834, 25482}, {8192, 16383, 2917, 352}, {16384, 32767, 540, 171}, {32768, 65535, 460, 29},
};

// The titles measured so far: a change is judged on all of them.
struct Title {
  const char* name;
  const Share* shares;
  size_t count;
};
inline const Title kTitles[] = {
    {"Test Drive Unlimited", kTestDriveUnlimited, sizeof(kTestDriveUnlimited) / sizeof(kTestDriveUnlimited[0])},
    {"Crackdown", kCrackdown, sizeof(kCrackdown) / sizeof(kCrackdown[0])},
    {"The Simpsons Game", kTheSimpsonsGame, sizeof(kTheSimpsonsGame) / sizeof(kTheSimpsonsGame[0])},
};

// `count` calls whose sizes follow a title's mix, in random order, inside a region of a few megabytes.
inline std::vector<Call> CallsOfMix(const Title& title, bool memset, uint32_t count, uint32_t seed) {
  uint64_t total = 0;
  for (size_t i = 0; i < title.count; ++i) total += memset ? title.shares[i].memset_calls : title.shares[i].memcpy_calls;
  std::vector<Call> calls(count);
  Random random(seed);
  constexpr uint32_t kSpan = 4u << 20;
  for (Call& c : calls) {
    uint64_t pick = (uint64_t(random.Next()) << 16 ^ random.Next()) % total;
    const Share* share = title.shares;
    for (;; ++share) {
      const uint64_t n = memset ? share->memset_calls : share->memcpy_calls;
      if (pick < n) break;
      pick -= n;
    }
    c.size = share->low + random.Next() % (share->high - share->low + 1);
    c.dest = 4096 + random.Next() % (kSpan - c.size);
    c.source = 4096 + kSpan + c.size + random.Next() % (kSpan - c.size);
  }
  return calls;
}

}  // namespace xdk_bench
