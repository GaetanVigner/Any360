// What the CPU translator's tests share: register states drawn as a title's data gives them, and the comparison of
// two contexts register by register.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "any360/xdk/ppc_model.h"
#include "cpu_space.h"

namespace any360::cpu::test {

using any360::xdk::Memory;
using any360::xdk::ppc_model::Cr;
using any360::xdk::ppc_model::Ctx;

inline int g_failures = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      ++any360::cpu::test::g_failures;                                       \
    }                                                                        \
  } while (0)

// A vector lane: a float in eighths (8 in 16), a data word (3 in 16), or an edge value (5 in 16): zeros, ones,
// infinities, quiet and signalling NaNs, denormals, the smallest normal, the largest float.
inline uint32_t VectorLane(uint32_t h) {
  static constexpr uint32_t kEdges[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u,
                                        0xFF800000u, 0x7FC00000u, 0xFFA00001u, 0x00000001u, 0x807FFFFFu,
                                        0x00800000u, 0x7F7FFFFFu, 0x00400000u};
  if ((h & 15) < 8) return std::bit_cast<uint32_t>(float(int32_t((h >> 4) % 2001) - 1000) / 8.0f);
  if ((h & 15) < 11) return DataWord(h >> 4);
  return kEdges[(h >> 4) % (sizeof kEdges / sizeof kEdges[0])];
}

inline Ctx RandomState(uint32_t seed) {
  Ctx ctx;
  uint32_t n = 0;
  auto next = [&] { return Hash(n++, seed ^ 0xC0FFEEu); };
  for (int r = 0; r < 32; ++r) ctx.Gpr(r).u64 = DataWord(next());
  for (int r = 0; r < 32; ++r) ctx.Fpr(r).f64 = double(int32_t(next() % 2001) - 1000) / 8.0;
  ctx.r1.u64 = kStackTop - 0x400;
  ctx.r13.u64 = kWindow + 0x100;
  Cr* fields[8] = {&ctx.cr0, &ctx.cr1, &ctx.cr2, &ctx.cr3, &ctx.cr4, &ctx.cr5, &ctx.cr6, &ctx.cr7};
  for (Cr* f : fields) {
    const uint32_t h = next();
    f->lt = h & 1, f->gt = (h >> 1) & 1, f->eq = (h >> 2) & 1, f->so = (h >> 3) & 1;
  }
  ctx.xer.so = next() & 1;
  ctx.lr = DataWord(next());
  ctx.ctr.u64 = DataWord(next());
  const uint32_t flush = any360::xdk::ppc_model::Fpscr::kFlushMask;
  ctx.fpscr.csr = next() & 1 ? (ctx.fpscr.csr | flush) : (ctx.fpscr.csr & ~flush);
  ctx.xer.ca = next() & 1;
  ctx.msr = next();
  ctx.reserved.u64 = DataWord(next());
  for (int r = 0; r < 128; ++r) {
    for (int lane = 0; lane < 4; ++lane) ctx.Vr(r).u32[lane] = VectorLane(next());
  }
  return ctx;
}

// RandomState(seed) with about half of r3-r12 and r14-r31 drawn from values (Variant of one), the rest as drawn.
inline Ctx AimedState(uint32_t seed, const uint32_t* values, uint32_t count) {
  Ctx ctx = RandomState(seed);
  if (!count) return ctx;
  for (int r = 3; r < 32; ++r) {
    const uint32_t h = Hash(uint32_t(r), seed ^ 0xA1A1u);
    if (r != 13 && (h & 1)) ctx.Gpr(r).u64 = Variant(values[(h >> 8) % count], h >> 1);
  }
  return ctx;
}

// Runs f on ctx with the host's floating-point mode the context's (the flush mode it enters with), then puts the
// thread's mode back.
template <typename F>
void RunFrom(F&& f, Ctx& ctx) {
  const uint32_t saved = _mm_getcsr();
  _mm_setcsr(ctx.fpscr.csr);
  f(ctx);
  _mm_setcsr(saved);
}

inline bool IsDoubleNan(uint64_t x) { return (x & 0x7FF0000000000000ull) == 0x7FF0000000000000ull && (x << 12); }
inline bool IsSingleNan(uint32_t x) { return (x & 0x7F800000u) == 0x7F800000u && (x << 9); }

// The registers where two contexts differ, "" when none. With nan_payloads, a floating-point register, or a vector
// element, that holds a NaN in both with another payload is counted there instead: which operand's NaN an operation
// gives between two NaN operands is the host compiler's choice in both versions.
inline std::string Differences(const Ctx& a, const Ctx& b, uint64_t* nan_payloads = nullptr) {
  std::string out;
  char line[96];
  for (int r = 0; r < 32; ++r) {
    const uint64_t x = const_cast<Ctx&>(a).Gpr(r).u64, y = const_cast<Ctx&>(b).Gpr(r).u64;
    if (x != y) std::snprintf(line, sizeof line, " r%d %016llx/%016llx", r, (unsigned long long)x, (unsigned long long)y), out += line;
  }
  for (int r = 0; r < 32; ++r) {
    const uint64_t x = const_cast<Ctx&>(a).Fpr(r).u64, y = const_cast<Ctx&>(b).Fpr(r).u64;
    if (x != y && nan_payloads && IsDoubleNan(x) && IsDoubleNan(y)) {
      ++*nan_payloads;
      continue;
    }
    if (x != y) std::snprintf(line, sizeof line, " f%d %016llx/%016llx", r, (unsigned long long)x, (unsigned long long)y), out += line;
  }
  for (int r = 0; r < 128; ++r) {
    const auto& x = const_cast<Ctx&>(a).Vr(r);
    const auto& y = const_cast<Ctx&>(b).Vr(r);
    bool differs = false;
    for (int lane = 0; lane < 4; ++lane) {
      if (x.u32[lane] == y.u32[lane]) continue;
      if (nan_payloads && IsSingleNan(x.u32[lane]) && IsSingleNan(y.u32[lane])) {
        ++*nan_payloads;
      } else {
        differs = true;
      }
    }
    if (differs) {
      std::snprintf(line, sizeof line, " v%d %08x%08x%08x%08x/%08x%08x%08x%08x", r, x.u32[3], x.u32[2], x.u32[1], x.u32[0],
                    y.u32[3], y.u32[2], y.u32[1], y.u32[0]);
      out += line;
    }
  }
  const Cr* fa[8] = {&a.cr0, &a.cr1, &a.cr2, &a.cr3, &a.cr4, &a.cr5, &a.cr6, &a.cr7};
  const Cr* fb[8] = {&b.cr0, &b.cr1, &b.cr2, &b.cr3, &b.cr4, &b.cr5, &b.cr6, &b.cr7};
  for (int i = 0; i < 8; ++i) {
    if (fa[i]->lt != fb[i]->lt || fa[i]->gt != fb[i]->gt || fa[i]->eq != fb[i]->eq || fa[i]->so != fb[i]->so) {
      std::snprintf(line, sizeof line, " cr%d %d%d%d%d/%d%d%d%d", i, fa[i]->lt, fa[i]->gt, fa[i]->eq, fa[i]->so, fb[i]->lt,
                    fb[i]->gt, fb[i]->eq, fb[i]->so);
      out += line;
    }
  }
  if (a.xer.so != b.xer.so || a.xer.ov != b.xer.ov || a.xer.ca != b.xer.ca) out += " xer";
  if (a.lr != b.lr) std::snprintf(line, sizeof line, " lr %llx/%llx", (unsigned long long)a.lr, (unsigned long long)b.lr), out += line;
  if (a.ctr.u64 != b.ctr.u64) {
    std::snprintf(line, sizeof line, " ctr %llx/%llx", (unsigned long long)a.ctr.u64, (unsigned long long)b.ctr.u64);
    out += line;
  }
  if (a.reserved.u64 != b.reserved.u64) {
    std::snprintf(line, sizeof line, " reserved %llx/%llx", (unsigned long long)a.reserved.u64,
                  (unsigned long long)b.reserved.u64);
    out += line;
  }
  if (a.fpscr.csr != b.fpscr.csr) std::snprintf(line, sizeof line, " fpscr %x/%x", a.fpscr.csr, b.fpscr.csr), out += line;
  if (a.msr != b.msr) std::snprintf(line, sizeof line, " msr %x/%x", a.msr, b.msr), out += line;
  return out;
}

// The first guest address where the two spaces differ among the pages either touched, or 0 and false. With
// nan_payloads, a differing byte inside 8 bytes that hold a double NaN in both, or 4 bytes that hold a single NaN in
// both (big-endian, as the guest stores them; at any address, a store's may be unaligned), is counted there instead,
// once for those bytes.
inline bool MemoryDiffers(Space& a, Space& b, uint32_t* where, uint64_t* nan_payloads = nullptr) {
  auto word = [](const uint8_t* p, uint32_t n) {
    uint64_t v = 0;
    for (uint32_t i = 0; i < n; ++i) v = (v << 8) | p[i];
    return v;
  };
  auto nan_in_both = [&](const uint8_t* x, const uint8_t* y, uint32_t start, uint32_t n) {
    return n == 8 ? IsDoubleNan(word(x + start, 8)) && IsDoubleNan(word(y + start, 8))
                  : IsSingleNan(uint32_t(word(x + start, 4))) && IsSingleNan(uint32_t(word(y + start, 4)));
  };
  std::vector<uint32_t> pages = a.touched();
  for (uint32_t page : std::vector<uint32_t>(b.touched())) {
    if (std::find(pages.begin(), pages.end(), page) == pages.end()) pages.push_back(page);
  }
  {
    for (uint32_t page : pages) {
      const uint8_t* x = a.Page(page);
      const uint8_t* y = b.Page(page);
      if (std::memcmp(x, y, kPage) == 0) continue;
      for (uint32_t j = 0; j < kPage; ++j) {
        if (x[j] == y[j]) continue;
        uint32_t end = 0;
        for (uint32_t n : {8u, 4u}) {
          for (uint32_t start = j >= n - 1 ? j - (n - 1) : 0; nan_payloads && !end && start <= j; ++start) {
            if (start + n <= kPage && nan_in_both(x, y, start, n)) end = start + n;
          }
        }
        if (!end) {
          *where = page * kPage + j;
          return true;
        }
        ++*nan_payloads;
        j = end - 1;
      }
    }
  }
  return false;
}

}  // namespace any360::cpu::test
