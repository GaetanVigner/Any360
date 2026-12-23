// What lionhead_noise_shaping_tests and lionhead_noise_shaping_builds_tests share: a sparse guest space with the
// block's state, its channels' filters, delay lines, coefficients and buffers, the stack; cases drawn at random (orders
// 0 to 64, indexes, ramps, the quiet and shaping flags, scales, generator values, buffers in place, apart or
// overlapping, inputs with NaNs of distinct payloads, infinities, values near FLT_MAX and denormals) and the context's
// every register drawn too (upper halves included), the flush bit set or not on entry. Two guest spaces filled the same
// way run the two sides; every byte of every range a case lays out is compared, and every register.
#pragma once

#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "any360/engines/lionhead/noise_shaping.h"

namespace lionhead_noise_test {

namespace lh = any360::engines::lionhead;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;

inline int g_failures = 0;
inline uint64_t g_checks = 0;
#define CHECK(condition)                                                                                           \
  do {                                                                                                             \
    ++lionhead_noise_test::g_checks;                                                                               \
    if (!(condition) && ++lionhead_noise_test::g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)
inline int Finish(const char* name) {
  std::printf("%s: %llu checks, %d failing\n", name, (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
inline void ReportFaults() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
#if defined(_WIN32)
  SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG {
    std::printf("fault %08lX at %p (module +%llX), address %llX\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress,
                (unsigned long long)((uint8_t*)e->ExceptionRecord->ExceptionAddress - (uint8_t*)GetModuleHandleA(nullptr)),
                (unsigned long long)(e->ExceptionRecord->NumberParameters > 1 ? e->ExceptionRecord->ExceptionInformation[1] : 0));
    return EXCEPTION_EXECUTE_HANDLER;
  });
#endif
}

struct Guest {
  uint8_t* base = nullptr;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;  // what a case laid out (page-rounded), compared
  Guest() {
#if defined(_WIN32)
    base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS));
#else
    void* p = mmap(nullptr, 0x100000000ull, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    base = p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
  }
  ~Guest() {
#if defined(_WIN32)
    VirtualFree(base, 0, MEM_RELEASE);
#else
    munmap(base, 0x100000000ull);
#endif
  }
  Guest(const Guest&) = delete;
  void Commit(uint32_t at, uint32_t size, bool compared = true) {
    const uint32_t begin = at & ~0xFFFu, end = (at + size + 0xFFF) & ~0xFFFu;
#if defined(_WIN32)
    VirtualAlloc(base + begin, end - begin, MEM_COMMIT, PAGE_READWRITE);
#else
    mprotect(base + begin, end - begin, PROT_READ | PROT_WRITE);
#endif
    if (compared) ranges.emplace_back(begin, end - begin);
  }
  // Zeroes and forgets what the last case laid out.
  void Clear() {
    for (const auto& [at, size] : ranges) std::memset(base + at, 0, size);
    ranges.clear();
  }
  Memory M() const { return {base, 0}; }
  void W32(uint32_t at, uint32_t v) { any360::xdk::ppc_model::Store32(M(), at, v); }
  void W64(uint32_t at, uint64_t v) { any360::xdk::ppc_model::Store64(M(), at, v); }
  void WF(uint32_t at, float v) { W32(at, std::bit_cast<uint32_t>(v)); }
  void WD(uint32_t at, double v) { W64(at, std::bit_cast<uint64_t>(v)); }
};

// Where the constants are when no title's image is loaded.
inline constexpr uint32_t kConstants = 0x30000000;
inline lh::NoiseShapingBuild LayOutConstants(Guest& g) {
  g.Commit(kConstants, 0x100, false);
  g.WD(kConstants + 0x00, 2.0), g.WD(kConstants + 0x08, 1.0), g.WD(kConstants + 0x10, -1.0);
  g.WD(kConstants + 0x18, 0.0), g.WD(kConstants + 0x20, 0.5), g.W64(kConstants + 0x28, 0x3DF0000000100000ull);
  g.WF(kConstants + 0x30, 0.0f);
  return {kConstants, kConstants + 8, kConstants + 0x10, kConstants + 0x18, kConstants + 0x20, kConstants + 0x28,
          kConstants + 0x30};
}

inline constexpr uint32_t kStackTop = 0x70100000;
inline constexpr uint32_t kState = 0x41000000, kInPointers = 0x41000200, kOutPointers = 0x41000240;
inline constexpr uint32_t kFilters = 0x41001000, kLines = 0x41010000, kTaps = 0x41020000, kSteps = 0x41030000;
inline constexpr uint32_t kIns = 0x42000000, kOuts = 0x43000000, kChannelStride = 0x10000;

enum class Layout { kInPlace, kApart, kOutBelowIn, kOutAboveIn, kOutOverLine, kSameBuffers, kChained, kSharedFilter, kOutOverNextLine };
enum class Values { kAudio, kSpecial, kLoud, kTiny };

struct Case {
  int channels = 2;
  uint32_t count = 256;
  int order = 31;
  bool shaping = true, quiet = false, flush = false, null_filters = false, ramp = false, sick_line = false;
  Layout layout = Layout::kInPlace;
  Values values = Values::kAudio;
  double scale = 32768.0;
  uint32_t r1 = kStackTop - 0x400;
};

inline float SpecialFloat(std::mt19937_64& rng) {
  switch (rng() % 10) {
    case 0: return std::bit_cast<float>(0x7FC00000u | uint32_t(rng() & 0x3FFFFF));  // quiet NaN, a payload
    case 1: return std::bit_cast<float>(0xFFC00000u | uint32_t(rng() & 0x3FFFFF));
    case 2: return rng() & 1 ? INFINITY : -INFINITY;
    case 3: return (rng() & 1 ? 1 : -1) * FLT_MAX * float(0.5 + 0.5 * (rng() % 1000) / 1000.0);
    case 4: return std::bit_cast<float>(uint32_t(rng() & 0x807FFFFFu));  // denormal
    case 5: return rng() & 1 ? 0.0f : -0.0f;
    default: return float(std::uniform_real_distribution<double>(-1.5, 1.5)(rng));
  }
}

// Lays the case out in `g` (the same draws give the same bytes) and the registers in `ctx`.
inline void LayOut(Guest& g, const Case& c, uint64_t seed, Ctx& ctx) {
  std::mt19937_64 rng(seed);
  std::uniform_real_distribution<double> unit(-1.0, 1.0);
  const auto audio = [&]() {
    switch (c.values) {
      case Values::kSpecial: return rng() % 4 ? float(unit(rng)) : SpecialFloat(rng);
      case Values::kLoud: return float(unit(rng) * (rng() % 8 ? 2.0 : 1e30));
      case Values::kTiny: return std::bit_cast<float>(uint32_t(rng() & 0x80FFFFFFu));
      default: return float(unit(rng) * 0.9);
    }
  };
  g.Commit(c.r1 - 0x1000, 0x1100);
  for (uint32_t at = c.r1 - 0x1000; at < c.r1 + 0x100; at += 4) g.W32(at, uint32_t(rng()));
  g.Commit(kState, 0x300);
  for (uint32_t at = kState; at < kState + 0x300; at += 4) g.W32(at, uint32_t(rng()));
  g.W32(kState, uint32_t(c.channels));
  g.W32(kState + 52, c.shaping ? 1 : 0);
  g.W32(kState + 56, c.quiet ? uint32_t(rng() | 1) : 0);
  g.W32(kState + 60, uint32_t(rng()) | 1), g.W32(kState + 64, uint32_t(rng())), g.W32(kState + 68, uint32_t(rng()));
  g.WD(kState + 72, c.scale);
  const uint32_t count_bytes = 4 * c.count + 64;
  for (int ch = 0; ch < c.channels; ++ch) {
    const uint32_t in = kIns + ch * kChannelStride + 32;
    uint32_t out = kOuts + ch * kChannelStride + 32;
    switch (c.layout) {
      case Layout::kInPlace: out = in; break;
      case Layout::kOutBelowIn: out = in - 4 * uint32_t(1 + rng() % 3); break;
      case Layout::kOutAboveIn: out = in + 4 * uint32_t(1 + rng() % 3); break;
      case Layout::kOutOverLine: out = kLines + ch * 0x200 + 4 * uint32_t(rng() % 8); break;
      case Layout::kSameBuffers: out = kIns + 32; break;  // every channel writes the first channel's buffer
      case Layout::kChained: out = kIns + (ch + 1) * kChannelStride + 32; break;  // the next channel's input
      case Layout::kOutOverNextLine: out = kLines + (ch + 1) * 0x200 + 4 * uint32_t(rng() % 8); break;
      default: break;
    }
    g.Commit(in - 32, count_bytes + 64);
    if (out != in) g.Commit(out - 32, count_bytes + 64);
    for (uint32_t i = 0; i < c.count + 8; ++i) g.WF(in - 16 + 4 * i, audio());
    if (out != in && c.layout == Layout::kApart) {
      for (uint32_t i = 0; i < c.count + 8; ++i) g.W32(out - 16 + 4 * i, uint32_t(rng()));
    }
    g.W32(kInPointers + 4 * ch, in), g.W32(kOutPointers + 4 * ch, out);
    g.WD(kState + 88 + 8 * ch, c.values == Values::kSpecial && rng() % 8 == 0 ? double(SpecialFloat(rng)) : unit(rng) * 0.01);
    const uint32_t f = kFilters + ch * 0x40;
    if (c.null_filters && c.layout != Layout::kSharedFilter && (ch == 0 || rng() & 1)) {
      g.W32(kState + 8 + 4 * ch, 0);
      continue;
    }
    if (c.layout == Layout::kSharedFilter && ch > 0) {  // every channel on the first channel's filter
      g.W32(kState + 8 + 4 * ch, kFilters);
      continue;
    }
    g.Commit(f, 0x40);
    g.W32(kState + 8 + 4 * ch, f);
    const int order = c.order >= 0 ? c.order : int(rng() % 65);
    const uint32_t line = kLines + ch * 0x200, taps = kTaps + ch * 0x200, steps = kSteps + ch * 0x200;
    g.Commit(line, 0x200), g.Commit(taps, 0x200), g.Commit(steps, 0x200);
    for (uint32_t k = 0; k < 0x80; ++k) {
      g.WF(line + 4 * k, float(unit(rng) * 0.002));
      // Noise-shaping coefficients: a few large, then decaying, signs mixed.
      g.WF(taps + 4 * k, c.values == Values::kLoud && rng() % 4 == 0 ? float(unit(rng) * 1e20)
                                                                       : float(unit(rng) * 2.5 / (1 + k)));
      g.WF(steps + 4 * k, float(unit(rng) * 1e-3));
    }
    if (c.sick_line) g.WF(line + 4 * uint32_t(rng() % std::max(order, 1)), SpecialFloat(rng));
    g.W32(f + 0, uint32_t(rng())), g.W32(f + 4, uint32_t(rng()));
    g.W32(f + 8, c.ramp ? uint32_t(1 + rng() % (c.count + 3)) : (rng() & 1 ? 0 : uint32_t(-int32_t(rng() % 5))));
    g.W32(f + 12, line), g.W32(f + 16, taps), g.W32(f + 20, steps), g.W32(f + 24, uint32_t(rng()));
    g.W32(f + 28, 64), g.W32(f + 32, 64), g.W32(f + 36, uint32_t(order));
    g.W32(f + 40, uint32_t(rng() % uint32_t(std::max(order, 1))));
  }
  // Every register drawn, upper halves included; then the arguments.
  for (int n = 0; n < 32; ++n) ctx.Gpr(n).u64 = rng(), ctx.Fpr(n).u64 = rng();
  for (any360::xdk::ppc_model::Cr* cr : {&ctx.cr0, &ctx.cr1, &ctx.cr2, &ctx.cr3, &ctx.cr4, &ctx.cr5, &ctx.cr6, &ctx.cr7}) {
    cr->lt = rng() & 1, cr->gt = rng() & 1, cr->eq = rng() & 1, cr->so = rng() & 1;
  }
  ctx.xer.so = rng() & 1, ctx.xer.ov = rng() & 1, ctx.xer.ca = rng() & 1;
  ctx.lr = 0x82C5B59Cu | (rng() & 0xFFFFFFFF00000000ull);
  ctx.ctr.u64 = rng();
  ctx.r1.u64 = (rng() & 0xFFFFFFFF00000000ull) | c.r1;
  ctx.r3.u64 = (rng() & 0xFFFFFFFF00000000ull) | kState;
  ctx.r4.u64 = (rng() & 0xFFFFFFFF00000000ull) | kInPointers;
  ctx.r5.u64 = (rng() & 0xFFFFFFFF00000000ull) | kOutPointers;
  ctx.r6.u64 = (rng() & 0xFFFFFFFF00000000ull) | c.count;
  ctx.fpscr.csr = (_mm_getcsr() & ~0x8040u) | (c.flush ? 0x8040u : 0u);
}

inline const char* RegisterDifference(const Ctx& a, const Ctx& b) {
  static char name[16];
  for (int n = 0; n < 32; ++n) {
    if (const_cast<Ctx&>(a).Gpr(n).u64 != const_cast<Ctx&>(b).Gpr(n).u64) return std::snprintf(name, 16, "r%d", n), name;
    if (const_cast<Ctx&>(a).Fpr(n).u64 != const_cast<Ctx&>(b).Fpr(n).u64) return std::snprintf(name, 16, "f%d", n), name;
  }
  const any360::xdk::ppc_model::Cr* ca[] = {&a.cr0, &a.cr1, &a.cr2, &a.cr3, &a.cr4, &a.cr5, &a.cr6, &a.cr7};
  const any360::xdk::ppc_model::Cr* cb[] = {&b.cr0, &b.cr1, &b.cr2, &b.cr3, &b.cr4, &b.cr5, &b.cr6, &b.cr7};
  for (int n = 0; n < 8; ++n) {
    if (ca[n]->lt != cb[n]->lt || ca[n]->gt != cb[n]->gt || ca[n]->eq != cb[n]->eq || ca[n]->so != cb[n]->so) {
      return std::snprintf(name, 16, "cr%d", n), name;
    }
  }
  if (a.xer.so != b.xer.so || a.xer.ov != b.xer.ov || a.xer.ca != b.xer.ca) return "xer";
  if (a.lr != b.lr) return "lr";
  if (a.ctr.u64 != b.ctr.u64) return "ctr";
  // The control bits (the exception flags MXCSR collects are not the guest's: either side may raise others).
  if ((a.fpscr.csr ^ b.fpscr.csr) & ~0x3Fu) return "fpscr";
  if (a.msr != b.msr || a.reserved.u64 != b.reserved.u64) return "msr";
  return nullptr;
}

// The first byte that differs between the two spaces' laid-out ranges, or 0.
inline uint32_t MemoryDifference(const Guest& a, const Guest& b) {
  for (const auto& [at, size] : a.ranges) {
    if (std::memcmp(a.base + at, b.base + at, size) != 0) {
      for (uint32_t k = 0; k < size; ++k) {
        if (a.base[at + k] != b.base[at + k]) return at + k;
      }
    }
  }
  return 0;
}

// Runs `call` on the context with the host's control word as the case sets it, the word as the call leaves it after.
template <class Call>
inline void WithCsr(Ctx& ctx, Call call) {
  const uint32_t saved = _mm_getcsr();
  _mm_setcsr(ctx.fpscr.csr);
  call();
  ctx.fpscr.csr = ((_mm_getcsr() ^ ctx.fpscr.csr) & ~0x3Fu) == 0 ? ctx.fpscr.csr : ctx.fpscr.csr | 0x80000000u;  // (a stray write shows)
  _mm_setcsr(saved);
}

// The cases: each order the engine makes and the edges, every flag, the layouts, the value sets, several seeds.
inline std::vector<Case> Cases() {
  std::vector<Case> cases;
  std::mt19937_64 rng(0xF9A);
  for (int order : {0, 1, 2, 3, 23, 31, 47, 63, 64, -1}) {
    for (uint32_t count : {0u, 1u, 2u, 3u, 7u, 64u, 256u, 300u}) {
      Case c;
      c.order = order, c.count = count, c.channels = int(1 + rng() % 8);
      c.quiet = rng() % 5 == 0, c.flush = rng() & 1;
      cases.push_back(c);
    }
  }
  for (Layout layout : {Layout::kInPlace, Layout::kApart, Layout::kOutBelowIn, Layout::kOutAboveIn, Layout::kOutOverLine,
                        Layout::kSameBuffers, Layout::kChained, Layout::kSharedFilter, Layout::kOutOverNextLine}) {
    for (Values values : {Values::kAudio, Values::kSpecial, Values::kLoud, Values::kTiny}) {
      for (int k = 0; k < 3; ++k) {
        Case c;
        c.layout = layout, c.values = values, c.order = int(rng() % 65), c.channels = int(1 + rng() % 8);
        c.count = uint32_t(rng() % 300), c.quiet = rng() % 6 == 0, c.flush = rng() & 1;
        c.null_filters = rng() % 4 == 0, c.ramp = rng() % 4 == 0, c.sick_line = rng() % 5 == 0;
        cases.push_back(c);
      }
    }
  }
  for (double scale : {1.0, 2.0, 128.0, 32767.0, 8388608.0, 2147483648.0, 1e12, 1e-3, 1e300, 1e-310}) {
    for (Values values : {Values::kAudio, Values::kSpecial}) {
      Case c;
      c.scale = scale, c.values = values, c.count = 100, c.order = 31, c.channels = 2;
      cases.push_back(c);
    }
  }
  for (int k = 0; k < 8; ++k) {
    Case c;
    c.shaping = false, c.count = uint32_t(rng() % 300), c.channels = int(rng() % 9);
    c.layout = k % 2 ? Layout::kOutBelowIn : Layout::kOutAboveIn;
    cases.push_back(c);
  }
  for (int k = 0; k < 6; ++k) {
    Case c;
    c.ramp = true, c.order = k < 3 ? 31 : int(rng() % 65), c.count = uint32_t(1 + rng() % 200);
    cases.push_back(c);
  }
  {
    Case c;  // no channels
    c.channels = 0;
    cases.push_back(c);
  }
  return cases;
}

}  // namespace lionhead_noise_test
