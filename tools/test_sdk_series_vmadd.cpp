// Checks the vector multiply-add and dot product helpers patch 0004 adds to the generated PCH.
// The helpers are read from "vmadd.h" (the lines the patch adds, written out by test_sdk_series.py).
// Prints one line a value: the bits of every multiply-add result and of every dot product (a NaN
// dot product as 7FC00000), so two builds' outputs can be compared, and "fail ..." lines for
// results that differ from the reference.
#include <simde/x86/sse4.1.h>

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "vmadd.h"

namespace {

uint32_t Bits(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, 4);
  return bits;
}

float Float(uint32_t bits) {
  float value;
  std::memcpy(&value, &bits, 4);
  return value;
}

uint64_t state = 0x9E3779B97F4A7C15ull;
uint32_t Next() {
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return uint32_t(state >> 32);
}

float Flushed(float value) {
  const uint32_t bits = Bits(value);
  return (bits & 0x7F800000u) == 0 ? Float(bits & 0x80000000u) : value;
}

float Negated(float value) { return Float(Bits(value) ^ 0x80000000u); }

int failures = 0;

void Fail(const char* what, uint32_t a, uint32_t b, uint32_t c, uint32_t got, uint32_t want) {
  if (++failures <= 20) {
    std::printf("fail %s %08X %08X %08X: %08X, reference %08X\n", what, a, b, c, got, want);
  }
}

simde__m128 Lanes(float x) { return simde_mm_set1_ps(x); }
float Lane0(simde__m128 v) { return simde_mm_cvtss_f32(v); }

void SetFlush(bool on) {
  const unsigned csr = simde_mm_getcsr() & ~0x8040u;
  simde_mm_setcsr(on ? csr | 0x8040u : csr);
}

// a * b + c rounded once, with denormal inputs read as zero and a denormal result flushed. The
// operands are read and the result written through volatiles so the arithmetic stays between the
// control word writes.
float ReferenceMadd(float a, float b, float c) {
  volatile float va = Flushed(a), vb = Flushed(b), vc = Flushed(c), result;
  SetFlush(false);
  result = std::fma(va, vb, vc);
  SetFlush(true);
  return Flushed(result);
}

bool SameValue(float x, float y) {
  return (std::isnan(x) && std::isnan(y)) || Bits(x) == Bits(y);
}

bool NearMinNormal(float x) {
  return std::fabs(x) >= FLT_MIN * 0.99999f && std::fabs(x) <= FLT_MIN * 1.00001f;
}

void CheckMadd(uint32_t ab, uint32_t bb, uint32_t cb, bool reference) {
  const float a = Float(ab), b = Float(bb), c = Float(cb);
  const float madd = Lane0(rex::ppc::simde_mm_vmaddfp(Lanes(a), Lanes(b), Lanes(c)));
  const float nmsub = Lane0(rex::ppc::simde_mm_vnmsubfp(Lanes(a), Lanes(b), Lanes(c)));
  std::printf("%08X %08X %08X: %08X %08X\n", ab, bb, cb, Bits(madd), Bits(nmsub));
  if (!reference) {
    return;
  }
  const float want = ReferenceMadd(a, b, c);
  if (!NearMinNormal(want) && !SameValue(madd, want)) {
    Fail("vmaddfp", ab, bb, cb, Bits(madd), Bits(want));
  }
  const float want_nmsub = Negated(ReferenceMadd(a, b, Negated(c)));
  if (!NearMinNormal(want_nmsub) && !SameValue(nmsub, want_nmsub)) {
    Fail("vnmsubfp", ab, bb, cb, Bits(nmsub), Bits(want_nmsub));
  }
}

float ReferenceDot(const float* a, const float* b, bool four) {
  volatile float va[4], vb[4];
  for (int i = 0; i < 4; ++i) {
    va[i] = Flushed(a[i]);
    vb[i] = Flushed(b[i]);
  }
  volatile double vsum;
  volatile float vresult;
  SetFlush(false);
  double p[4];
  for (int i = 0; i < 4; ++i) {
    p[i] = double(va[i]) * double(vb[i]);
  }
  vsum = four ? (p[3] + p[1]) + (p[2] + p[0]) : (p[3] + p[1]) + p[2];
  vresult = float(vsum);
  SetFlush(true);
  const double sum = vsum;
  float result = vresult;
  if (std::isinf(result) && std::isfinite(sum)) {
    result = NAN;
  }
  return Flushed(result);
}

void CheckDot(const float* a, const float* b) {
  const simde__m128 va = simde_mm_loadu_ps(a), vb = simde_mm_loadu_ps(b);
  const float dot3 = Lane0(rex::ppc::simde_mm_vmsum3fp(va, vb));
  const float dot4 = Lane0(rex::ppc::simde_mm_vmsum4fp(va, vb));
  std::printf("dot %08X %08X\n", std::isnan(dot3) ? 0x7FC00000u : Bits(dot3),
              std::isnan(dot4) ? 0x7FC00000u : Bits(dot4));
  const float want3 = ReferenceDot(a, b, false), want4 = ReferenceDot(a, b, true);
  if (!NearMinNormal(want3) && !SameValue(dot3, want3)) {
    Fail("vmsum3fp", Bits(a[3]), Bits(b[3]), 0, Bits(dot3), Bits(want3));
  }
  if (!NearMinNormal(want4) && !SameValue(dot4, want4)) {
    Fail("vmsum4fp", Bits(a[3]), Bits(b[3]), 0, Bits(dot4), Bits(want4));
  }
}

uint32_t RandomFloatBits() {
  switch (Next() % 8) {
    case 0: return Next();
    case 1: return (Next() & 0x807FFFFFu);
    case 2: return 0x7F800000u | (Next() & 0x807FFFFFu);
    default: return (Next() & 0x80000000u) | ((0x60u + Next() % 0x40u) << 23) | (Next() & 0x7FFFFFu);
  }
}

}  // namespace

int main() {
  SetFlush(true);

  const float one_up = Float(0x3F800001u), one_down = Float(0x3F7FFFFFu);
  const float fused = Lane0(rex::ppc::simde_mm_vmaddfp(Lanes(one_up), Lanes(one_down), Lanes(-1.0f)));
  const float split = one_up * one_down - 1.0f;
  const float exact = std::ldexp(1.0f, -24) - std::ldexp(1.0f, -47);
  if (fused == split || fused != exact) {
    Fail("vmaddfp single rounding", 0x3F800001u, 0x3F7FFFFFu, 0xBF800000u, Bits(fused), Bits(exact));
  }

  const uint32_t nan_a = 0x7FC0000Au, nan_b = 0xFFC0000Bu, nan_c = 0x7F80000Cu;
  const uint32_t nan_order[][4] = {{nan_a, nan_b, nan_c, nan_a},    {nan_a, nan_b, 0, nan_a},
                                   {nan_a, 0, nan_c, nan_a},        {0, nan_b, nan_c, nan_b},
                                   {0, 0, nan_c, 0x7FC0000Cu},      {0x7F800000u, 0, nan_c, 0x7FC0000Cu}};
  for (const auto& order : nan_order) {
    const float got = Lane0(rex::ppc::simde_mm_vmaddfp(Lanes(Float(order[0])), Lanes(Float(order[1])),
                                                       Lanes(Float(order[2]))));
    if (Bits(got) != order[3]) {
      Fail("vmaddfp NaN order", order[0], order[1], order[2], Bits(got), order[3]);
    }
  }

  const uint32_t specials[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x807FFFFFu, 0x00800000u, 0x3F800000u,
                               0xBF800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u,
                               0xFFC00001u, 0x7F800001u, 0x7FA00000u, 0x1F800000u, 0x20000000u};
  for (uint32_t a : specials) {
    for (uint32_t b : specials) {
      for (uint32_t c : specials) {
        CheckMadd(a, b, c, true);
      }
    }
  }
  for (int i = 0; i < 200000; ++i) {
    const uint32_t a = RandomFloatBits(), b = RandomFloatBits(), c = RandomFloatBits();
    CheckMadd(a, b, c, true);
  }

  for (int i = 0; i < 50000; ++i) {
    float a[4], b[4];
    for (int lane = 0; lane < 4; ++lane) {
      a[lane] = Float(RandomFloatBits());
      b[lane] = Float(RandomFloatBits());
    }
    CheckDot(a, b);
  }

  std::printf("failures %d\n", failures);
  return failures ? 1 : 0;
}
