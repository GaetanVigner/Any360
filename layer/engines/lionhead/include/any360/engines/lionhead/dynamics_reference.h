// The reference models of dynamics.h's two functions: what each does to memory, sample by sample as the title's code
// does it (the same roundings), written from its instructions without the statements' registers.
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>

#include "any360/engines/lionhead/dynamics.h"

namespace any360::engines::lionhead::reference {

// The envelope follower at `follower` over `samples` samples of the channels whose pointers are at `pointers`, into
// `out`.
inline void Envelope(const Memory& m, const DynamicsBuild& build, uint32_t follower, uint32_t pointers, uint32_t out,
                     int32_t samples) {
  using namespace dynamics;
  const int32_t mode = int32_t(Load32(m, follower + 8));
  if ((mode != 0 && mode != 1 && mode != 2) || samples <= 0) return;
  const double floor = std::bit_cast<double>(Load64(m, build.floor));
  const float zero = LoadF(m, build.zero_float);
  const int32_t first_channels = int32_t(Load32(m, follower));
  const float scale = float(std::bit_cast<double>(Load64(m, build.one)) / double(int64_t(first_channels)));
  for (int32_t i = 0; i < samples; ++i) {
    const int32_t channels = int32_t(Load32(m, follower));
    double d = double(zero);
    for (int32_t c = 0; c < channels; ++c) {
      const double x = double(LoadF(m, Load32(m, pointers + 4 * c) + 4 * i));
      if (mode == 1) {
        d = double(float(std::fma(x, x, d)));
      } else {
        const double v = mode == 0 && x < double(zero) ? -x : x;
        if (v > d) d = v;
      }
    }
    if (mode == 1) d = double(float(double(scale) * d));
    const double env = double(LoadF(m, follower + 28));
    const double diff = double(float(d - env));
    const double k = double(LoadF(m, follower + (d > env ? 16 : 24)));
    const float next = float(std::fma(diff, k, env));
    StoreF(m, follower + 28, next);
    if (double(next) < floor) StoreF(m, follower + 28, zero);
    StoreF(m, out + 4 * i, LoadF(m, follower + 28));
  }
}

// Each of `samples` samples of the `channels` channels whose pointers are at `pointers` into [-limit, limit].
inline void Clamp(const Memory& m, double limit, uint32_t pointers, int32_t channels, int32_t samples) {
  using namespace dynamics;
  for (int32_t c = 0; c < channels; ++c) {
    const uint32_t at = Load32(m, pointers + 4 * c);
    for (int32_t i = 0; i < samples; ++i) {
      const double x = double(LoadF(m, at + 4 * i));
      if (x < -limit) StoreF(m, at + 4 * i, float(-limit));
      else if (x > limit) StoreF(m, at + 4 * i, float(limit));
    }
  }
}

}  // namespace any360::engines::lionhead::reference
