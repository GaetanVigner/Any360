// What the reference models that tools/ppc_model.py writes run on: the PowerPC registers as the recompiled code has
// them, the guest memory as any360/xdk/crt.h's Memory (big-endian words), the vector unit's helpers. A model so made is
// a title's recompiled functions turned into code that needs neither the runtime nor the title: the same statements,
// on a context of their own. It is for the functions too long to transcribe by hand (an effect's whole chain); the
// native ones are tested against it, and the title's own code against them in game.
//
// The semantics follow the recompiler's (ReXGlue): a condition field's compare, the host's flush-to-zero mode as the
// floating-point status word's flush bit, vmaddfp rounded once (FMA3 when the processor has it, else the same result
// from doubles rounded to odd), the save and restore helpers of the PowerPC ABI (__savegprlr_N stores r_N..r31 below
// r1 and lr at r1 - 8; __savefpr_N stores f_N..f31 below r12, __restfpr_N loads them, and both turn the flush mode
// off as the recompiler's lfd and stfd do).
#pragma once

#include <atomic>
#include <bit>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

#include <emmintrin.h>
#include <smmintrin.h>
#include <tmmintrin.h>

#include "any360/xdk/crt.h"

namespace any360::xdk::ppc_model {

union Reg {
  int8_t s8;
  uint8_t u8;
  int16_t s16;
  uint16_t u16;
  int32_t s32;
  uint32_t u32;
  int64_t s64;
  uint64_t u64;
  float f32;
  double f64;
};

union alignas(16) VReg {
  int8_t s8[16];
  uint8_t u8[16];
  int16_t s16[8];
  uint16_t u16[8];
  int32_t s32[4];
  uint32_t u32[4];
  int64_t s64[2];
  uint64_t u64[2];
  float f32[4];
  double f64[2];
};

struct Xer {
  uint8_t so = 0, ov = 0, ca = 0;
};

struct Cr {
  uint8_t lt = 0, gt = 0, eq = 0;
  union {
    uint8_t so = 0;
    uint8_t un;
  };
  template <typename T>
  void compare(T left, T right, const Xer& xer) {
    lt = left < right;
    gt = left > right;
    eq = left == right;
    so = xer.so;
  }
  // A vector compare's record form into cr6: lt when every element's mask is set (the sign bits equal imm), eq when
  // none is.
  void setFromMask(__m128 mask, int imm) {
    const int m = _mm_movemask_ps(mask);
    lt = m == imm, gt = 0, eq = m == 0, so = 0;
  }
  void setFromMask(__m128i mask, int imm) {
    const int m = _mm_movemask_epi8(mask);
    lt = m == imm, gt = 0, eq = m == 0, so = 0;
  }
  void compare(double left, double right) {
    un = std::isnan(left) || std::isnan(right);
    lt = !un && left < right;
    gt = !un && left > right;
    eq = !un && left == right;
  }
};

// The flush bit (MXCSR's flush-to-zero and denormals-are-zero), set and cleared as the recompiled code does.
struct Fpscr {
  static constexpr uint32_t kFlushMask = 0x8040;
  static constexpr uint32_t kRoundMask = 0x6000;
  uint32_t csr = _mm_getcsr();
  // The guest's rounding mode (FPSCR RN: nearest, toward zero, up, down) from the host's (MXCSR RC), and back.
  uint32_t loadFromHost() {
    static constexpr uint32_t kHostToGuest[] = {0, 3, 2, 1};
    csr = _mm_getcsr();
    return kHostToGuest[(csr & kRoundMask) >> 13];
  }
  void storeFromGuest(uint32_t value) {
    static constexpr uint32_t kGuestToHost[] = {0x0000, 0x6000, 0x4000, 0x2000};
    csr = (csr & ~kRoundMask) | kGuestToHost[value & 3];
    _mm_setcsr(csr);
  }
  void enableFlushMode() {
    if ((csr & kFlushMask) != kFlushMask) {
      csr |= kFlushMask;
      _mm_setcsr(csr);
    }
  }
  void disableFlushMode() {
    if ((csr & kFlushMask) != 0) {
      csr &= ~kFlushMask;
      _mm_setcsr(csr);
    }
  }
  void enableFlushModeUnconditional() {
    csr |= kFlushMask;
    _mm_setcsr(csr);
  }
  void disableFlushModeUnconditional() {
    csr &= ~kFlushMask;
    _mm_setcsr(csr);
  }
};

#define ANY360_PPC_MODEL_REGS(X)                                                                                     \
  X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) X(16) X(17) X(18) X(19)     \
      X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31)

struct Ctx {
#define ANY360_PPC_MODEL_GPR(n) Reg r##n{.u64 = 0};
#define ANY360_PPC_MODEL_FPR(n) Reg f##n{.u64 = 0};
  ANY360_PPC_MODEL_REGS(ANY360_PPC_MODEL_GPR)
  ANY360_PPC_MODEL_REGS(ANY360_PPC_MODEL_FPR)
#undef ANY360_PPC_MODEL_GPR
#undef ANY360_PPC_MODEL_FPR
#define ANY360_PPC_MODEL_VR(n) VReg v##n{.u64 = {}};
#define ANY360_PPC_MODEL_VR10(n) ANY360_PPC_MODEL_VR(n##0) ANY360_PPC_MODEL_VR(n##1) ANY360_PPC_MODEL_VR(n##2) \
  ANY360_PPC_MODEL_VR(n##3) ANY360_PPC_MODEL_VR(n##4) ANY360_PPC_MODEL_VR(n##5) ANY360_PPC_MODEL_VR(n##6)        \
  ANY360_PPC_MODEL_VR(n##7) ANY360_PPC_MODEL_VR(n##8) ANY360_PPC_MODEL_VR(n##9)
  ANY360_PPC_MODEL_VR(0) ANY360_PPC_MODEL_VR(1) ANY360_PPC_MODEL_VR(2) ANY360_PPC_MODEL_VR(3) ANY360_PPC_MODEL_VR(4)
  ANY360_PPC_MODEL_VR(5) ANY360_PPC_MODEL_VR(6) ANY360_PPC_MODEL_VR(7) ANY360_PPC_MODEL_VR(8) ANY360_PPC_MODEL_VR(9)
  ANY360_PPC_MODEL_VR10(1) ANY360_PPC_MODEL_VR10(2) ANY360_PPC_MODEL_VR10(3) ANY360_PPC_MODEL_VR10(4)
  ANY360_PPC_MODEL_VR10(5) ANY360_PPC_MODEL_VR10(6) ANY360_PPC_MODEL_VR10(7) ANY360_PPC_MODEL_VR10(8)
  ANY360_PPC_MODEL_VR10(9) ANY360_PPC_MODEL_VR10(10) ANY360_PPC_MODEL_VR10(11)
  ANY360_PPC_MODEL_VR(120) ANY360_PPC_MODEL_VR(121) ANY360_PPC_MODEL_VR(122) ANY360_PPC_MODEL_VR(123)
  ANY360_PPC_MODEL_VR(124) ANY360_PPC_MODEL_VR(125) ANY360_PPC_MODEL_VR(126) ANY360_PPC_MODEL_VR(127)
#undef ANY360_PPC_MODEL_VR10
#undef ANY360_PPC_MODEL_VR
  Cr cr0{}, cr1{}, cr2{}, cr3{}, cr4{}, cr5{}, cr6{}, cr7{};
  Xer xer{};
  Fpscr fpscr{};
  uint64_t lr = 0;
  Reg ctr{.u64 = 0};
  uint32_t msr = 0x200A000;
  Reg reserved{.u64 = 0};

  Reg& Gpr(int n);
  Reg& Fpr(int n);
  VReg& Vr(int n);
};
// By member, not by pointer arithmetic: a context local to a call stays in host registers.
#define ANY360_PPC_MODEL_GPR(n) &Ctx::r##n,
#define ANY360_PPC_MODEL_FPR(n) &Ctx::f##n,
inline constexpr Reg Ctx::*kGprs[32] = {ANY360_PPC_MODEL_REGS(ANY360_PPC_MODEL_GPR)};
inline constexpr Reg Ctx::*kFprs[32] = {ANY360_PPC_MODEL_REGS(ANY360_PPC_MODEL_FPR)};
#undef ANY360_PPC_MODEL_GPR
#undef ANY360_PPC_MODEL_FPR
inline Reg& Ctx::Gpr(int n) { return this->*kGprs[n]; }
inline Reg& Ctx::Fpr(int n) { return this->*kFprs[n]; }
static_assert(offsetof(Ctx, v127) - offsetof(Ctx, v0) == 127 * sizeof(VReg));
inline VReg& Ctx::Vr(int n) { return (&v0)[n]; }
static_assert(sizeof(Reg) == 8);

inline uint8_t* Raw(const Memory& m, uint32_t address) { return m.Host(address); }
inline uint8_t Load8(const Memory& m, uint32_t a) { return *m.Host(a); }
inline uint16_t Load16(const Memory& m, uint32_t a) {
  uint16_t v;
  std::memcpy(&v, m.Host(a), 2);
  return std::byteswap(v);
}
inline uint32_t Load32(const Memory& m, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, m.Host(a), 4);
  return std::byteswap(v);
}
inline uint64_t Load64(const Memory& m, uint32_t a) {
  uint64_t v;
  std::memcpy(&v, m.Host(a), 8);
  return std::byteswap(v);
}
inline void Store8(const Memory& m, uint32_t a, uint8_t v) { *m.Host(a) = v; }
inline void Store16(const Memory& m, uint32_t a, uint16_t v) {
  v = std::byteswap(v);
  std::memcpy(m.Host(a), &v, 2);
}
inline void Store32(const Memory& m, uint32_t a, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(m.Host(a), &v, 4);
}
inline void Store64(const Memory& m, uint32_t a, uint64_t v) {
  v = std::byteswap(v);
  std::memcpy(m.Host(a), &v, 8);
}

// The same accesses through volatile pointers, as the runtime's REX_LOAD / REX_STORE: each one a load or a store the
// compiler keeps (a loop that polls a word another thread writes reads it every time). Translated code a title binds
// uses these (ANY360_CPU_VOLATILE_MEMORY).
namespace volatile_memory {
inline uint8_t Load8(const Memory& m, uint32_t a) { return *reinterpret_cast<volatile uint8_t*>(m.Host(a)); }
inline uint16_t Load16(const Memory& m, uint32_t a) {
  return std::byteswap(*reinterpret_cast<volatile uint16_t*>(m.Host(a)));
}
inline uint32_t Load32(const Memory& m, uint32_t a) {
  return std::byteswap(*reinterpret_cast<volatile uint32_t*>(m.Host(a)));
}
inline uint64_t Load64(const Memory& m, uint32_t a) {
  return std::byteswap(*reinterpret_cast<volatile uint64_t*>(m.Host(a)));
}
inline void Store8(const Memory& m, uint32_t a, uint8_t v) { *reinterpret_cast<volatile uint8_t*>(m.Host(a)) = v; }
inline void Store16(const Memory& m, uint32_t a, uint16_t v) {
  *reinterpret_cast<volatile uint16_t*>(m.Host(a)) = std::byteswap(v);
}
inline void Store32(const Memory& m, uint32_t a, uint32_t v) {
  *reinterpret_cast<volatile uint32_t*>(m.Host(a)) = std::byteswap(v);
}
inline void Store64(const Memory& m, uint32_t a, uint64_t v) {
  *reinterpret_cast<volatile uint64_t*>(m.Host(a)) = std::byteswap(v);
}
}  // namespace volatile_memory

// tools/ppc_model.py --promote-memory's check: [lo, hi) shares no byte with any of the n spans
// [base + spans[i][0], base + spans[i][1]) (guest addresses, unwrapped).
inline bool ApartFromAll(int64_t lo, int64_t hi, int64_t base, const int64_t (*spans)[2], int n) {
  for (int i = 0; i < n; ++i) {
    if (lo < base + spans[i][1] && base + spans[i][0] < hi) return false;
  }
  return true;
}

// How many times the loops tools/ppc_model.py --promote-memory promoted took their promoted path, and how many times
// their check sent them to the plain copy (the tests assert which); and a switch that makes every check fail (the
// tests run the plain copies with it).
inline std::atomic<uint64_t> g_promoted_loops{0};
inline std::atomic<uint64_t> g_plain_loops{0};
inline std::atomic<bool> g_force_plain_loops{false};

// Register n of any context with ReXGlue's member names (Ctx here, the runtime's PPCContext in a title), by member.
#define ANY360_PPC_MODEL_MEMBER_GPR(n) &C::r##n,
#define ANY360_PPC_MODEL_MEMBER_FPR(n) &C::f##n,
template <typename C>
inline constexpr decltype(&C::r0) kGprMembers[32] = {ANY360_PPC_MODEL_REGS(ANY360_PPC_MODEL_MEMBER_GPR)};
template <typename C>
inline constexpr decltype(&C::f0) kFprMembers[32] = {ANY360_PPC_MODEL_REGS(ANY360_PPC_MODEL_MEMBER_FPR)};
#undef ANY360_PPC_MODEL_MEMBER_GPR
#undef ANY360_PPC_MODEL_MEMBER_FPR
template <typename C>
inline auto& GprOf(C& ctx, int n) { return ctx.*kGprMembers<C>[n]; }
template <typename C>
inline auto& FprOf(C& ctx, int n) { return ctx.*kFprMembers<C>[n]; }
template <typename C>
inline auto& VrOf(C& ctx, int n) { return (&ctx.v0)[n]; }

// The PowerPC ABI's register save and restore helpers. Always inlined and unrolled (`first` is a constant where the
// recompiled code calls them): a call left out of line would take the context's address, and a context local to a
// native leaf (tools/ppc_model.py --native) would then stay in memory instead of in host registers.
#define ANY360_PPC_MODEL_HELPER __attribute__((always_inline)) inline
template <typename C>
ANY360_PPC_MODEL_HELPER void SaveGprLr(C& ctx, const Memory& m, int first) {
#pragma GCC unroll 32
  for (int i = first; i < 32; ++i) Store64(m, ctx.r1.u32 - 8 * (32 - i) - 8, GprOf(ctx, i).u64);
  Store32(m, ctx.r1.u32 - 8, ctx.r12.u32);
}
template <typename C>
ANY360_PPC_MODEL_HELPER void RestGprLr(C& ctx, const Memory& m, int first) {
#pragma GCC unroll 32
  for (int i = first; i < 32; ++i) GprOf(ctx, i).u64 = Load64(m, ctx.r1.u32 - 8 * (32 - i) - 8);
  ctx.r12.u64 = Load32(m, ctx.r1.u32 - 8);
  ctx.lr = ctx.r12.u64;
}
template <typename C>
ANY360_PPC_MODEL_HELPER void SaveFpr(C& ctx, const Memory& m, int first) {
  ctx.fpscr.disableFlushMode();
#pragma GCC unroll 32
  for (int i = first; i < 32; ++i) Store64(m, ctx.r12.u32 - 8 * (32 - i), FprOf(ctx, i).u64);
}
template <typename C>
ANY360_PPC_MODEL_HELPER void RestFpr(C& ctx, const Memory& m, int first) {
  ctx.fpscr.disableFlushMode();
#pragma GCC unroll 32
  for (int i = first; i < 32; ++i) FprOf(ctx, i).u64 = Load64(m, ctx.r12.u32 - 8 * (32 - i));
}
#undef ANY360_PPC_MODEL_HELPER

// The byte masks the recompiled code shuffles unaligned vector loads and stores with (lvlx / lvrx and the like).
alignas(16) inline constexpr uint8_t VectorMaskL[256] = {
    0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00,
    0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,
    0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02,
    0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03,
    0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D, 0x0C,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E, 0x0D,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0E,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F,
};
alignas(16) inline constexpr uint8_t VectorMaskR[256] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF, 0xFF,
    0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF, 0xFF,
    0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0xFF,
};

__attribute__((target("ssse3"))) inline __m128i ShuffleEpi8(__m128i a, __m128i mask) {
  return _mm_shuffle_epi8(a, mask);
}

// __savevmx_N / __restvmx_N: v_N..v31 (N 14-31) or v_N..v127 (N 64-127) at r12 - 16 * (32 - i) (or 128 - i), each
// 16-byte block in the guest's byte order; r11 keeps the last offset, -16.
template <typename C>
__attribute__((always_inline)) inline void SaveVmx(C& ctx, const Memory& m, int first) {
  const int top = first < 32 ? 32 : 128;
#pragma GCC unroll 64
  for (int i = first; i < top; ++i) {
    const uint32_t ea = (ctx.r12.u32 - uint32_t(16 * (top - i))) & ~0xFu;
    _mm_store_si128(reinterpret_cast<__m128i*>(m.Host(ea)),
                    ShuffleEpi8(_mm_load_si128(reinterpret_cast<const __m128i*>(VrOf(ctx, i).u8)),
                                     _mm_load_si128(reinterpret_cast<const __m128i*>(VectorMaskL))));
  }
  ctx.r11.s64 = -16;
}
template <typename C>
__attribute__((always_inline)) inline void RestVmx(C& ctx, const Memory& m, int first) {
  const int top = first < 32 ? 32 : 128;
#pragma GCC unroll 64
  for (int i = first; i < top; ++i) {
    const uint32_t ea = (ctx.r12.u32 - uint32_t(16 * (top - i))) & ~0xFu;
    _mm_store_si128(reinterpret_cast<__m128i*>(VrOf(ctx, i).u8),
                    ShuffleEpi8(_mm_load_si128(reinterpret_cast<const __m128i*>(m.Host(ea))),
                                     _mm_load_si128(reinterpret_cast<const __m128i*>(VectorMaskL))));
  }
  ctx.r11.s64 = -16;
}

// vmaddfp: a * b + c rounded once, as the recompiler's: FMA3 when the processor has it, else exact double products,
// the error of the double sum, and that sum rounded to odd before it is rounded to float (the same bits).
namespace detail {
inline __m128d FusedToOdd(__m128d a, __m128d b, __m128d c) {
  const __m128d product = _mm_mul_pd(a, b);
  const __m128d sum = _mm_add_pd(product, c);
  const __m128d c_part = _mm_sub_pd(sum, product);
  const __m128d error = _mm_add_pd(_mm_sub_pd(product, _mm_sub_pd(sum, c_part)), _mm_sub_pd(c, c_part));
  const __m128i inexact =
      _mm_castpd_si128(_mm_andnot_pd(_mm_cmpeq_pd(error, _mm_setzero_pd()), _mm_cmpord_pd(error, error)));
  const __m128i bits = _mm_castpd_si128(sum);
  const __m128i one = _mm_set1_epi64x(1);
  const __m128i low_bit = _mm_and_si128(bits, one);
  // even: the last bit is 0 (64-bit compare from two 32-bit ones; the high half of (bits & 1) is 0)
  const __m128i even32 = _mm_cmpeq_epi32(low_bit, _mm_setzero_si128());
  const __m128i even = _mm_and_si128(even32, _mm_shuffle_epi32(even32, _MM_SHUFFLE(2, 3, 0, 1)));
  const __m128i opposite = _mm_srli_epi64(_mm_xor_si128(bits, _mm_castpd_si128(error)), 63);
  const __m128i step = _mm_sub_epi64(one, _mm_slli_epi64(opposite, 1));
  return _mm_castsi128_pd(_mm_add_epi64(bits, _mm_and_si128(step, _mm_and_si128(inexact, even))));
}
inline __m128 EmulatedVmaddfp(__m128 a, __m128 b, __m128 c) {
  const __m128d low = FusedToOdd(_mm_cvtps_pd(a), _mm_cvtps_pd(b), _mm_cvtps_pd(c));
  const __m128d high =
      FusedToOdd(_mm_cvtps_pd(_mm_movehl_ps(a, a)), _mm_cvtps_pd(_mm_movehl_ps(b, b)), _mm_cvtps_pd(_mm_movehl_ps(c, c)));
  return _mm_movelh_ps(_mm_cvtpd_ps(low), _mm_cvtpd_ps(high));
}
inline bool HostHasFma() {
  uint32_t regs[4];
  __asm__("cpuid" : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3]) : "a"(1u), "c"(0u));
  constexpr uint32_t kFmaOsxsaveAvx = (1u << 12) | (1u << 27) | (1u << 28);
  if ((regs[2] & kFmaOsxsaveAvx) != kFmaOsxsaveAvx) return false;
  uint32_t xcr0[2];
  __asm__("xgetbv" : "=a"(xcr0[0]), "=d"(xcr0[1]) : "c"(0u));
  return (xcr0[0] & 6u) == 6u;
}
inline const bool kHostHasFma = HostHasFma();
}  // namespace detail

inline __m128 Vmaddfp(__m128 a, __m128 b, __m128 c) {
  if (detail::kHostHasFma) {
    __asm__("vfmadd213ps %2, %1, %0" : "+x"(a) : "x"(b), "x"(c));
    return a;
  }
  return detail::EmulatedVmaddfp(a, b, c);
}

// vnmsubfp: -(a * b - c), rounded once, negated by flipping the sign bit.
inline __m128 Vnmsubfp(__m128 a, __m128 b, __m128 c) {
  const __m128 sign = _mm_castsi128_ps(_mm_set1_epi32(int(0x80000000)));
  return _mm_xor_ps(Vmaddfp(a, b, _mm_xor_ps(c, sign)), sign);
}

// vmsum3fp128 / vmsum4fp128: the products and sums in double, rounded to float once and broadcast; an infinite float
// from a finite sum gives the default NaN. Host lane 3 - i holds guest element i.
namespace detail {
inline __m128 VmsumResult(__m128d sum) {
  const double total = _mm_cvtsd_f64(sum);
  float result = float(total);
  if (std::isinf(result) && std::isfinite(total)) result = std::numeric_limits<float>::quiet_NaN();
  return _mm_set1_ps(result);
}
inline void VmsumProducts(__m128 a, __m128 b, __m128d& wz, __m128d& yx) {
  wz = _mm_mul_pd(_mm_cvtps_pd(a), _mm_cvtps_pd(b));
  yx = _mm_mul_pd(_mm_cvtps_pd(_mm_movehl_ps(a, a)), _mm_cvtps_pd(_mm_movehl_ps(b, b)));
}
}  // namespace detail

// (x + z) + y
inline __m128 Vmsum3fp(__m128 a, __m128 b) {
  __m128d wz, yx;
  detail::VmsumProducts(a, b, wz, yx);
  const __m128d pairs = _mm_add_pd(yx, wz);
  return detail::VmsumResult(_mm_add_sd(_mm_unpackhi_pd(pairs, pairs), yx));
}

// (x + z) + (y + w)
inline __m128 Vmsum4fp(__m128 a, __m128 b) {
  __m128d wz, yx;
  detail::VmsumProducts(a, b, wz, yx);
  const __m128d pairs = _mm_add_pd(yx, wz);
  return detail::VmsumResult(_mm_add_sd(_mm_unpackhi_pd(pairs, pairs), pairs));
}

// vperm: each byte of c picks a byte of a (0-15) or b (16-31), in the host's reversed byte order.
__attribute__((target("sse4.1"))) inline __m128i PermEpi8(__m128i a, __m128i b, __m128i c) {
  const __m128i low = _mm_set1_epi8(0xF);
  const __m128i index = _mm_sub_epi8(low, _mm_and_si128(c, low));
  return _mm_blendv_epi8(_mm_shuffle_epi8(a, index), _mm_shuffle_epi8(b, index), _mm_slli_epi32(c, 3));
}

// _mm_permute_ps(a, imm) with SSE's shuffle.
template <int imm>
inline __m128 PermutePs(__m128 a) {
  return _mm_shuffle_ps(a, a, imm);
}

// lvsl / lvsr: row s (the address's low four bits) holds the permute control vperm takes, in the host's reversed
// byte order: L[s][k] = 15 - k + s, R[s][k] = 31 - k - s.
namespace detail {
struct ShiftTable {
  alignas(16) uint8_t v[256];
};
constexpr ShiftTable MakeShiftTable(bool left) {
  ShiftTable t{};
  for (int s = 0; s < 16; ++s) {
    for (int k = 0; k < 16; ++k) t.v[s * 16 + k] = uint8_t(left ? 15 - k + s : 31 - k - s);
  }
  return t;
}
inline constexpr ShiftTable kShiftTableL = MakeShiftTable(true), kShiftTableR = MakeShiftTable(false);
}  // namespace detail
inline constexpr const uint8_t* VectorShiftTableL = detail::kShiftTableL.v;
inline constexpr const uint8_t* VectorShiftTableR = detail::kShiftTableR.v;

// vslw: each word of a shifted left by the same word of shift (0-31).
inline __m128i SllvEpi32(__m128i a, __m128i shift) {
  alignas(16) uint32_t x[4], s[4];
  _mm_store_si128(reinterpret_cast<__m128i*>(x), a);
  _mm_store_si128(reinterpret_cast<__m128i*>(s), shift);
  for (int i = 0; i < 4; ++i) x[i] = s[i] < 32 ? x[i] << s[i] : 0;
  return _mm_load_si128(reinterpret_cast<const __m128i*>(x));
}

// vslb: each byte of a shifted left by the same byte of shift (0-7), the bits shifted out lost.
inline __m128i SllvEpi8(__m128i a, __m128i shift) {
  alignas(16) uint8_t x[16], s[16];
  _mm_store_si128(reinterpret_cast<__m128i*>(x), a);
  _mm_store_si128(reinterpret_cast<__m128i*>(s), shift);
  for (int i = 0; i < 16; ++i) x[i] = uint8_t(s[i] < 8 ? x[i] << s[i] : 0);
  return _mm_load_si128(reinterpret_cast<const __m128i*>(x));
}

// vctuxs: each single to an unsigned word, truncated and saturated to [0, 2^32 - 1]; NaN gives 0.
inline __m128i Vctuxs(__m128 src) {
  const __m128 nan = _mm_cmpunord_ps(src, src);
  const __m128 negative = _mm_cmplt_ps(src, _mm_setzero_ps());
  const __m128 max_value = _mm_set1_ps(4294967295.0f);
  const __m128 overflow = _mm_cmpge_ps(src, max_value);
  const __m128 clamped = _mm_min_ps(_mm_max_ps(src, _mm_setzero_ps()), max_value);
  const __m128 half_range = _mm_set1_ps(2147483648.0f);
  const __m128 high = _mm_cmpge_ps(clamped, half_range);
  const __m128i low_bits = _mm_cvttps_epi32(_mm_sub_ps(clamped, _mm_and_ps(high, half_range)));
  __m128i result = _mm_or_si128(low_bits, _mm_and_si128(_mm_castps_si128(high), _mm_set1_epi32(int(0x80000000u))));
  result = _mm_andnot_si128(_mm_castps_si128(nan), result);
  result = _mm_andnot_si128(_mm_castps_si128(negative), result);
  return _mm_or_si128(_mm_andnot_si128(_mm_castps_si128(overflow), result),
                      _mm_and_si128(_mm_castps_si128(overflow), _mm_set1_epi32(-1)));
}

// vpkd3d128's 2:10:10:10 bounds: 3.0 + x for x in [-511, 511] and [0, 3].
inline constexpr float kPack2101010_Min10 = std::bit_cast<float>(0x403FFE01u);
inline constexpr float kPack2101010_Max10 = std::bit_cast<float>(0x404001FFu);
inline constexpr float kPack2101010_Min2 = std::bit_cast<float>(0x40400000u);
inline constexpr float kPack2101010_Max2 = std::bit_cast<float>(0x40400003u);

// vcfux: each unsigned word to single, rounded to nearest.
__attribute__((target("sse4.1"))) inline __m128 CvtEpu32Ps(__m128i src) {
  __m128i high = _mm_add_epi32(src, _mm_set1_epi32(127));
  __m128i x = _mm_srli_epi32(_mm_slli_epi32(src, 31 - 8), 31);
  x = _mm_srai_epi32(_mm_add_epi32(x, high), 8);
  x = _mm_add_epi32(x, _mm_set1_epi32(0x4F800000));
  return _mm_blendv_ps(_mm_cvtepi32_ps(src), _mm_castsi128_ps(x), _mm_castsi128_ps(src));
}

// vctsxs: each single to a signed word, truncated and saturated; NaN gives 0.
__attribute__((target("sse4.1"))) inline __m128i Vctsxs(__m128 src) {
  const __m128 nan = _mm_cmpunord_ps(src, src);
  const __m128i truncated = _mm_cvttps_epi32(src);
  const __m128i overflow =
      _mm_andnot_si128(_mm_castps_si128(src), _mm_cmpeq_epi32(truncated, _mm_set1_epi32(INT_MIN)));
  const __m128 saturated = _mm_blendv_ps(_mm_castsi128_ps(truncated), _mm_castsi128_ps(_mm_set1_epi32(INT_MAX)),
                                         _mm_castsi128_ps(overflow));
  return _mm_andnot_si128(_mm_castps_si128(nan), _mm_castps_si128(saturated));
}

// vrsqrtefp: the vector unit's reciprocal square root estimate (12 bits, below the true value), from 32 coefficients:
// the exponent's low bit and the mantissa's top 4 bits pick one, the next 10 bits interpolate; denormals read as zero.
namespace detail {
inline constexpr uint32_t kVrsqrteCoefficients[32] = {
    0x568B4FD, 0x4F3AF97, 0x48DAAA5, 0x435A618, 0x3E7A1E4, 0x3A29DFE, 0x3659A5C, 0x32E96F8,
    0x2FC93CA, 0x2D090CE, 0x2A88DFE, 0x2838B57, 0x26188D4, 0x2438673, 0x2268431, 0x20B820B,
    0x3D27FFA, 0x3807C29, 0x33878AA, 0x2F97572, 0x2C27279, 0x2926FB7, 0x2666D26, 0x23F6AC0,
    0x21D6881, 0x1FD6665, 0x1E16468, 0x1C76287, 0x1AF60C1, 0x1995F12, 0x1855D79, 0x1735BF4,
};
inline uint32_t VrsqrteTableValue(uint32_t input) {
  const uint32_t mantissa = input & 0x7FFFFF;
  const uint32_t coefficient = kVrsqrteCoefficients[(((input >> 23) & 1) << 4) | (mantissa >> 19)];
  uint32_t estimate = ((coefficient << 10) & 0x3FFFC00) - (((mantissa >> 9) & 1023) * (coefficient >> 16));
  int32_t exponent_adjust = 0;
  if (!(estimate & 0x02000000)) {
    const uint32_t normalized = estimate & 0x1FFFFFF;
    const uint32_t leading_zeros = uint32_t(std::countl_zero(normalized));
    exponent_adjust += 6 - int32_t(leading_zeros);
    estimate <<= leading_zeros - 6;
  }
  if ((estimate & 5) && (estimate & 2)) estimate += 4;
  return (0x3F800000 + uint32_t(exponent_adjust) * 0x00800000) | ((estimate >> 2) & 0x7FFFFF);
}
inline const uint32_t* VrsqrteTable() {
  static const struct Table {
    alignas(64) uint32_t v[1 << 15];
    Table() {
      for (uint32_t i = 0; i < (1u << 15); ++i) v[i] = VrsqrteTableValue(((126 + (i >> 14)) << 23) | ((i & 0x3FFF) << 9));
    }
  } table;
  return table.v;
}
inline uint32_t VrsqrtefpBits(uint32_t b, const uint32_t* table) {
  if (b - 0x00800000u <= 0x7EFFFFFFu) return table[(b >> 9) & 0x7FFF] - (((b >> 24) - 63) << 23);
  const uint32_t exponent = (b >> 23) & 0xFF;
  if (exponent == 0) return (b >> 31) ? 0xFF800000u : 0x7F800000u;
  if (exponent == 0xFF && (b & 0x7FFFFF)) return b | 0x00400000u;
  if (b == 0x7F800000u) return 0;
  return 0x7FC00000u;
}
}  // namespace detail
inline __m128 Vrsqrtefp(__m128 src) {
  const uint32_t* table = detail::VrsqrteTable();
  alignas(16) uint32_t lanes[4];
  _mm_store_ps(reinterpret_cast<float*>(lanes), src);
  for (uint32_t& lane : lanes) lane = detail::VrsqrtefpBits(lane, table);
  return _mm_load_ps(reinterpret_cast<const float*>(lanes));
}

// vsr: the whole register shifted right by the low three bits of the guest's last byte (the host's low quadword).
inline __m128i Vsr(__m128i a, __m128i b) {
  const __m128i shift = _mm_and_si128(b, _mm_set_epi64x(0, 7));
  return _mm_or_si128(_mm_srl_epi64(a, shift),
                      _mm_sll_epi64(_mm_srli_si128(a, 8), _mm_sub_epi64(_mm_set_epi64x(0, 64), shift)));
}

// vadduws: each unsigned word sum saturated to 2^32 - 1.
__attribute__((target("sse4.1"))) inline __m128i AddsEpu32(__m128i a, __m128i b) {
  return _mm_add_epi32(a, _mm_min_epu32(_mm_xor_si128(a, _mm_cmpeq_epi32(a, a)), b));
}

// vavgsb / vavgsh: each signed (a + b + 1) >> 1.
inline __m128i AvgEpi8(__m128i a, __m128i b) {
  const __m128i bias = _mm_set1_epi8(char(0x80));
  return _mm_xor_si128(bias, _mm_avg_epu8(_mm_xor_si128(bias, a), _mm_xor_si128(bias, b)));
}
inline __m128i AvgEpi16(__m128i a, __m128i b) {
  const __m128i bias = _mm_set1_epi16(short(0x8000));
  return _mm_xor_si128(bias, _mm_avg_epu16(_mm_xor_si128(bias, a), _mm_xor_si128(bias, b)));
}

// vcmpgtuh: each unsigned halfword of a greater than b's, as a mask.
inline __m128i CmpgtEpu16(__m128i a, __m128i b) {
  const __m128i bias = _mm_set1_epi16(short(0x8000));
  return _mm_cmpgt_epi16(_mm_xor_si128(a, bias), _mm_xor_si128(b, bias));
}

// vcmpgtub: each unsigned byte of a greater than b's, as a mask.
inline __m128i CmpgtEpu8(__m128i a, __m128i b) {
  const __m128i bias = _mm_set1_epi8(char(0x80));
  return _mm_cmpgt_epi8(_mm_xor_si128(a, bias), _mm_xor_si128(b, bias));
}

// vexptefp: 2^x as 2^floor(x) * a degree 5 polynomial of the fraction, each step rounded (the reference's estimate).
__attribute__((target("sse4.1"))) inline __m128 Vexptefp(__m128 x) {
  const __m128 n = _mm_round_ps(x, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC);
  const __m128 f = _mm_sub_ps(x, n);
  __m128 p = _mm_set1_ps(1.8775767e-3f);
  p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(8.9893397e-3f));
  p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(5.5826318e-2f));
  p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(2.4015361e-1f));
  p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(6.9315308e-1f));
  p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(1.0f));
  const __m128i exponent = _mm_slli_epi32(_mm_add_epi32(_mm_cvttps_epi32(n), _mm_set1_epi32(127)), 23);
  return _mm_mul_ps(p, _mm_castsi128_ps(exponent));
}

// vlogefp: log2 of each element (the host's log2f).
inline __m128 Vlogefp(__m128 x) {
  alignas(16) float lanes[4];
  _mm_store_ps(lanes, x);
  for (float& lane : lanes) lane = log2f(lane);
  return _mm_load_ps(lanes);
}

}  // namespace any360::xdk::ppc_model
