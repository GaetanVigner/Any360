// The host processor's vector extensions, read once with CPUID, and the path a native takes: the widest the host
// has (kAuto), or one forced (the tests run each path against the reference). ANY360_HOST_SIMD=sse in the environment
// keeps every native on its 128-bit path.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace any360::xdk {

enum class HostSimd : uint8_t { kAuto, kSse, kAvx2 };

struct HostSimdFeatures {
  bool avx2 = false, fma = false;
};

inline HostSimdFeatures ReadHostSimdFeatures() {
  HostSimdFeatures f;
#if defined(__x86_64__) || defined(_M_X64)
  uint32_t a, b, c, d;
  __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
  if (a < 7) return f;
  __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u));
  constexpr uint32_t kOsxsaveAvx = (1u << 27) | (1u << 28);
  if ((c & kOsxsaveAvx) != kOsxsaveAvx) return f;
  const bool fma = c & (1u << 12);
  uint32_t lo, hi;
  __asm__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u));
  if ((lo & 6u) != 6u) return f;
  __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7u), "c"(0u));
  f.avx2 = b & (1u << 5);
  f.fma = fma;
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
  const char* forced = std::getenv("ANY360_HOST_SIMD");
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
  if (forced && std::strcmp(forced, "sse") == 0) f.avx2 = false;
#endif
  return f;
}

inline const HostSimdFeatures& HostSimdSupport() {
  static const HostSimdFeatures features = ReadHostSimdFeatures();
  return features;
}

inline bool HostHasAvx2() { return HostSimdSupport().avx2; }

// Whether a native runs its AVX2 path: forced, or kAuto on a host that has it. kAvx2 on a host without it is the
// caller's error (the tests ask only when HostHasAvx2()).
inline bool UseAvx2(HostSimd simd) { return simd == HostSimd::kAvx2 || (simd == HostSimd::kAuto && HostHasAvx2()); }

}  // namespace any360::xdk
