// What the tests of dynamics.h share: the guest spaces, the cases and their layouts (lionhead_noise_shaping_harness.h's
// Guest, checks and register comparison).
#pragma once

#include <random>
#include <vector>

#include "any360/engines/lionhead/dynamics.h"
#include "any360/engines/lionhead/dynamics_reference.h"
#include "lionhead_noise_shaping_harness.h"

namespace lionhead_dynamics_test {

using namespace lionhead_noise_test;

inline constexpr uint32_t kFollower = 0x41000000, kPointers = 0x41000100, kOut = 0x41100000;
inline constexpr uint32_t kSamples = 0x42000000, kChannelStride = 0x10000;
inline constexpr uint32_t kStackTop = 0x70100000;

inline lh::DynamicsBuild LayOutDynamicsConstants(Guest& g) {
  g.Commit(kConstants, 0x100, false);
  g.WD(kConstants + 0x00, 1.0e-10), g.WF(kConstants + 0x08, 0.0f), g.WD(kConstants + 0x10, 1.0);
  return {kConstants, kConstants + 8, kConstants + 0x10};
}

struct DynamicsCase {
  int32_t mode = 0;      // the envelope's detector: 0, 1 or 2 (others: nothing)
  int32_t channels = 2;  // 0 to 8
  int32_t count = 256;   // samples
  int values = 0;        // 0 audio-like, 1 with specials (NaN, infinities, denormals, signed zeros, huge), 2 quiet
  float attack = 0.3f, release = 0.002f, env = 0.0f;
  double limit = 1.0;    // the clamp's limit (not always a single)
  bool in_place = false; // the envelope's output over its first channel's samples
};

inline float Sample(std::mt19937_64& rng, const DynamicsCase& c, int ch, int i) {
  if (c.values == 1 && rng() % 7 == 0) return SpecialFloat(rng);
  if (c.values == 2) return float((rng() % 3) * 1e-9);
  return float(std::sin(0.031 * i * (ch + 1)) * 1.3 + double(int64_t(rng() % 2001) - 1000) * 1e-4);
}

// The channels' samples and their pointer array; the envelope's follower and output.
inline void LayOut(Guest& g, const DynamicsCase& c, uint64_t seed, Ctx& ctx) {
  std::mt19937_64 rng(seed);
  g.Commit(kStackTop - 0x1000, 0x1000, false);
  g.Commit(kFollower, 0x200);
  g.Commit(kOut, 4 * uint32_t(c.count) + 64);
  g.W32(kFollower + 0, uint32_t(c.channels));
  g.W32(kFollower + 8, uint32_t(c.mode));
  g.WF(kFollower + 16, c.attack), g.WF(kFollower + 24, c.release), g.WF(kFollower + 28, c.env);
  for (int ch = 0; ch < c.channels; ++ch) {
    const uint32_t at = kSamples + kChannelStride * uint32_t(ch);
    g.Commit(at, 4 * uint32_t(c.count) + 64);
    g.W32(kPointers + 4 * ch, at);
    for (int i = 0; i < c.count; ++i) g.WF(at + 4 * i, Sample(rng, c, ch, i));
  }
  ctx = Ctx{};
  for (int n = 0; n < 32; ++n) ctx.Gpr(n).u64 = rng(), ctx.Fpr(n).u64 = rng();
  ctx.r1.u64 = kStackTop - 0x100;
  ctx.lr = 0x82C5F900;
  ctx.fpscr.csr = 0x1F80;
}

inline void EnvelopeRegisters(Ctx& ctx, const DynamicsCase& c) {
  ctx.r3.u64 = kFollower, ctx.r4.u64 = kPointers;
  ctx.r5.u64 = c.in_place && c.channels ? kSamples : kOut;
  ctx.r6.u64 = uint64_t(int64_t(c.count));
}
inline void ClampRegisters(Ctx& ctx, const DynamicsCase& c) {
  ctx.f1.f64 = c.limit, ctx.r3.u64 = kPointers, ctx.r4.u64 = uint64_t(int64_t(c.channels));
  ctx.r5.u64 = uint64_t(int64_t(c.count));
}

inline std::vector<DynamicsCase> DynamicsCases() {
  std::vector<DynamicsCase> cases;
  for (int mode : {0, 1, 2, 3}) {
    for (int channels : {0, 1, 2, 3, 6, 8}) {
      for (int count : {0, 1, 2, 3, 4, 5, 7, 8, 17, 63, 64, 65, 128, 256, 1000}) {
        for (int values : {0, 1, 2}) {
          DynamicsCase c;
          c.mode = mode, c.channels = channels, c.count = count, c.values = values;
          c.limit = values == 1 ? 0.75 : (count % 3 == 0 ? 1.0 : 0.1 + 1e-12);
          c.env = values == 2 ? 1e-12f : 0.25f;
          cases.push_back(c);
        }
      }
    }
  }
  DynamicsCase c;
  c.attack = 1.0f, c.release = 0.0f, c.count = 300;
  cases.push_back(c);
  c.in_place = true;
  cases.push_back(c);
  c = DynamicsCase{};
  c.limit = std::numeric_limits<double>::infinity();
  cases.push_back(c);
  c.limit = std::numeric_limits<double>::quiet_NaN();
  cases.push_back(c);
  c.limit = 0.0, c.values = 1;
  cases.push_back(c);
  c = DynamicsCase{};
  c.env = std::numeric_limits<float>::quiet_NaN();
  cases.push_back(c);
  c.env = 3e38f, c.attack = 1e38f;
  cases.push_back(c);
  return cases;
}

}  // namespace lionhead_dynamics_test
