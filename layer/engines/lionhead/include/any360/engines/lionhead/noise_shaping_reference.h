// The Lionhead engine's dither and noise-shaping block (noise_shaping.h) as the decompiled code reads, written for
// clarity, not speed: the filter in its direct form (the delay line's sum, oldest error first, recomputed for every
// sample), one guest load and store at a time. What the native's memory is compared with in the unit tests (the
// registers and the stack's temporaries are compared with the title's own code in the builds tests).
#pragma once

#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>

#include "noise_shaping.h"

namespace any360::engines::lionhead::reference {

using noise_shaping::Load32;
using noise_shaping::Load64;
using noise_shaping::Store32;
using noise_shaping::Store64;

inline float LoadFloat(const Memory& m, uint32_t at) { return std::bit_cast<float>(Load32(m, at)); }
inline double LoadDouble(const Memory& m, uint32_t at) { return std::bit_cast<double>(Load64(m, at)); }
inline void StoreFloat(const Memory& m, uint32_t at, float v) { Store32(m, at, std::bit_cast<uint32_t>(v)); }
// The title's fused multiply-add in single precision: rounded once to double, then to float.
inline double Fmadds(double a, double b, double c) { return double(float(std::fma(a, b, c))); }

// 82C627E0: the generator's next value.
inline uint32_t Draw(const Memory& m, uint32_t state) {
  const uint32_t next = Load32(m, state + 60) * Load32(m, state + 68) + Load32(m, state + 64);
  Store32(m, state + 68, next);
  return next;
}

// 82C60140: half away from zero, truncated to a 32-bit integer (NaN gives INT_MIN, too large INT_MAX, too small the
// conversion's INT_MIN).
inline int32_t Round(double v, double zero, double half) {
  const double t = v > zero ? v + half : v - half;
  if (std::isnan(t)) return INT_MIN;
  if (t >= double(INT_MAX)) return INT_MAX;
  if (t < double(INT_MIN)) return INT_MIN;
  return int32_t(t);
}

// 82C62548: the filter's output for a new error `e`, which then goes into the delay line.
inline double Filter(const Memory& m, uint32_t f, double e, float zero) {
  const int32_t ramp = int32_t(Load32(m, f + 8)), order = int32_t(Load32(m, f + 36)), index = int32_t(Load32(m, f + 40));
  const uint32_t line = Load32(m, f + 12), taps = Load32(m, f + 16), steps = Load32(m, f + 20);
  double sum = zero;
  // Oldest first: x[index] .. x[order - 1] with h[order] down, then x[0] .. x[index - 1].
  for (int32_t k = 0; k < order - index; ++k) {
    const uint32_t h = taps + 4 * uint32_t(order - k);
    if (ramp > 0) {
      sum = Fmadds(LoadFloat(m, line + 4 * uint32_t(index + k)), LoadFloat(m, h), sum);
      StoreFloat(m, h, float(double(LoadFloat(m, steps + 4 * uint32_t(order - k))) + double(LoadFloat(m, h))));
    } else {
      sum = Fmadds(LoadFloat(m, h), LoadFloat(m, line + 4 * uint32_t(index + k)), sum);
    }
  }
  for (int32_t k = 0; k < index; ++k) {
    const uint32_t h = taps + 4 * uint32_t(index - k);
    if (ramp > 0) {
      sum = Fmadds(LoadFloat(m, line + 4 * uint32_t(k)), LoadFloat(m, h), sum);
      StoreFloat(m, h, float(double(LoadFloat(m, steps + 4 * uint32_t(index - k))) + double(LoadFloat(m, h))));
    } else {
      sum = Fmadds(LoadFloat(m, h), LoadFloat(m, line + 4 * uint32_t(k)), sum);
    }
  }
  StoreFloat(m, line + 4 * uint32_t(index), float(e));
  Store32(m, f + 40, uint32_t(index + 1 >= order ? 0 : index + 1));
  const double h0 = LoadFloat(m, taps);
  const double y = Fmadds(h0, e, sum);
  if (ramp > 0) {
    StoreFloat(m, taps, float(double(LoadFloat(m, steps)) + h0));
    Store32(m, f + 8, uint32_t(ramp - 1));
  }
  return y;
}

// 82C60180 on the state r3, the buffer pointer arrays r4 and r5, r6 samples.
inline void NoiseShapeBlock(const Memory& m, const NoiseShapingBuild& b, uint32_t r3, uint32_t r4, uint32_t r5,
                            uint32_t r6) {
  const double step = LoadDouble(m, b.two) / LoadDouble(m, r3 + 72);
  const double one = LoadDouble(m, b.one), high = one - step, low = LoadDouble(m, b.minus_one);
  const double zero = LoadDouble(m, b.zero), half = LoadDouble(m, b.half), draw_scale = LoadDouble(m, b.draw_scale);
  const float zero_float = LoadFloat(m, b.zero_float);
  if (Load32(m, r3 + 52) == 0) {
    for (int32_t c = 0; c < int32_t(Load32(m, r3)); ++c) {
      const uint32_t out = Load32(m, r5 + 4 * uint32_t(c)), in = Load32(m, r4 + 4 * uint32_t(c));
      // Backwards when the output lies above the input.
      for (uint32_t i = 0; i < r6; ++i) {
        const uint32_t k = out > in ? r6 - 1 - i : i;
        StoreFloat(m, out + 4 * k, LoadFloat(m, in + 4 * k));
      }
    }
    return;
  }
  for (int32_t c = 0; c < int32_t(Load32(m, r3)); ++c) {
    const uint32_t in = Load32(m, r4 + 4 * uint32_t(c)), out = Load32(m, r5 + 4 * uint32_t(c));
    const uint32_t filter = Load32(m, r3 + 8 + 4 * uint32_t(c));
    double y = LoadDouble(m, r3 + 88 + 8 * uint32_t(c));
    const double scale = one / step;
    for (int32_t i = 0; i < int32_t(r6); ++i) {
      const double shaped = double(LoadFloat(m, in + 4 * uint32_t(i))) - y;
      const double first = double(Draw(m, r3)) * draw_scale;
      double dither = (std::fma(double(Draw(m, r3)), draw_scale, first) - one) * step;
      if (Load32(m, r3 + 56)) dither = zero;
      const int32_t q = Round((dither + shaped) * scale, zero, half);
      double quantized = double(q) * step;
      y = filter ? Filter(m, filter, double(float(quantized - shaped)), zero_float) : zero;
      if (Load32(m, r3 + 56)) y = zero;
      if (quantized > high) {
        quantized = high;
      } else if (quantized < low) {
        quantized = low;
      }
      StoreFloat(m, out + 4 * uint32_t(i), float(quantized));
    }
    Store64(m, r3 + 88 + 8 * uint32_t(c), std::bit_cast<uint64_t>(y));
  }
}

}  // namespace any360::engines::lionhead::reference
