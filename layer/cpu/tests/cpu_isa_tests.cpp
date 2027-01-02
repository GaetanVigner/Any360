// The CPU translator's instruction tests: each case of isa_cases.txt, translated by tools/ppc_translate.py at build
// time, against the PowerPC ISA's definition of its instructions (Power ISA 2.06, Book I) written here by hand, on
// many register states and the same guest memory. Floating-point cases draw their operands from edge values (zeros,
// infinities, NaNs, denormals, values that round or overflow); the scalar ones' expectations are
// float_reference.h's, in integers. The known differences left between the translation and the ISA are checked by name
// at the end, with the results where it follows the console and ReXGlue does not.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>
#include <utility>

#include <thread>

#include "any360/xdk/ppc_msr.h"
#include "any360/xdk/ppc_status.h"
#include "cpu_hooks.h"
#ifdef ANY360_CPU_TEST_REX
#include "cpu_bridge.h"
#ifdef ANY360_CPU_VOLATILE_MEMORY
constexpr char kContext[] = "on the runtime's PPCContext, volatile memory: ";
#else
constexpr char kContext[] = "on the runtime's PPCContext: ";
#endif
#else
#define ANY360_CPU_TRANSLATED(f) (f)
constexpr char kContext[] = "";
#endif
#include "cpu_indirect.h"
#include "cpu_isa_cases.h"
#include "cpu_test.h"
#include "float_reference.h"

using namespace any360::cpu::test;
namespace ref = any360::cpu::ref;
using any360::xdk::ppc_model::Load16;
using any360::xdk::ppc_model::Load32;
using any360::xdk::ppc_model::Load64;
using any360::xdk::ppc_model::Load8;
using any360::xdk::ppc_model::Store16;
using any360::xdk::ppc_model::Store32;
using any360::xdk::ppc_model::Store64;
using any360::xdk::ppc_model::Store8;
using any360::xdk::ppc_model::VReg;
namespace isa = any360::cpu::translated::isa;

namespace {

using Translated = void (*)(Ctx&, const Memory&);
using Expected = void (*)(Ctx&, const Memory&);

void Compare(Cr& field, int64_t a, int64_t b, uint8_t so) {
  field.lt = a < b, field.gt = a > b, field.eq = a == b, field.so = so;
}
void CompareUnsigned(Cr& field, uint64_t a, uint64_t b, uint8_t so) {
  field.lt = a < b, field.gt = a > b, field.eq = a == b, field.so = so;
}
uint64_t Rotate32(uint32_t value, int n) {
  const uint64_t doubled = uint64_t(value) | (uint64_t(value) << 32);
  return std::rotl(doubled, n);
}
uint64_t Mask(int mb, int me) {
  uint64_t m = 0;
  for (int bit = mb;; bit = (bit + 1) & 63) {
    m |= 1ull << (63 - bit);
    if (bit == me) break;
  }
  return m;
}

void ExpectAddiLi(Ctx& c, const Memory&) {
  c.r3.u64 = c.r4.u64 - 5;
  c.r5.u64 = 123;
}
void ExpectAddisLis(Ctx& c, const Memory&) {
  c.r3.u64 = c.r4.u64 + (uint64_t(0x1234) << 16);
  c.r6.u64 = 0xFFFFFFFFFFFF0000ull;
}
void ExpectLwz(Ctx& c, const Memory& m) {
  c.r3.u64 = Load32(m, uint32_t(c.r4.u64 + 8));
  c.r5.u64 = Load32(m, 0x100);
}
void ExpectStw(Ctx& c, const Memory& m) { Store32(m, uint32_t(c.r4.u64 - 4), uint32_t(c.r3.u64)); }
void ExpectStwu(Ctx& c, const Memory& m) {
  const uint64_t ea = c.r1.u64 - 32;
  Store32(m, uint32_t(ea), uint32_t(c.r1.u64));
  c.r1.u64 = ea;
}
void ExpectLdStd(Ctx& c, const Memory& m) {
  c.r3.u64 = Load64(m, uint32_t(c.r4.u64 + 8));
  Store64(m, uint32_t(c.r4.u64 + 16), c.r5.u64);
}
// frD of a scalar operation on frA, frB, frC in the rounding mode of the states (to nearest).
uint64_t Reference(ref::Op op, bool single, bool negated, uint64_t a, uint64_t b, uint64_t c) {
  return ref::Scalar(op, single, negated, a, b, c, ref::Rounding::kNearest).bits;
}
void ExpectLfsFmulsStfs(Ctx& c, const Memory& m) {
  c.fpscr.disableFlushMode();
  const float a = std::bit_cast<float>(Load32(m, uint32_t(c.r4.u64 + 4)));
  const float b = std::bit_cast<float>(Load32(m, uint32_t(c.r4.u64 + 12)));
  c.f1.f64 = a;
  c.f2.f64 = b;
  c.f3.u64 = Reference(ref::Op::kMultiply, true, false, c.f1.u64, 0, c.f2.u64);
  Store32(m, uint32_t(c.r4.u64 + 8), uint32_t(ref::StoreSingle(c.f3.u64).bits));
}
void ExpectCompare(Ctx& c, const Memory&) {
  const uint8_t so = c.xer.so;
  Compare(c.cr6, int32_t(c.r3.u64), -1, so);
  CompareUnsigned(c.cr7, uint32_t(c.r4.u64), 10, so);
  Compare(c.cr1, int32_t(c.r3.u64), int32_t(c.r4.u64), so);
  CompareUnsigned(c.cr2, uint32_t(c.r3.u64), uint32_t(c.r4.u64), so);
  Compare(c.cr3, int64_t(c.r3.u64), 5, so);
  CompareUnsigned(c.cr4, c.r3.u64, c.r4.u64, so);
  CompareUnsigned(c.cr5, c.r3.u64, 7, so);
  Compare(c.cr0, int64_t(c.r3.u64), int64_t(c.r4.u64), so);
}
void ExpectRlwinm(Ctx& c, const Memory&) {
  const uint32_t x = uint32_t(c.r4.u64);
  c.r3.u64 = Rotate32(x, 5) & Mask(10 + 32, 20 + 32);
  c.r5.u64 = Rotate32(x, 0) & Mask(24 + 32, 31 + 32);
  c.r6.u64 = Rotate32(x, 16) & Mask(20 + 32, 10 + 32);
  Compare(c.cr0, int32_t(c.r6.u64), 0, c.xer.so);
  c.r7.u64 = Rotate32(x, 9) & Mask(0 + 32, 31 + 32);
}
void ExpectOrMr(Ctx& c, const Memory&) {
  const uint64_t r4 = c.r4.u64, r5 = c.r5.u64;
  c.r3.u64 = r4 | r5;
  c.r6.u64 = r4;
  c.r7.u64 = r4 | r5;
  Compare(c.cr0, int32_t(c.r7.u64), 0, c.xer.so);
}
void ExpectAdd(Ctx& c, const Memory&) {
  c.r3.u64 = c.r4.u64 + c.r5.u64;
  c.r6.u64 = c.r4.u64 + c.r5.u64;
  Compare(c.cr0, int32_t(c.r6.u64), 0, c.xer.so);
}
void ExpectSpr(Ctx& c, const Memory&) {
  c.r3.u64 = c.lr;
  c.ctr.u64 = c.r4.u64;
  c.r5.u64 = c.ctr.u64;
  c.lr = c.r6.u64;
}
void ExpectBranch(Ctx& c, const Memory&) {
  Compare(c.cr6, int32_t(c.r4.u64), 0, c.xer.so);
  if (c.cr6.eq) {
    c.r3.u64 = 2;
    c.r5.u64 = 7;
  } else {
    c.r3.u64 = 1;
  }
}
void ExpectCountedLoop(Ctx& c, const Memory&) {
  c.r3.u64 = 3 * c.r4.u64;
  c.ctr.u64 = 0;
}
bool Lt(const Cr& f) { return f.lt; }
bool Gt(const Cr& f) { return f.gt; }
bool Eq(const Cr& f) { return f.eq; }
bool So(const Cr& f) { return f.so; }
void ExpectConditions(Ctx& c, const Memory&) {
  Compare(c.cr6, int32_t(c.r3.u64), int32_t(c.r4.u64), c.xer.so);
  const bool taken[8] = {Lt(c.cr6), Gt(c.cr6), Eq(c.cr6), So(c.cr6), !Lt(c.cr6), !Gt(c.cr6), !Eq(c.cr6), !So(c.cr6)};
  for (int k = 0; k < 8; ++k) {
    if (!taken[k]) c.r5.u64 += 1u << k;
  }
}
template <bool (*Bit)(const Cr&), bool kSense>
void ExpectConditionalReturn(Ctx& c, const Memory&) {
  Compare(c.cr6, int32_t(c.r3.u64), int32_t(c.r4.u64), c.xer.so);
  if (Bit(c.cr6) != kSense) c.r5.u64 = 9;
}
template <bool kBranchIfZero, bool (*Bit)(const Cr&), bool kSense>
void ExpectCountAndCondition(Ctx& c, const Memory&) {
  c.ctr.u64 = c.r4.u64 - 1;
  Compare(c.cr6, int32_t(c.r3.u64), int32_t(c.r5.u64), c.xer.so);
  const bool count = (uint32_t(c.ctr.u64) == 0) == kBranchIfZero;
  if (!(count && Bit(c.cr6) == kSense)) c.r6.u64 = 1;
}
void ExpectBdzlr(Ctx& c, const Memory&) {
  c.ctr.u64 = c.r4.u64 - 1;
  if (uint32_t(c.ctr.u64) != 0) c.r6.u64 = 1;
}
void ExpectBdnzlr(Ctx& c, const Memory&) {
  c.ctr.u64 = c.r4.u64 - 1;
  if (uint32_t(c.ctr.u64) == 0) c.r6.u64 = 1;
}
void ExpectMtocrf(Ctx& c, const Memory&) {
  const uint32_t high = uint32_t(c.r4.u64) >> 28, low = uint32_t(c.r5.u64) & 0xF;
  c.cr0.lt = high >> 3 & 1, c.cr0.gt = high >> 2 & 1, c.cr0.eq = high >> 1 & 1, c.cr0.so = high & 1;
  c.cr7.lt = low >> 3 & 1, c.cr7.gt = low >> 2 & 1, c.cr7.eq = low >> 1 & 1, c.cr7.so = low & 1;
}
void ExpectBlSelf(Ctx& c, const Memory&) {
  if (uint32_t(c.r4.u64) != 0) c.lr = 0x10014;
  c.r3.u64 += c.r4.u64;
  c.r4.u64 = 0;
  CompareUnsigned(c.cr0, 0, 0, c.xer.so);
}
void ExpectBeqlr(Ctx& c, const Memory&) {
  CompareUnsigned(c.cr0, uint32_t(c.r4.u64), 0, c.xer.so);
  if (!c.cr0.eq) c.r3.u64 = 9;
}

uint32_t Ea(uint64_t base, int32_t offset) { return uint32_t(base + uint64_t(int64_t(offset))); }
uint64_t Carry32(uint64_t a, uint64_t b, uint64_t c = 0) {
  return (uint64_t(uint32_t(a)) + uint64_t(uint32_t(b)) + c) >> 32;
}
double Single(double x) { return double(float(x)); }

void ExpectLbzLhzStbSth(Ctx& c, const Memory& m) {
  c.r3.u64 = Load8(m, Ea(c.r4.u64, 1));
  c.r5.u64 = Load16(m, Ea(c.r4.u64, 2));
  Store8(m, Ea(c.r4.u64, 7), uint8_t(c.r3.u64));
  Store16(m, Ea(c.r4.u64, 10), uint16_t(c.r5.u64));
}
void ExpectIndexed(Ctx& c, const Memory& m) {
  c.r6.u64 = 12;
  c.r3.u64 = Load32(m, Ea(c.r4.u64, 12));
  c.r5.u64 = Load8(m, Ea(c.r4.u64, 12));
  c.r7.u64 = Load16(m, Ea(c.r4.u64, 12));
  c.r8.u64 = 20;
  Store32(m, Ea(c.r4.u64, 20), uint32_t(c.r5.u64));
  Store8(m, Ea(c.r4.u64, 20), uint8_t(c.r3.u64));
  Store16(m, Ea(c.r4.u64, 20), uint16_t(c.r7.u64));
  c.r9.u64 = Load32(m, uint32_t(c.r4.u64));
}
void ExpectLfd(Ctx& c, const Memory& m) {
  c.fpscr.disableFlushMode();
  c.f1.u64 = Load64(m, Ea(c.r4.u64, 8));
  Store64(m, Ea(c.r4.u64, 16), c.f1.u64);
}
void ExpectStfd(Ctx& c, const Memory& m) {
  c.fpscr.disableFlushMode();
  Store64(m, Ea(c.r4.u64, 24), c.f2.u64);
}
void ExpectLfsx(Ctx& c, const Memory& m) {
  c.r6.u64 = 24;
  c.fpscr.disableFlushMode();
  c.f2.f64 = double(std::bit_cast<float>(Load32(m, Ea(c.r4.u64, 24))));
}
void ExpectStfsx(Ctx& c, const Memory& m) {
  c.r7.u64 = 32;
  c.fpscr.disableFlushMode();
  Store32(m, Ea(c.r4.u64, 32), uint32_t(ref::StoreSingle(c.f2.u64).bits));
}
void ExpectStfs(Ctx& c, const Memory& m) {
  c.fpscr.disableFlushMode();
  Store32(m, Ea(c.r4.u64, 40), uint32_t(ref::StoreSingle(c.f1.u64).bits));
}
void ExpectFmr(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f3.u64 = c.f1.u64;
}
void ExpectFneg(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f4.u64 = c.f1.u64 ^ (1ull << 63);
}
void ExpectFabs(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f5.u64 = c.f1.u64 & ~(1ull << 63);
}
void ExpectFrsp(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f6.f64 = Single(c.f1.f64);
}
void FloatCompare(Cr& field, double a, double b) {
  const bool unordered = std::isnan(a) || std::isnan(b);
  field.lt = !unordered && a < b, field.gt = !unordered && a > b, field.eq = !unordered && a == b;
  field.so = unordered;
}
void ExpectFcmpu(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  FloatCompare(c.cr6, c.f1.f64, c.f2.f64);
  FloatCompare(c.cr0, c.f2.f64, c.f1.f64);
}
template <char kOp, bool kSingle>
void ExpectArithmetic(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  const ref::Op op = kOp == '+' ? ref::Op::kAdd : kOp == '-' ? ref::Op::kSubtract : kOp == '*' ? ref::Op::kMultiply
                                                                                                 : ref::Op::kDivide;
  c.f3.u64 = Reference(op, kSingle, false, c.f1.u64, c.f2.u64, c.f2.u64);
}
template <int kForm, bool kSingle>
void ExpectFused(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  const ref::Op op = kForm == 0 || kForm == 3 ? ref::Op::kMultiplyAdd : ref::Op::kMultiplySubtract;
  c.f4.u64 = Reference(op, kSingle, kForm >= 2, c.f1.u64, c.f3.u64, c.f2.u64);
}
void ExpectLogicalImmediate(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64;
  c.r3.u64 = x | 0x8001;
  c.r5.u64 = x | 0x80010000;
  c.r6.u64 = x ^ 0xFFFF;
  c.r7.u64 = x & 0xF0F0;
  Compare(c.cr0, int32_t(c.r7.u64), 0, c.xer.so);
}
void ExpectLogical(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64, y = c.r5.u64;
  c.r3.u64 = x & y;
  c.r6.u64 = x & ~y;
  c.r7.u64 = x ^ y;
  c.r8.u64 = ~(x | y);
  c.r9.u64 = ~x;
  c.r10.u64 = x & y;
  Compare(c.cr0, int32_t(c.r10.u64), 0, c.xer.so);
}
void ExpectIntegerArithmetic(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64, y = c.r5.u64;
  c.r3.u64 = y - x;
  c.r6.u64 = x - y;
  Compare(c.cr0, int32_t(c.r6.u64), 0, c.xer.so);
  c.r7.u64 = 0 - x;
  c.r8.u64 = uint64_t(int64_t(int8_t(x)));
  c.r9.u64 = uint64_t(int64_t(int16_t(x)));
  c.r10.u64 = uint64_t(int64_t(int32_t(x)));
  c.r11.u64 = uint64_t(int64_t(int8_t(x)));
  Compare(c.cr0, int32_t(c.r11.u64), 0, c.xer.so);
}
uint64_t ShiftWord(uint32_t value, uint64_t amount, bool left) {
  const uint32_t n = uint32_t(amount & 0x3F);
  if (n >= 32) return 0;
  return left ? uint64_t(uint32_t(value << n)) : uint64_t(value >> n);
}
void ShiftRightAlgebraic(Ctx& c, any360::xdk::ppc_model::Reg& target, uint32_t value, int n) {
  const int32_t s = int32_t(value);
  const uint32_t lost = n ? value & ((1u << n) - 1) : 0;
  c.xer.ca = s < 0 && lost != 0;
  target.u64 = uint64_t(int64_t(s >> n));
}
void ExpectShifts(Ctx& c, const Memory&) {
  const uint32_t x = uint32_t(c.r4.u64), y = uint32_t(c.r5.u64);
  c.r3.u64 = ShiftWord(y, c.r4.u64, true);
  c.r6.u64 = ShiftWord(y, c.r4.u64, false);
  ShiftRightAlgebraic(c, c.r7, x, 5);
  ShiftRightAlgebraic(c, c.r8, x, 0);
  ShiftRightAlgebraic(c, c.r9, x, 31);
  Compare(c.cr0, int32_t(c.r9.u64), 0, c.xer.so);
  c.r10.u64 = x == 0 ? 32 : uint64_t(std::countl_zero(x));
}
void ExpectRlwimi(Ctx& c, const Memory&) {
  const uint32_t x = uint32_t(c.r4.u64);
  uint64_t m = Mask(10 + 32, 20 + 32);
  c.r3.u64 = (Rotate32(x, 5) & m) | (c.r3.u64 & ~m);
  m = Mask(20 + 32, 10 + 32);
  c.r5.u64 = (Rotate32(x, 16) & m) | (c.r5.u64 & ~m);
  m = Mask(32, 63);
  c.r6.u64 = (Rotate32(x, 0) & m) | (c.r6.u64 & ~m);
  Compare(c.cr0, int32_t(c.r6.u64), 0, c.xer.so);
}
void ExpectMultiplyCarry(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64;
  c.r3.u64 = x * uint64_t(-7ll);
  c.r5.u64 = uint64_t(int64_t(int32_t(x)) * int64_t(int32_t(c.r6.u64)));
  c.xer.ca = Carry32(x, uint64_t(-1ll));
  c.r7.u64 = x - 1;
  c.xer.ca = Carry32(x, 5);
  c.r8.u64 = x + 5;
  Compare(c.cr0, int32_t(c.r8.u64), 0, c.xer.so);
  c.xer.ca = Carry32(~x, uint64_t(-3ll), 1);
  c.r9.u64 = uint64_t(-3ll) - x;
  c.xer.ca = Carry32(~x, 100, 1);
  c.r10.u64 = 100 - x;
  const uint64_t ca = c.xer.ca;
  c.xer.ca = Carry32(x, ca);
  c.r11.u64 = x + ca;
}
void ExpectAddze(Ctx& c, const Memory&) {
  uint64_t ca = c.xer.ca;
  c.r3.u64 = c.r4.u64 + ca;
  c.xer.ca = Carry32(c.r4.u64, ca);
  ca = c.xer.ca;
  const uint64_t y = c.r5.u64;
  c.r5.u64 = y + ca;
  c.xer.ca = Carry32(y, ca);
}
void ExpectRotate64(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64;
  c.r3.u64 = std::rotl(x, 32) & Mask(32, 63);
  c.r5.u64 = x & Mask(32, 63);
  c.r6.u64 = std::rotl(x, 1);
  c.r7.u64 = std::rotl(x, 61);
  c.r8.u64 = std::rotl(x, 8) & Mask(0, 55);
  c.r9.u64 = (std::rotl(x, 32) & Mask(0, 31)) | (c.r9.u64 & ~Mask(0, 31));
  c.r10.u64 = std::rotl(x, 4) & Mask(60, 63);
  Compare(c.cr0, int32_t(c.r10.u64), 0, c.xer.so);
}
void ExpectNoEffect(Ctx& c, const Memory&) { c.r3.u64 = 1; }
void ExpectBctrl(Ctx& c, const Memory& m) {
  c.ctr.u64 = c.r4.u64;
  c.lr = 0x10008;
  IndirectCall(c, m, uint32_t(c.ctr.u64));
  c.r3.u64 += 1;
}
void ExpectBctrWords(Ctx& c, const Memory& m) {
  CompareUnsigned(c.cr6, uint32_t(c.r4.u64), 3, c.xer.so);
  if (c.cr6.gt) {
    c.r3.u64 = ~0ull;
    return;
  }
  c.r12.u64 = 0x20000;
  c.r0.u64 = uint32_t(c.r4.u64) << 2;
  c.r0.u64 = Load32(m, 0x20000 + uint32_t(c.r0.u64));
  c.ctr.u64 = c.r0.u64;
  c.r3.u64 = 10 + (uint32_t(c.ctr.u64) - 0x10020) / 8;
}
void ExpectBctrBytes(Ctx& c, const Memory& m) {
  CompareUnsigned(c.cr6, uint32_t(c.r4.u64), 2, c.xer.so);
  if (c.cr6.gt) {
    c.r3.u64 = ~0ull;
    return;
  }
  c.r0.u64 = uint32_t(Load8(m, 0x20010 + uint32_t(c.r4.u64))) << 2;
  c.r12.u64 = 0x10030 + c.r0.u64;
  c.ctr.u64 = c.r12.u64;
  c.r3.u64 = 20 + (uint32_t(c.ctr.u64) - 0x10030) / 8;
}
void ExpectBctrTail(Ctx& c, const Memory& m) {
  c.ctr.u64 = c.r4.u64;
  IndirectCall(c, m, uint32_t(c.ctr.u64));
}
void ExpectBnectr(Ctx& c, const Memory& m) {
  Compare(c.cr0, int32_t(c.r4.u64), 0, c.xer.so);
  c.ctr.u64 = c.r5.u64;
  if (!c.cr0.eq) {
    IndirectCall(c, m, uint32_t(c.ctr.u64));
    return;
  }
  c.r3.u64 = 1;
}
void ExpectBlrl(Ctx& c, const Memory& m) {
  const uint32_t target = uint32_t(c.r4.u64);
  c.lr = 0x10008;
  IndirectCall(c, m, target);
  c.r3.u64 += 1;
}

// The cases' data lines (jump tables) in a guest space.
void WriteCaseData(const Memory& m) {
  for (const isa::CaseData& d : isa::kCaseData) {
    for (uint32_t i = 0; i < d.count; ++i) Store32(m, d.address + 4 * i, d.words[i]);
  }
}

void SetMsr(Ctx& c, uint64_t source) { c.msr = (uint32_t(source) & 0x8020u) | (c.msr & ~0x8020u); }
// mfmsr reads the thread's own EE, without the global lock; mtmsrd r13,1 clears it whatever r13 holds.
uint64_t ReadMsr(const Ctx& c) { return c.msr & 0x8000u; }
void Disable(Ctx& c) { SetMsr(c, c.r13.u64 & ~uint64_t(0x8000)); }
void ExpectMsr(Ctx& c, const Memory&) {
  c.r3.u64 = ReadMsr(c);
  Disable(c);
  EnterGlobalLock();
  c.r5.u64 = ReadMsr(c);
  SetMsr(c, c.r3.u64);
  LeaveGlobalLock();
  c.r6.u64 = ReadMsr(c);
}
void ExpectMsrNested(Ctx& c, const Memory&) {
  c.r3.u64 = ReadMsr(c);
  Disable(c);
  EnterGlobalLock();
  c.r5.u64 = ReadMsr(c);
  Disable(c);
  EnterGlobalLock();
  c.r6.u64 = ReadMsr(c);
  SetMsr(c, c.r5.u64);
  LeaveGlobalLock();
  c.r7.u64 = ReadMsr(c);
  SetMsr(c, c.r3.u64);
  LeaveGlobalLock();
  c.r8.u64 = ReadMsr(c);
}
void ExpectMsrDisable(Ctx& c, const Memory&) {
  Disable(c);
  EnterGlobalLock();
}
void ExpectMsrRead(Ctx& c, const Memory&) { c.r3.u64 = ReadMsr(c); }
void ExpectMtmsrdMask(Ctx& c, const Memory&) {
  SetMsr(c, c.r4.u64);
  LeaveGlobalLock();
}
void ExpectTimebase(Ctx& c, const Memory&) {
  c.r3.u64 = QueryTimebase();
  c.r5.u64 = QueryTimebase() >> 32;
}

// The trap conditions of the TO field: a < b, a > b, a == b signed, a < b, a > b unsigned.
bool TrapHolds(int to, int64_t a, int64_t b, uint64_t ua, uint64_t ub) {
  return ((to & 16) && a < b) || ((to & 8) && a > b) || ((to & 4) && a == b) || ((to & 2) && ua < ub) ||
         ((to & 1) && ua > ub);
}
void TrapWord(Ctx& c, const Memory& m, int to, uint64_t a, uint64_t b) {
  if (TrapHolds(to, int32_t(uint32_t(a)), int32_t(uint32_t(b)), uint32_t(a), uint32_t(b))) Trap(c, m, 0);
}
void TrapDouble(Ctx& c, const Memory& m, int to, uint64_t a, uint64_t b) {
  if (TrapHolds(to, int64_t(a), int64_t(b), a, b)) Trap(c, m, 0);
}
void ExpectTrapImmediate(Ctx& c, const Memory& m) {
  TrapWord(c, m, 6, c.r4.u64, 0);
  TrapWord(c, m, 5, c.r4.u64, ~0ull);
  TrapDouble(c, m, 6, c.r4.u64, 0);
  TrapDouble(c, m, 5, c.r4.u64, ~0ull);
  c.r6.u64 = 1ull << 32;
  TrapWord(c, m, 6, c.r6.u64, 0);
  TrapDouble(c, m, 6, c.r6.u64, 0);
  TrapWord(c, m, 5, c.r6.u64, ~0ull);
  TrapDouble(c, m, 5, c.r6.u64, ~0ull);
}
void ExpectTrapOther(Ctx& c, const Memory& m) {
  Trap(c, m, 22);
  Trap(c, m, 20);
  Trap(c, m, 0);
  TrapWord(c, m, 24, c.r4.u64, 5);
  TrapDouble(c, m, 8, c.r4.u64, 5);
  TrapDouble(c, m, 3, c.r4.u64, uint64_t(-2));
}
void ExpectTrapRegister(Ctx& c, const Memory& m) {
  TrapWord(c, m, 4, c.r4.u64, c.r5.u64);
  TrapWord(c, m, 16, c.r4.u64, c.r5.u64);
  TrapWord(c, m, 3, c.r4.u64, c.r5.u64);
  TrapDouble(c, m, 16, c.r4.u64, c.r5.u64);
  TrapDouble(c, m, 9, c.r4.u64, c.r5.u64);
  Trap(c, m, 0);
  TrapWord(c, m, 4, c.r3.u64, c.r5.u64);
}
void ExpectImports(Ctx& c, const Memory& m) {
  c.lr = 0x10004;
  ImportCall(c, m, "xboxkrnl", 304);
  c.r3.u64 += 1;
  Compare(c.cr0, int32_t(c.r3.u32), 0, c.xer.so);
  ImportCall(c, m, c.cr0.eq ? "xam" : "xboxkrnl", c.cr0.eq ? 65 : 179);
}

// The conditional branch forms, interpreted from the words of their case as the PEM describes bc, bclr and bcctr
// (chapter 8, BO Operand Encodings): LR takes the next address whenever LK is set, taken or not, as the PEM's text
// says; its pseudo-code differs for a branch not taken (isa_differences.json, "unknown").
bool CrBit(Ctx& c, uint32_t bi) {
  Cr* fields[8] = {&c.cr0, &c.cr1, &c.cr2, &c.cr3, &c.cr4, &c.cr5, &c.cr6, &c.cr7};
  Cr& f = *fields[bi >> 2];
  const uint32_t bits[4] = {f.lt, f.gt, f.eq, f.so};
  return bits[bi & 3] != 0;
}
bool BranchImport(Ctx& c, const Memory& m, uint32_t target) {
  switch (target) {
    case 0x100: ImportCall(c, m, "xboxkrnl", 10); break;
    case 0x200: ImportCall(c, m, "xam", 11); break;
    case 0x10100: ImportCall(c, m, "xboxkrnl", 304); break;
    case 0x10180: ImportCall(c, m, "xboxkrnl", 179); break;
    case 0x10200: ImportCall(c, m, "xam", 65); break;
    default: return false;
  }
  return true;
}
template <size_t N>
void RunBranches(Ctx& c, const Memory& m, const uint32_t (&words)[N]) {
  for (size_t at = 0; at < N;) {
    const uint32_t w = words[at], op = w >> 26, d = (w >> 21) & 31, a = (w >> 16) & 31;
    const uint32_t cia = 0x10000 + 4 * uint32_t(at);
    const bool link = w & 1, absolute = w & 2;
    ++at;
    if (op == 14) {
      c.Gpr(d).u64 = (a ? c.Gpr(a).u64 : 0) + uint64_t(int64_t(int16_t(w)));
      continue;
    }
    if (op == 24 || op == 25) {
      c.Gpr(a).u64 = c.Gpr(d).u64 | (uint64_t(w & 0xFFFF) << (op == 25 ? 16 : 0));
      continue;
    }
    if (op == 36) {
      Store32(m, uint32_t(c.Gpr(a).u64 + uint64_t(int64_t(int16_t(w)))), uint32_t(c.Gpr(d).u64));
      continue;
    }
    if (w == 0x7C8903A6) {
      c.ctr.u64 = c.r4.u64;
      continue;
    }
    if ((w & 0xFC1FFFFF) == 0x7C0802A6) {
      c.Gpr(d).u64 = c.lr;
      continue;
    }
    const uint32_t xo = (w >> 1) & 0x3FF;
    const bool to_lr = op == 19 && xo == 16, to_ctr = op == 19 && xo == 528;
    bool taken = true;
    if (op == 16 || to_lr || to_ctr) {
      if (!(d & 4) && !to_ctr) --c.ctr.u64;
      const bool ctr_ok = to_ctr || (d & 4) || ((uint32_t(c.ctr.u64) != 0) != bool(d & 2));
      taken = ctr_ok && ((d & 16) || CrBit(c, a) == bool(d & 8));
    }
    uint32_t target = 0;
    if (op == 16) target = (absolute ? 0 : cia) + uint32_t(int32_t(int16_t(w & 0xFFFC)));
    if (op == 18) target = (absolute ? 0 : cia) + uint32_t(int32_t((w & 0x03FFFFFC) << 6) >> 6);
    if (to_lr) target = uint32_t(c.lr);
    if (link) c.lr = cia + 4;
    if (!taken) continue;
    if (op == 19) {
      if (to_lr && !link) return;
      IndirectCall(c, m, to_ctr ? uint32_t(c.ctr.u64) : target);
      if (!link) return;
    } else if (BranchImport(c, m, target)) {  // an import's address wins over the case's own words
      if (!link) return;
    } else if (target > cia && target <= 0x10000 + 4 * uint32_t(N)) {
      at = (target - 0x10000) / 4;
    } else {
      std::printf("FAILED branch interpreter: no target at %08X\n", target), ++g_failures;
      return;
    }
  }
}
constexpr uint32_t k_branch_bc[] = {
    0x7C8903A6, 0x42180008, 0x60A50001, 0x41580008, 0x60A50002, 0x43520008, 0x60A50004, 0x435C0008, 0x60A50008,
    0x40CC0008, 0x60A50010, 0x41DE0008, 0x60A50020, 0x41D00008, 0x60A50040, 0x43450008, 0x60A50080, 0x43070008,
    0x60A50100, 0x434F0008, 0x60A50200, 0x40030008, 0x60A50400, 0x40280008, 0x60A50800, 0x404D0008, 0x60A51000,
    0x40720008, 0x60A52000, 0x40970008, 0x60A54000, 0x40BC0008, 0x60A58000, 0x40C10008, 0x64A50001, 0x40E60008,
    0x64A50002, 0x410B0008, 0x64A50004, 0x41300008, 0x64A50008, 0x41550008, 0x64A50010, 0x417A0008, 0x64A50020,
    0x419F0008, 0x64A50040, 0x41A40008, 0x64A50080, 0x41C90008, 0x64A50100, 0x41EE0008, 0x64A50200, 0x42130008,
    0x64A50400, 0x42380008, 0x64A50800, 0x425D0008, 0x64A51000, 0x42620008, 0x64A52000, 0x42870008, 0x64A54000,
    0x42AC0008, 0x64A58000, 0x42D10008, 0x60C60001, 0x42F60008, 0x60C60002, 0x431B0008, 0x60C60004, 0x43200008,
    0x60C60008, 0x43450008, 0x60C60010, 0x436A0008, 0x60C60020, 0x438F0008, 0x60C60040, 0x43B40008, 0x60C60080,
    0x43D90008, 0x60C60100, 0x43FE0008, 0x60C60200, 0x4E800020};
constexpr uint32_t k_branch_bcl[] = {
    0x7C8903A6, 0x421800FD, 0x7CE802A6, 0x90E1FFFC, 0x40180171, 0x7CE802A6, 0x90E1FFF8, 0x420001E5, 0x7CE802A6,
    0x90E1FFF4, 0x411800D9, 0x7CE802A6, 0x90E1FFF0, 0x4058014D, 0x7CE802A6, 0x90E1FFEC, 0x424001C1, 0x7CE802A6,
    0x90E1FFE8, 0x415800B5, 0x7CE802A6, 0x90E1FFE4, 0x419A0129, 0x7CE802A6, 0x90E1FFE0, 0x4098019D, 0x7CE802A6,
    0x90E1FFDC, 0x41990091, 0x7CE802A6, 0x90E1FFD8, 0x40990105, 0x7CE802A6, 0x90E1FFD4, 0x41980179, 0x7CE802A6,
    0x90E1FFD0, 0x409A006D, 0x7CE802A6, 0x90E1FFCC, 0x409B00E1, 0x7CE802A6, 0x90E1FFC8, 0x419B0155, 0x7CE802A6,
    0x90E1FFC4, 0x43520049, 0x7CE802A6, 0x90E1FFC0, 0x435C00BD, 0x7CE802A6, 0x90E1FFBC, 0x40CC0131, 0x7CE802A6,
    0x90E1FFB8, 0x41DE0025, 0x7CE802A6, 0x90E1FFB4, 0x41D00099, 0x7CE802A6, 0x90E1FFB0, 0x4345010D, 0x7CE802A6,
    0x90E1FFAC, 0x43070001, 0x7CE802A6, 0x90E1FFA8, 0x434F0075, 0x7CE802A6, 0x90E1FFA4, 0x4E800020};
constexpr uint32_t k_branch_bcla[] = {
    0x7C8903A6, 0x42180103, 0x7CE802A6, 0x90E1FFFC, 0x40180203, 0x7CE802A6, 0x90E1FFF8, 0x42000103, 0x7CE802A6,
    0x90E1FFF4, 0x41180203, 0x7CE802A6, 0x90E1FFF0, 0x40580103, 0x7CE802A6, 0x90E1FFEC, 0x42400203, 0x7CE802A6,
    0x90E1FFE8, 0x41580103, 0x7CE802A6, 0x90E1FFE4, 0x419A0203, 0x7CE802A6, 0x90E1FFE0, 0x40980103, 0x7CE802A6,
    0x90E1FFDC, 0x41990203, 0x7CE802A6, 0x90E1FFD8, 0x40990103, 0x7CE802A6, 0x90E1FFD4, 0x41980203, 0x7CE802A6,
    0x90E1FFD0, 0x409A0103, 0x7CE802A6, 0x90E1FFCC, 0x409B0203, 0x7CE802A6, 0x90E1FFC8, 0x419B0103, 0x7CE802A6,
    0x90E1FFC4, 0x43520203, 0x7CE802A6, 0x90E1FFC0, 0x435C0103, 0x7CE802A6, 0x90E1FFBC, 0x40CC0203, 0x7CE802A6,
    0x90E1FFB8, 0x41DE0103, 0x7CE802A6, 0x90E1FFB4, 0x41D00203, 0x7CE802A6, 0x90E1FFB0, 0x43450103, 0x7CE802A6,
    0x90E1FFAC, 0x43070203, 0x7CE802A6, 0x90E1FFA8, 0x434F0103, 0x7CE802A6, 0x90E1FFA4, 0x4E800020};
constexpr uint32_t k_branch_bclrl[] = {
    0x7C8903A6, 0x4E180021, 0x7CE802A6, 0x90E1FFFC, 0x4C180021, 0x7CE802A6, 0x90E1FFF8, 0x4E000021, 0x7CE802A6,
    0x90E1FFF4, 0x4D180021, 0x7CE802A6, 0x90E1FFF0, 0x4C580021, 0x7CE802A6, 0x90E1FFEC, 0x4E400021, 0x7CE802A6,
    0x90E1FFE8, 0x4D580021, 0x7CE802A6, 0x90E1FFE4, 0x4D9A0021, 0x7CE802A6, 0x90E1FFE0, 0x4C980021, 0x7CE802A6,
    0x90E1FFDC, 0x4D990021, 0x7CE802A6, 0x90E1FFD8, 0x4C990021, 0x7CE802A6, 0x90E1FFD4, 0x4D980021, 0x7CE802A6,
    0x90E1FFD0, 0x4C9A0021, 0x7CE802A6, 0x90E1FFCC, 0x4C9B0021, 0x7CE802A6, 0x90E1FFC8, 0x4D9B0021, 0x7CE802A6,
    0x90E1FFC4, 0x4F720021, 0x7CE802A6, 0x90E1FFC0, 0x4F7C0021, 0x7CE802A6, 0x90E1FFBC, 0x4DE10021, 0x7CE802A6,
    0x90E1FFB8, 0x4DF90021, 0x7CE802A6, 0x90E1FFB4, 0x4CEC0021, 0x7CE802A6, 0x90E1FFB0, 0x4DFE0021, 0x7CE802A6,
    0x90E1FFAC, 0x4E710021, 0x7CE802A6, 0x90E1FFA8, 0x4DF00021, 0x7CE802A6, 0x90E1FFA4, 0x4E800020};
constexpr uint32_t k_branch_bcctrl[] = {
    0x7C8903A6, 0x4E980421, 0x7CE802A6, 0x90E1FFFC, 0x4D9A0421, 0x7CE802A6, 0x90E1FFF8, 0x4C980421, 0x7CE802A6,
    0x90E1FFF4, 0x4D990421, 0x7CE802A6, 0x90E1FFF0, 0x4C990421, 0x7CE802A6, 0x90E1FFEC, 0x4D980421, 0x7CE802A6,
    0x90E1FFE8, 0x4C9A0421, 0x7CE802A6, 0x90E1FFE4, 0x4C9B0421, 0x7CE802A6, 0x90E1FFE0, 0x4D9B0421, 0x7CE802A6,
    0x90E1FFDC, 0x4DC10421, 0x7CE802A6, 0x90E1FFD8, 0x4E970421, 0x7CE802A6, 0x90E1FFD4, 0x4DD90421, 0x7CE802A6,
    0x90E1FFD0, 0x4CCC0421, 0x7CE802A6, 0x90E1FFCC, 0x4E870421, 0x7CE802A6, 0x90E1FFC8, 0x4DDE0421, 0x7CE802A6,
    0x90E1FFC4, 0x4DD00421, 0x7CE802A6, 0x90E1FFC0, 0x4C9D0421, 0x7CE802A6, 0x90E1FFBC, 0x4E800020};
constexpr uint32_t k_branch_bclr_0[] = {
    0x7C8903A6, 0x4E180020, 0x60A50001, 0x4C180020, 0x60A50002, 0x4D180020, 0x60A50004, 0x4C580020, 0x60A50008,
    0x4D580020, 0x60A50010, 0x4F720020, 0x60A50020, 0x4E800020};
constexpr uint32_t k_branch_bclr_1[] = {
    0x7C8903A6, 0x4F7C0020, 0x60A50001, 0x4DE10020, 0x60A50002, 0x4DF90020, 0x60A50004, 0x4CEC0020, 0x60A50008,
    0x4DFE0020, 0x60A50010, 0x4E710020, 0x60A50020, 0x4E800020};
constexpr uint32_t k_branch_bclr_2[] = {
    0x7C8903A6, 0x4DF00020, 0x60A50001, 0x4E800020};
constexpr uint32_t k_branch_bcctr_0[] = {
    0x7C8903A6, 0x4D9A0420, 0x60A50001, 0x4C980420, 0x60A50002, 0x4D990420, 0x60A50004, 0x4C990420, 0x60A50008,
    0x4D980420, 0x60A50010, 0x4C9B0420, 0x60A50020, 0x4E980420, 0x60A50040, 0x4E800020};
constexpr uint32_t k_branch_bcctr_1[] = {
    0x7C8903A6, 0x4D9B0420, 0x60A50001, 0x4DC10420, 0x60A50002, 0x4DD90420, 0x60A50004, 0x4CCC0420, 0x60A50008,
    0x4DDE0420, 0x60A50010, 0x4DD00420, 0x60A50020, 0x4E970420, 0x60A50040, 0x4E800020};
constexpr uint32_t k_branch_bcctr_2[] = {
    0x7C8903A6, 0x4C9D0420, 0x60A50001, 0x4E870420, 0x60A50002, 0x4E800020};
constexpr uint32_t k_branch_bca_0[] = {
    0x7C8903A6, 0x42180102, 0x60A50001, 0x42000202, 0x60A50002, 0x40180102, 0x60A50004, 0x41180202, 0x60A50008,
    0x42400102, 0x60A50010, 0x40580202, 0x60A50020, 0x4E800020};
constexpr uint32_t k_branch_bca_1[] = {
    0x7C8903A6, 0x41580202, 0x60A50001, 0x419A0102, 0x60A50002, 0x40980202, 0x60A50004, 0x41990102, 0x60A50008,
    0x40990202, 0x60A50010, 0x41980102, 0x60A50020, 0x4E800020};
constexpr uint32_t k_branch_bca_2[] = {
    0x7C8903A6, 0x409A0102, 0x60A50001, 0x409B0202, 0x60A50002, 0x419B0102, 0x60A50004, 0x43520202, 0x60A50008,
    0x435C0102, 0x60A50010, 0x40CC0202, 0x60A50020, 0x4E800020};
constexpr uint32_t k_branch_bca_3[] = {
    0x7C8903A6, 0x41DE0202, 0x60A50001, 0x41D00102, 0x60A50002, 0x43450202, 0x60A50004, 0x43070102, 0x60A50008,
    0x434F0202, 0x60A50010, 0x4E800020};
constexpr uint32_t k_branch_tail_0[] = {
    0x7C8903A6, 0x421800FC, 0x60A50001, 0x41580174, 0x60A50002, 0x435201EC, 0x60A50004, 0x435C00E4, 0x60A50008,
    0x40CC015C, 0x60A50010, 0x41DE01D4, 0x60A50020, 0x4E800020};
constexpr uint32_t k_branch_tail_1[] = {
    0x7C8903A6, 0x41D0017C, 0x60A50001, 0x434501F4, 0x60A50002, 0x430700EC, 0x60A50004, 0x434F0164, 0x60A50008,
    0x400301DC, 0x60A50010, 0x402800D4, 0x60A50020, 0x4E800020};
constexpr uint32_t k_branch_tail_2[] = {
    0x7C8903A6, 0x404D01FC, 0x60A50001, 0x407200F4, 0x60A50002, 0x4097016C, 0x60A50004, 0x40BC01E4, 0x60A50008,
    0x40C100DC, 0x60A50010, 0x40E60154, 0x60A50020, 0x4E800020};
constexpr uint32_t k_branch_ba[] = {
    0x4801000A, 0x38600001, 0x38A00002, 0x4E800020};
constexpr uint32_t k_branch_next[] = {
    0x7C8903A6, 0x48000005, 0x7CE802A6, 0x42800005, 0x7D0802A6, 0x41820005, 0x7D2802A6, 0x42000005, 0x7D4802A6,
    0x4E800020};
constexpr uint32_t k_branch_bla[] = {
    0x48000103, 0x7CE802A6, 0x90E1FFFC, 0x48000202, 0x4E800020};
void Expect_branch_bc(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bc); }
void Expect_branch_bcl(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bcl); }
void Expect_branch_bcla(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bcla); }
void Expect_branch_bclrl(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bclrl); }
void Expect_branch_bcctrl(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bcctrl); }
void Expect_branch_bclr_0(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bclr_0); }
void Expect_branch_bclr_1(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bclr_1); }
void Expect_branch_bclr_2(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bclr_2); }
void Expect_branch_bcctr_0(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bcctr_0); }
void Expect_branch_bcctr_1(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bcctr_1); }
void Expect_branch_bcctr_2(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bcctr_2); }
void Expect_branch_bca_0(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bca_0); }
void Expect_branch_bca_1(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bca_1); }
void Expect_branch_bca_2(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bca_2); }
void Expect_branch_bca_3(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bca_3); }
void Expect_branch_tail_0(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_tail_0); }
void Expect_branch_tail_1(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_tail_1); }
void Expect_branch_tail_2(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_tail_2); }
void Expect_branch_ba(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_ba); }
void Expect_branch_next(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_next); }
void Expect_branch_bla(Ctx& c, const Memory& m) { RunBranches(c, m, k_branch_bla); }

uint64_t Exts(uint64_t value, int bits) { return uint64_t(int64_t(value << (64 - bits)) >> (64 - bits)); }

// The update forms: the access at EA = rA + d (rA + rB), then EA into rA.
uint32_t Update(Ctx& c, uint64_t offset) {
  c.r4.u64 += offset;
  return uint32_t(c.r4.u64);
}
void ExpectUpdateLoads(Ctx& c, const Memory& m) {
  c.r3.u64 = Load8(m, Update(c, 1));
  c.r5.u64 = Load16(m, Update(c, 2));
  c.r6.u64 = Exts(Load16(m, Update(c, 2)), 16);
  c.r7.u64 = Load32(m, Update(c, 4));
  c.r8.u64 = Load64(m, Update(c, 8));
}
void ExpectUpdateStores(Ctx& c, const Memory& m) {
  Store8(m, Update(c, 1), uint8_t(c.r3.u64));
  Store16(m, Update(c, 2), uint16_t(c.r5.u64));
  Store64(m, Update(c, 8), c.r6.u64);
}
void ExpectUpdateIndexed(Ctx& c, const Memory& m) {
  c.r9.u64 = 8;
  c.r3.u64 = Load8(m, Update(c, 8));
  c.r5.u64 = Load16(m, Update(c, 8));
  c.r6.u64 = Exts(Load16(m, Update(c, 8)), 16);
  c.r7.u64 = Load32(m, Update(c, 8));
  c.r8.u64 = Exts(Load32(m, Update(c, 8)), 32);
  c.r10.u64 = Load64(m, Update(c, 8));
  Store8(m, Update(c, 8), uint8_t(c.r3.u64));
  Store16(m, Update(c, 8), uint16_t(c.r5.u64));
  Store32(m, Update(c, 8), uint32_t(c.r7.u64));
  Store64(m, Update(c, 8), c.r10.u64);
}
void ExpectAlgebraic(Ctx& c, const Memory& m) {
  c.r3.u64 = Exts(Load16(m, Ea(c.r4.u64, 2)), 16);
  c.r9.u64 = 6;
  c.r5.u64 = Exts(Load16(m, Ea(c.r4.u64, 6)), 16);
  c.r6.u64 = Exts(Load32(m, Ea(c.r4.u64, 8)), 32);
  c.r7.u64 = Exts(Load32(m, Ea(c.r4.u64, 6)), 32);
  c.r8.u64 = Load64(m, Ea(c.r4.u64, 6));
  Store64(m, Ea(c.r4.u64, 6), c.r3.u64);
}
void ExpectByteReverse(Ctx& c, const Memory& m) {
  c.r9.u64 = 4;
  c.r3.u64 = std::byteswap(Load32(m, Ea(c.r4.u64, 4)));
  c.r5.u64 = std::byteswap(Load16(m, Ea(c.r4.u64, 4)));
  Store32(m, Ea(c.r4.u64, 4), std::byteswap(uint32_t(c.r6.u64)));
  c.r10.u64 = 12;
  Store16(m, Ea(c.r4.u64, 12), std::byteswap(uint16_t(c.r7.u64)));
}
// lwarx / ldarx reserve the word they load; stwcx. / stdcx. store while the reservation holds and say so in cr0.eq.
// ctx.reserved, which the ISA does not name, is the reserved word as it lies in guest memory.
void ExpectReservation(Ctx& c, const Memory& m) {
  const uint32_t ea = uint32_t(c.r4.u64);
  const uint32_t word = Load32(m, ea);
  c.reserved.u32 = std::byteswap(word);
  c.r3.u64 = word + 1ull;
  Store32(m, ea, uint32_t(c.r3.u64));
  c.cr0.lt = 0, c.cr0.gt = 0, c.cr0.eq = 1, c.cr0.so = c.xer.so;
  const uint64_t doubleword = Load64(m, ea);
  c.reserved.u64 = std::byteswap(doubleword);
  c.r5.u64 = doubleword + 2;
  Store64(m, ea, c.r5.u64);
  c.cr0.lt = 0, c.cr0.gt = 0, c.cr0.eq = 1, c.cr0.so = c.xer.so;
}
// A section of mfmsr / mtmsrd r13,1 ... mtmsrd rX,1 that holds only a reservation pair, register arithmetic, compares
// and branches runs without the global lock: the mtmsrd keep their msr update.
void ExpectLockFreeAdd(Ctx& c, const Memory& m) {
  c.r9.u64 = ReadMsr(c);
  Disable(c);
  const uint32_t ea = uint32_t(c.r4.u64);
  c.r10.u64 = Load32(m, ea);
  c.reserved.u32 = std::byteswap(uint32_t(c.r10.u64));
  c.r10.u64 += 1;
  Store32(m, ea, uint32_t(c.r10.u64));
  c.cr0.lt = 0, c.cr0.gt = 0, c.cr0.eq = 1, c.cr0.so = c.xer.so;
  SetMsr(c, c.r9.u64);
}
void ExpectLockFreeCas(Ctx& c, const Memory& m) {
  c.r8.u64 = ReadMsr(c);
  Disable(c);
  const uint32_t ea = uint32_t(c.r4.u64);
  c.r9.u64 = Load64(m, ea);
  c.reserved.u64 = std::byteswap(c.r9.u64);
  Compare(c.cr6, int64_t(c.r9.u64), int64_t(c.r5.u64), c.xer.so);
  if (c.cr6.eq) Store64(m, ea, c.r6.u64);
  c.cr0.lt = 0, c.cr0.gt = 0, c.cr0.eq = 1, c.cr0.so = c.xer.so;
  SetMsr(c, c.r8.u64);
  if (!c.cr6.eq) c.r3.u64 = 0;
}
void ExpectLockFreeCasHit(Ctx& c, const Memory& m) {
  c.r5.u64 = Load64(m, uint32_t(c.r4.u64));
  ExpectLockFreeCas(c, m);
}
void ExpectLockedStore(Ctx& c, const Memory& m) {
  c.r9.u64 = ReadMsr(c);
  Disable(c);
  EnterGlobalLock();
  const uint32_t ea = uint32_t(c.r4.u64);
  c.r10.u64 = Load32(m, ea);
  c.reserved.u32 = std::byteswap(uint32_t(c.r10.u64));
  Store32(m, ea + 8, uint32_t(c.r10.u64));
  c.cr0.lt = 0, c.cr0.gt = 0, c.cr0.eq = 1, c.cr0.so = c.xer.so;
  SetMsr(c, c.r9.u64);
  LeaveGlobalLock();
}
// setjmp returns 0, the code calls longjmp on the same buffer with kValue, setjmp returns again with kValue (1 for
// 0) and the context it saw: the registers set in between are gone.
template <int32_t kValue>
void ExpectSetJmpLongJmp(Ctx& c, const Memory&) {
  c.r3.u64 = c.r4.u64;
  c.lr = 0x10008;
  const uint32_t buffer = uint32_t(c.r3.u64);
  RecordSetJmp(buffer);
  RecordLongJmp(buffer, kValue);
  const int value = kValue ? kValue : 1;
  RecordSetJmpReturn(buffer, value);
  c.r3.u64 = uint64_t(int64_t(value));
  Compare(c.cr0, int32_t(c.r3.u32), 0, c.xer.so);
}
// Two sections, each a compare and store of the word at r4, the first comparing with r5, the second with r6; a failed
// compare stores the word back on the path both share and gives r3 = 0.
void ExpectSharedFailure(Ctx& c, const Memory& m) {
  const uint32_t ea = uint32_t(c.r4.u64);
  for (const uint64_t* compared : {&c.r5.u64, &c.r6.u64}) {
    c.r9.u64 = ReadMsr(c);
    Disable(c);
    c.r10.u64 = Load32(m, ea);
    c.reserved.u32 = std::byteswap(uint32_t(c.r10.u64));
    Compare(c.cr6, int32_t(c.r10.u32), int32_t(uint32_t(*compared)), c.xer.so);
    c.cr0.lt = 0, c.cr0.gt = 0, c.cr0.eq = 1, c.cr0.so = c.xer.so;
    if (!c.cr6.eq) {
      SetMsr(c, c.r9.u64);
      c.r3.u64 = 0;
      return;
    }
    Store32(m, ea, uint32_t(compared == &c.r5.u64 ? c.r6.u64 : c.r7.u64));
    SetMsr(c, c.r9.u64);
  }
  c.r3.u64 = 1;
}
void ExpectSharedFailureHit(Ctx& c, const Memory& m) {
  c.r5.u64 = Load32(m, uint32_t(c.r4.u64));
  ExpectSharedFailure(c, m);
}
void ExpectEnteredSection(Ctx& c, const Memory& m) {
  Compare(c.cr6, int32_t(c.r3.u32), 0, c.xer.so);
  const uint32_t ea = uint32_t(c.r4.u64);
  const bool reserved = !c.cr6.eq;
  if (reserved) {
    c.r9.u64 = ReadMsr(c);
    Disable(c);
    EnterGlobalLock();
    c.r10.u64 = Load32(m, ea);
    c.reserved.u32 = std::byteswap(uint32_t(c.r10.u64));
    c.r10.u64 += 1;
  }
  c.cr0.lt = 0, c.cr0.gt = 0, c.cr0.eq = reserved, c.cr0.so = c.xer.so;
  if (c.cr0.eq) Store32(m, ea, uint32_t(c.r10.u64));
  SetMsr(c, c.r9.u64);
  LeaveGlobalLock();
}
void ExpectCacheZero(Ctx& c, const Memory& m) {
  const uint32_t block = uint32_t(c.r4.u64) & ~31u;
  for (uint32_t i = 0; i < 32; ++i) Store8(m, block + i, 0);
  c.r9.u64 = 256;
  const uint32_t line = uint32_t(c.r4.u64 + 256) & ~127u;
  for (uint32_t i = 0; i < 128; ++i) Store8(m, line + i, 0);
}
void ExpectOrHints(Ctx& c, const Memory&) { c.r3.u64 = 1; }
void ExpectCacheHints(Ctx& c, const Memory&) { c.r3.u64 = 2; }
void ExpectLogicalRest(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64, y = c.r7.u64;
  c.r3.u64 = x & 0x80010000u;
  Compare(c.cr0, int32_t(c.r3.u64), 0, c.xer.so);
  c.r5.u64 = x ^ 0x80010000u;
  c.r6.u64 = x | ~y;
  c.r8.u64 = ~(x ^ y);
  c.r9.u64 = ~(x & y);
  c.r10.u64 = x | ~y;
  Compare(c.cr0, int32_t(c.r10.u64), 0, c.xer.so);
}
uint64_t ShiftDouble(uint64_t value, uint64_t amount, bool left) {
  const uint32_t n = uint32_t(amount & 0x7F);
  if (n >= 64) return 0;
  return left ? value << n : value >> n;
}
void ExpectShift64(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64;
  c.r3.u64 = ShiftDouble(x, 63, true);
  c.r5.u64 = ShiftDouble(x, 64, true);
  c.r6.u64 = ShiftDouble(x, 127, false);
  c.r9.u64 = 1;
  c.r7.u64 = ShiftDouble(x, 1, false);
  c.r8.u64 = ShiftDouble(x, c.r10.u64, true);
  c.r11.u64 = ShiftDouble(x, c.r10.u64, false);
  Compare(c.cr0, int32_t(c.r11.u64), 0, c.xer.so);
}
// sraw / srad: amounts of the width or more give the sign in every bit and CA the sign.
void ShiftWordAlgebraic(Ctx& c, any360::xdk::ppc_model::Reg& target, uint64_t value, uint64_t amount) {
  const int32_t s = int32_t(value);
  const uint32_t n = uint32_t(amount & 0x3F);
  if (n >= 32) {
    target.u64 = uint64_t(int64_t(s >> 31));
    c.xer.ca = s < 0;
    return;
  }
  c.xer.ca = s < 0 && (uint32_t(s) & ((1u << n) - 1)) != 0;
  target.u64 = uint64_t(int64_t(s >> n));
}
void ShiftDoubleAlgebraic(Ctx& c, any360::xdk::ppc_model::Reg& target, uint64_t value, uint64_t amount) {
  const int64_t s = int64_t(value);
  const uint32_t n = uint32_t(amount & 0x7F);
  if (n >= 64) {
    target.u64 = uint64_t(s >> 63);
    c.xer.ca = s < 0;
    return;
  }
  c.xer.ca = s < 0 && (uint64_t(s) & ((1ull << n) - 1)) != 0;
  target.u64 = uint64_t(s >> n);
}
void CaptureCarry(Ctx& c, any360::xdk::ppc_model::Reg& target) {
  const uint64_t ca = c.xer.ca;
  c.xer.ca = uint8_t(Carry32(c.r0.u64, ca));
  target.u64 = c.r0.u64 + ca;
}
void ExpectShiftAlgebraic(Ctx& c, const Memory&) {
  c.r9.u64 = 31;
  ShiftWordAlgebraic(c, c.r3, c.r4.u64, 31);
  CaptureCarry(c, c.r19);
  c.r10.u64 = 32;
  ShiftWordAlgebraic(c, c.r5, c.r6.u64, 32);
  CaptureCarry(c, c.r20);
  c.r11.u64 = 63;
  ShiftWordAlgebraic(c, c.r7, c.r6.u64, 63);
  CaptureCarry(c, c.r21);
  ShiftWordAlgebraic(c, c.r8, c.r6.u64, c.r12.u64);
  Compare(c.cr0, int32_t(c.r8.u64), 0, c.xer.so);
  CaptureCarry(c, c.r22);
  ShiftDoubleAlgebraic(c, c.r13, c.r4.u64, 63);
  CaptureCarry(c, c.r23);
  c.r14.u64 = 64;
  ShiftDoubleAlgebraic(c, c.r15, c.r6.u64, 64);
  CaptureCarry(c, c.r24);
  c.r16.u64 = 127;
  ShiftDoubleAlgebraic(c, c.r17, c.r6.u64, 127);
  CaptureCarry(c, c.r25);
  ShiftDoubleAlgebraic(c, c.r18, c.r4.u64, c.r12.u64);
  Compare(c.cr0, int32_t(c.r18.u64), 0, c.xer.so);
}
void ExpectSrawCa(Ctx& c, const Memory&) {
  c.r10.u64 = 32;
  ShiftWordAlgebraic(c, c.r5, c.r6.u64, 32);
}
void ExpectSradCa(Ctx& c, const Memory&) {
  c.r14.u64 = 64;
  ShiftDoubleAlgebraic(c, c.r15, c.r6.u64, 64);
}
void ExpectSradi(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64;
  ShiftDoubleAlgebraic(c, c.r3, x, 0);
  CaptureCarry(c, c.r8);
  ShiftDoubleAlgebraic(c, c.r5, x, 20);
  CaptureCarry(c, c.r9);
  ShiftDoubleAlgebraic(c, c.r6, x, 63);
  CaptureCarry(c, c.r10);
  ShiftDoubleAlgebraic(c, c.r7, x, 32);
  Compare(c.cr0, int32_t(c.r7.u64), 0, c.xer.so);
}
void ExpectCountRotate(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64;
  c.r3.u64 = x == 0 ? 64 : uint64_t(std::countl_zero(x));
  c.r5.u64 = c.r3.u64;
  Compare(c.cr0, int32_t(c.r5.u64), 0, c.xer.so);
  const int n = int(c.r7.u64 & 31);
  c.r6.u64 = Rotate32(uint32_t(x), n) & Mask(8 + 32, 23 + 32);
  c.r8.u64 = Rotate32(uint32_t(x), n) & Mask(32, 63);
  c.r9.u64 = std::rotl(x, 8) & Mask(16, 63 - 8);
  c.r10.u64 = x & Mask(32, 63);
  Compare(c.cr0, int32_t(c.r10.u64), 0, c.xer.so);
}
// The carrying forms: rD = a + b + carry in, CA the carry out of the low word (as in the titles' 32-bit mode).
void Extended(Ctx& c, any360::xdk::ppc_model::Reg& target, uint64_t a, uint64_t b, uint64_t carry) {
  const uint64_t ca = Carry32(a, b, carry);
  target.u64 = a + b + carry;
  c.xer.ca = uint8_t(ca);
}
void ExpectCarryRest(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64, y = c.r5.u64, ones = ~0ull;
  Extended(c, c.r3, x, y, 0);
  Extended(c, c.r6, x, y, c.xer.ca);
  Extended(c, c.r7, x, ones, c.xer.ca);
  Extended(c, c.r9, ~x, y, c.xer.ca);
  Extended(c, c.r10, ~x, ones, c.xer.ca);
  Extended(c, c.r11, ~x, 0, c.xer.ca);
  Extended(c, c.r13, y, x, c.xer.ca);
  Compare(c.cr0, int32_t(c.r13.u64), 0, c.xer.so);
  Extended(c, c.r8, ~x, y, 1);
  Extended(c, c.r14, ~x, x, c.xer.ca);
  Compare(c.cr0, int32_t(c.r14.u64), 0, c.xer.so);
  Extended(c, c.r12, ~y, x, 1);
  Compare(c.cr0, int32_t(c.r12.u64), 0, c.xer.so);
}
// mulhw / mulhwu: the ISA defines the low word (the product's high word); the high word is undefined, here the low
// word sign-extended (mulhw) or zero-extended (mulhwu).
uint64_t MulHighWord(uint64_t a, uint64_t b) { return Exts(uint64_t(int64_t(int32_t(a)) * int64_t(int32_t(b))) >> 32, 32); }
uint64_t MulHighWordUnsigned(uint64_t a, uint64_t b) { return (uint64_t(uint32_t(a)) * uint32_t(b)) >> 32; }
uint64_t MulHigh(uint64_t a, uint64_t b) { return uint64_t((__int128(int64_t(a)) * __int128(int64_t(b))) >> 64); }
uint64_t MulHighUnsigned(uint64_t a, uint64_t b) {
  return uint64_t((static_cast<unsigned __int128>(a) * static_cast<unsigned __int128>(b)) >> 64);
}
void ExpectMultiplyHigh(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64, y = c.r5.u64;
  c.r3.u64 = MulHighWord(x, y);
  c.r6.u64 = MulHighWordUnsigned(x, y);
  c.r7.u64 = MulHigh(x, y);
  c.r8.u64 = MulHighUnsigned(x, y);
  c.r9.u64 = x * y;
  c.r10.u64 = MulHighWord(x, y);
  Compare(c.cr0, int32_t(c.r10.u64), 0, c.xer.so);
  c.r11.u64 = ~0ull;
  c.r12.u64 = MulHigh(x, ~0ull);
  c.r13.u64 = MulHighUnsigned(x, ~0ull);
  c.r14.u64 = x * ~0ull;
}
// Division by zero and the most negative value divided by -1 leave rD undefined in the ISA, as does the high word of
// divw / divwu: here 0 and a zero high word.
uint64_t DivWord(uint64_t a, uint64_t b) {
  const int32_t n = int32_t(a), d = int32_t(b);
  if (d == 0 || (n == INT32_MIN && d == -1)) return 0;
  return uint32_t(n / d);
}
uint64_t DivWordUnsigned(uint64_t a, uint64_t b) { return uint32_t(b) ? uint32_t(a) / uint32_t(b) : 0; }
uint64_t DivDouble(uint64_t a, uint64_t b) {
  const int64_t n = int64_t(a), d = int64_t(b);
  if (d == 0 || (n == INT64_MIN && d == -1)) return 0;
  return uint64_t(n / d);
}
uint64_t DivDoubleUnsigned(uint64_t a, uint64_t b) { return b ? a / b : 0; }
void ExpectDivide(Ctx& c, const Memory&) {
  const uint64_t x = c.r4.u64, y = c.r5.u64, minus_one = ~0ull, most_negative = 1ull << 63;
  c.r3.u64 = DivWord(x, y);
  c.r9.u64 = 0;
  c.r6.u64 = DivWord(x, 0);
  c.r10.u64 = minus_one;
  c.r7.u64 = DivWord(x, minus_one);
  c.r8.u64 = DivWordUnsigned(x, y);
  c.r11.u64 = DivWordUnsigned(x, 0);
  c.r12.u64 = DivDouble(x, y);
  c.r13.u64 = DivDouble(x, minus_one);
  c.r14.u64 = most_negative;
  c.r15.u64 = DivDouble(most_negative, minus_one);
  c.r16.u64 = DivDoubleUnsigned(x, y);
  c.r17.u64 = DivDoubleUnsigned(x, 0);
  c.r18.u64 = DivWord(x, y);
  Compare(c.cr0, int32_t(c.r18.u64), 0, c.xer.so);
  c.r19.u64 = DivWordUnsigned(x, y);
  Compare(c.cr0, int32_t(c.r19.u64), 0, c.xer.so);
}
// Condition register bit n (0 the lt bit of cr0) and the whole register as mfcr reads it.
uint8_t& CrBit(Ctx& c, int n) {
  Cr* fields[8] = {&c.cr0, &c.cr1, &c.cr2, &c.cr3, &c.cr4, &c.cr5, &c.cr6, &c.cr7};
  Cr& f = *fields[n / 4];
  switch (n % 4) {
    case 0: return f.lt;
    case 1: return f.gt;
    case 2: return f.eq;
    default: return f.so;
  }
}
uint64_t CrWord(Ctx& c) {
  uint64_t word = 0;
  for (int n = 0; n < 32; ++n) word |= uint64_t(CrBit(c, n)) << (31 - n);
  return word;
}
void SetCrField(Ctx& c, int field, uint64_t value) {
  for (int b = 0; b < 4; ++b) CrBit(c, 4 * field + b) = (value >> (31 - (4 * field + b))) & 1;
}
void ExpectCrLogic(Ctx& c, const Memory&) {
  auto bit = [&](int n) -> uint8_t& { return CrBit(c, n); };
  bit(1) = bit(5) & bit(9);
  bit(2) = bit(6) & !bit(10);
  bit(3) = bit(7) == bit(11);
  bit(12) = !(bit(16) & bit(20));
  bit(13) = !(bit(17) | bit(21));
  bit(14) = bit(18) | bit(22);
  bit(15) = bit(19) | !bit(23);
  bit(24) = bit(25) ^ bit(26);
  c.cr7 = c.cr0;
}
void ExpectRenamedForms(Ctx& c, const Memory&) {
  c.r3.u64 = std::rotl(c.r4.u64, int(c.r5.u64 & 63));
  c.r6.u64 = std::rotl(c.r4.u64, int(c.r7.u64 & 63));
  Compare(c.cr0, int32_t(c.r6.u64), 0, c.xer.so);
  CrBit(c, 6) = 0;
  CrBit(c, 7) = 1;
  CrBit(c, 8) = CrBit(c, 1);
  CrBit(c, 9) = !CrBit(c, 2);
}
// mfocrf: the ISA leaves the bits outside the named field undefined; here 0.
void ExpectCrMoves(Ctx& c, const Memory&) {
  c.r3.u64 = CrWord(c);
  c.r5.u64 = CrWord(c) & 0x00F00000u;
  SetCrField(c, 0, c.r4.u64);
  SetCrField(c, 7, c.r4.u64);
  c.r7.u64 = CrWord(c);
  for (int f = 0; f < 8; ++f) SetCrField(c, f, c.r6.u64);
  c.xer.so = (c.r4.u64 >> 31) & 1, c.xer.ov = (c.r4.u64 >> 30) & 1, c.xer.ca = (c.r4.u64 >> 29) & 1;
}
void ExpectLfsu(Ctx& c, const Memory& m) {
  c.fpscr.disableFlushMode();
  c.f1.f64 = double(std::bit_cast<float>(Load32(m, Update(c, 4))));
}
void ExpectLfdu(Ctx& c, const Memory& m) {
  c.fpscr.disableFlushMode();
  c.f2.u64 = Load64(m, Update(c, 8));
}
void ExpectStfsu(Ctx& c, const Memory& m) {
  c.fpscr.disableFlushMode();
  Store32(m, Update(c, 4), uint32_t(ref::StoreSingle(c.f1.u64).bits));
}
void ExpectStfdu(Ctx& c, const Memory& m) {
  c.fpscr.disableFlushMode();
  Store64(m, Update(c, 8), c.f2.u64);
}
void ExpectLfsux(Ctx& c, const Memory& m) {
  c.r9.u64 = 8;
  c.fpscr.disableFlushMode();
  c.f3.f64 = double(std::bit_cast<float>(Load32(m, Update(c, 8))));
}
void ExpectLfdux(Ctx& c, const Memory& m) {
  c.r9.u64 = 8;
  c.fpscr.disableFlushMode();
  c.f4.u64 = Load64(m, Update(c, 8));
}
void ExpectStfsux(Ctx& c, const Memory& m) {
  c.r9.u64 = 8;
  c.fpscr.disableFlushMode();
  Store32(m, Update(c, 8), uint32_t(ref::StoreSingle(c.f1.u64).bits));
}
void ExpectStfdux(Ctx& c, const Memory& m) {
  c.r9.u64 = 8;
  c.fpscr.disableFlushMode();
  Store64(m, Update(c, 8), c.f1.u64);
}
void ExpectLfdx(Ctx& c, const Memory& m) {
  c.r9.u64 = 16;
  c.fpscr.disableFlushMode();
  c.f2.u64 = Load64(m, Ea(c.r4.u64, 16));
}
void ExpectStfdx(Ctx& c, const Memory& m) {
  c.r9.u64 = 16;
  c.fpscr.disableFlushMode();
  Store64(m, Ea(c.r4.u64, 16), c.f1.u64);
}
void ExpectStfiwx(Ctx& c, const Memory& m) {
  c.r9.u64 = 16;
  c.fpscr.disableFlushMode();
  Store32(m, Ea(c.r4.u64, 16), uint32_t(c.f1.u64));
}
void ExpectFcfid(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f3.f64 = double(int64_t(c.f1.u64));
}
// fctiw / fctiwz: the low word is the ISA's (saturated, 0x80000000 for a NaN); the high word, undefined in the ISA,
// is here the low word sign-extended, 0 for a NaN.
// fctiw / fctiwz: the low word is the ISA's (saturated, 0x80000000 for a NaN); the high word, undefined in the ISA,
// is here the low word sign-extended, 0 for a NaN. mode: the FPSCR's RN (0 nearest, 1 toward zero, 2 up, 3 down).
uint64_t ConvertWord(double x, int mode) {
  if (std::isnan(x)) return 0x80000000u;
  const double r = mode == 0 ? std::nearbyint(x) : mode == 1 ? std::trunc(x) : mode == 2 ? std::ceil(x) : std::floor(x);
  const uint32_t low = r > 2147483647.0 ? 0x7FFFFFFFu : r < -2147483648.0 ? 0x80000000u : uint32_t(int32_t(r));
  return Exts(low, 32);
}
template <bool kTruncate>
void ExpectConvertWord(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f3.u64 = ConvertWord(c.f1.f64, kTruncate ? 1 : 0);
}
// mtfsf 255 writes the FPSCR from frB's low word, mffs reads it back; the host's rounding mode (MXCSR RC) follows RN.
void ResetStatus() {
  any360::xdk::ppc_status::t_fpscr = 0;
  any360::xdk::ppc_status::t_vscr = 0x10000u;
}
uint32_t HostRounding(uint32_t rn) {
  static constexpr uint32_t kModes[] = {0x0000, 0x6000, 0x4000, 0x2000};
  return kModes[rn & 3];
}
// What mffs reads after mtfsf 255 of value: FEX and VX made from the other bits, the reserved bit 20 zero.
uint32_t ConsoleFpscr(uint32_t value) {
  const uint32_t kept = value & 0x9FFFF7FFu;
  const bool vx = kept & 0x01F80700u;
  const bool fex = (vx && (kept & 0x80u)) || ((kept & 0x10000000u) && (kept & 0x40u)) ||
                   ((kept & 0x08000000u) && (kept & 0x20u)) || ((kept & 0x04000000u) && (kept & 0x10u)) ||
                   ((kept & 0x02000000u) && (kept & 0x08u));
  return kept | (fex ? 0x40000000u : 0u) | (vx ? 0x20000000u : 0u);
}
void ExpectRounding(Ctx& c, const Memory&) {
  const uint32_t fpscr = uint32_t(c.f1.u64), rn = fpscr & 3;
  c.fpscr.csr = (c.fpscr.csr & ~0x6000u) | HostRounding(rn);
  c.f4.u64 = ConsoleFpscr(fpscr);
  c.fpscr.csr &= ~any360::xdk::ppc_model::Fpscr::kFlushMask;
  c.f3.u64 = ConvertWord(c.f2.f64, int(rn));
}
template <bool kTruncate>
void ExpectConvertDouble(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  const double x = c.f1.f64;
  const double r = kTruncate ? std::trunc(x) : std::nearbyint(x);
  c.f3.u64 = std::isnan(x) ? 0x8000000000000000ull
             : r >= 9223372036854775808.0 ? 0x7FFFFFFFFFFFFFFFull
             : r < -9223372036854775808.0 ? 0x8000000000000000ull
                                         : uint64_t(int64_t(r));
}
template <bool kSingle>
void ExpectSquareRoot(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f3.u64 = Reference(ref::Op::kRoot, kSingle, false, 0, c.f1.u64, 0);
}
// fres / frsqrte: estimates the ISA bounds (1/256 and 1/32 of the result); here the exact result rounded to single.
void ExpectFres(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f3.f64 = Single(1.0 / c.f1.f64);
}
void ExpectFrsqrte(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  const bool nan = ref::IsNan(c.f1.u64) || c.f1.f64 < 0;
  c.f3.f64 = Single(1.0 / std::sqrt(c.f1.f64));
  if (nan) c.f3.u64 = Reference(ref::Op::kRoot, false, false, 0, c.f1.u64, 0);
}
void ExpectFsel(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f4.f64 = c.f1.f64 >= 0.0 ? c.f2.f64 : c.f3.f64;
}
void ExpectFnabs(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f3.u64 = c.f1.u64 | (1ull << 63);
}

// The vector cases, written on the guest's elements: element i of a vector register is its i-th big-endian word in
// memory (host lane 3 - i), byte j its j-th byte. The vector floating-point unit runs with the flush mode on (VMX's
// non-Java mode): a denormal operand reads as zero and a denormal result is zero, both with their sign.
uint32_t Word(const VReg& v, int i) { return v.u32[3 - i]; }
void SetWord(VReg& v, int i, uint32_t x) { v.u32[3 - i] = x; }
uint8_t Byte(const VReg& v, int j) { return v.u8[15 - j]; }
void SetByte(VReg& v, int j, uint8_t x) { v.u8[15 - j] = x; }
void SetAll(VReg& v, uint32_t x) {
  for (int i = 0; i < 4; ++i) SetWord(v, i, x);
}
void EnterVmx(Ctx& c) { c.fpscr.enableFlushMode(); }

bool IsNan(uint32_t x) { return (x & 0x7F800000u) == 0x7F800000u && (x & 0x007FFFFFu); }
uint32_t Quiet(uint32_t x) { return x | 0x00400000u; }
constexpr uint32_t kDefaultNan = 0x7FC00000u;
double In(uint32_t x) {
  if ((x & 0x7F800000u) == 0) x &= 0x80000000u;
  return double(std::bit_cast<float>(x));
}
[[gnu::noinline]] float NarrowNearest(double r) { return float(r); }
// r rounded to the nearest single (the host's conversion with the flush bits off), then a denormal flushed; a NaN
// keeps its sign and the top of its payload.
uint32_t Out(double r) {
  const uint32_t saved = _mm_getcsr();
  _mm_setcsr(saved & ~any360::xdk::ppc_model::Fpscr::kFlushMask);
  uint32_t bits = std::bit_cast<uint32_t>(NarrowNearest(r));
  _mm_setcsr(saved);
  if ((bits & 0x7F800000u) == 0) bits &= 0x80000000u;
  return bits;
}
// a op b: the first NaN operand quieted, else the exact result rounded once (a sum, difference or product of two
// singles in a double rounds to the same single as the exact value); an invalid operation (inf - inf, 0 * inf) gives
// the console's default NaN, sign 0.
template <char kOp>
uint32_t Arith(uint32_t a, uint32_t b) {
  if (IsNan(a)) return Quiet(a);
  if (IsNan(b)) return Quiet(b);
  const double x = In(a), y = In(b);
  const double r = kOp == '+' ? x + y : kOp == '-' ? x - y : x * y;
  return std::isnan(r) ? kDefaultNan : Out(r);
}
[[gnu::noinline]] float FusedNearest(float a, float b, float c) { return std::fmaf(a, b, c); }
// a * b + c rounded once; NaN operands in the order a, b, c.
uint32_t Fused(uint32_t a, uint32_t b, uint32_t c) {
  for (uint32_t x : {a, b, c}) {
    if (IsNan(x)) return Quiet(x);
  }
  const double x = In(a), y = In(b), z = In(c);
  if (std::isnan(x * y + z)) return kDefaultNan;
  const uint32_t saved = _mm_getcsr();
  _mm_setcsr(saved & ~any360::xdk::ppc_model::Fpscr::kFlushMask);
  uint32_t bits = std::bit_cast<uint32_t>(FusedNearest(float(x), float(y), float(z)));
  _mm_setcsr(saved);
  if ((bits & 0x7F800000u) == 0) bits &= 0x80000000u;
  return bits;
}
uint32_t Negated(uint32_t x) { return x ^ 0x80000000u; }

template <char kOp>
void ExpectVectorArith(VReg& d, const VReg& a, const VReg& b) {
  VReg r;
  for (int i = 0; i < 4; ++i) SetWord(r, i, Arith<kOp>(Word(a, i), Word(b, i)));
  d = r;
}
template <bool kNegate>
void ExpectVectorFused(VReg& d, const VReg& a, const VReg& b, const VReg& c) {
  VReg r;
  for (int i = 0; i < 4; ++i) {
    const uint32_t addend = kNegate && !IsNan(Word(c, i)) ? Negated(Word(c, i)) : Word(c, i);
    const uint32_t x = Fused(Word(a, i), Word(b, i), addend);
    SetWord(r, i, kNegate && !IsNan(x) ? Negated(x) : x);
  }
  d = r;
}
// vmsum3fp128 / vmsum4fp128: the products and their sum in double ((x + z) + y, (x + z) + (y + w)), rounded once to
// every element; an overflow of the single gives the default NaN.
template <bool kFour>
void ExpectDot(VReg& d, const VReg& a, const VReg& b) {
  double p[4];
  for (int i = 0; i < 4; ++i) p[i] = In(Word(a, i)) * In(Word(b, i));
  const double sum = kFour ? (p[0] + p[2]) + (p[1] + p[3]) : (p[0] + p[2]) + p[1];
  uint32_t bits = Out(sum);
  if ((bits & 0x7FFFFFFFu) == 0x7F800000u && std::isfinite(sum)) bits = 0x7FC00000u;
  SetAll(d, bits);
}
void ExpectConvert(VReg& d, const VReg& b, int scale) {
  VReg r;
  for (int i = 0; i < 4; ++i) SetWord(r, i, Out(std::ldexp(double(int32_t(Word(b, i))), -scale)));
  d = r;
}

void ExpectVaddfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorArith<'+'>(c.v10, c.v11, c.v12);
  ExpectVectorArith<'+'>(c.v13, c.v13, c.v14);
}
void ExpectVaddfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorArith<'+'>(c.v64, c.v65, c.v100);
}
void ExpectVsubfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorArith<'-'>(c.v15, c.v16, c.v17);
}
void ExpectVsubfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorArith<'-'>(c.v67, c.v68, c.v127);
}
void ExpectVmulfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorArith<'*'>(c.v69, c.v70, c.v71);
  ExpectVectorArith<'*'>(c.v3, c.v3, c.v99);
}
void ExpectVmaddfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorFused<false>(c.v18, c.v19, c.v20, c.v21);
}
void ExpectVmaddfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorFused<false>(c.v72, c.v73, c.v74, c.v72);
}
void ExpectVmaddcfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorFused<false>(c.v75, c.v76, c.v75, c.v77);
}
void ExpectVnmsubfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorFused<true>(c.v22, c.v23, c.v24, c.v25);
}
void ExpectVnmsubfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorFused<true>(c.v78, c.v79, c.v80, c.v78);
}
void ExpectVmsum3fp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectDot<false>(c.v81, c.v82, c.v83);
}
void ExpectVmsum4fp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectDot<true>(c.v84, c.v85, c.v86);
  ExpectDot<true>(c.v87, c.v87, c.v87);
}
void ExpectVcfsx(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectConvert(c.v26, c.v27, 0);
  ExpectConvert(c.v28, c.v29, 7);
}
void ExpectVcsxwfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectConvert(c.v88, c.v89, 31);
}
void ExpectFlushSwitch(Ctx& c, const Memory&) {
  c.fpscr.disableFlushMode();
  c.f1.f64 = Single(c.f2.f64 + c.f3.f64);
  EnterVmx(c);
  ExpectVectorArith<'+'>(c.v1, c.v2, c.v3);
  c.fpscr.disableFlushMode();
  c.f4.f64 = Single(c.f2.f64 + c.f3.f64);
}

void ExpectVectorLoads(Ctx& c, const Memory& m, uint32_t ea, VReg& d) {
  ea &= ~0xFu;
  for (int i = 0; i < 4; ++i) SetWord(d, i, Load32(m, ea + 4 * i));
}
void ExpectVectorStore(const Memory& m, uint32_t ea, const VReg& s) {
  ea &= ~0xFu;
  for (int i = 0; i < 4; ++i) Store32(m, ea + 4 * i, Word(s, i));
}
void ExpectLvxStvx(Ctx& c, const Memory& m) {
  c.r5.u64 = 16, c.r6.u64 = 48;
  const uint32_t r4 = uint32_t(c.r4.u64);
  ExpectVectorLoads(c, m, r4 + 16, c.v1);
  ExpectVectorLoads(c, m, r4, c.v2);
  ExpectVectorStore(m, r4 + 48, c.v3);
  ExpectVectorStore(m, r4, c.v1);
}
void ExpectLvx128Stvx128(Ctx& c, const Memory& m) {
  c.r5.u64 = 32, c.r6.u64 = 64;
  const uint32_t r4 = uint32_t(c.r4.u64);
  ExpectVectorLoads(c, m, r4 + 32, c.v63);
  ExpectVectorLoads(c, m, r4, c.v100);
  ExpectVectorStore(m, r4 + 64, c.v127);
  ExpectVectorStore(m, r4, c.v5);
}
// lvlx: the bytes from ea to the end of its 16-byte block, then zeros; lvrx: zeros, then the bytes from the block's
// start up to ea (all zeros when ea is aligned).
void ExpectLeft(const Memory& m, uint32_t ea, VReg& d) {
  const uint32_t s = ea & 0xF, block = ea & ~0xFu;
  for (int j = 0; j < 16; ++j) SetByte(d, j, j < int(16 - s) ? Load8(m, block + s + j) : 0);
}
void ExpectRight(const Memory& m, uint32_t ea, VReg& d) {
  const uint32_t s = ea & 0xF, block = ea & ~0xFu;
  for (int j = 0; j < 16; ++j) SetByte(d, j, j >= int(16 - s) ? Load8(m, block + j - (16 - s)) : 0);
}
void ExpectLvlxLvrx(Ctx& c, const Memory& m) {
  c.r6.u64 = 3, c.r7.u64 = 13;
  const uint32_t r4 = uint32_t(c.r4.u64);
  ExpectLeft(m, r4 + 3, c.v4);
  ExpectRight(m, r4 + 13, c.v5);
  ExpectLeft(m, r4 + 13, c.v70);
  ExpectRight(m, r4 + 3, c.v101);
  ExpectRight(m, r4, c.v7);
  ExpectLeft(m, r4, c.v8);
}
// stvewx: the element ea selects, at ea rounded down to a word; stvlx: the first bytes up to the block's end.
void ExpectStvewx(const Memory& m, uint32_t ea, const VReg& s) {
  ea &= ~3u;
  Store32(m, ea, Word(s, int((ea & 0xF) >> 2)));
}
void ExpectStvlx(const Memory& m, uint32_t ea, const VReg& s) {
  for (uint32_t j = 0; j < 16 - (ea & 0xF); ++j) Store8(m, ea + j, Byte(s, int(j)));
}
void ExpectStvewxStvlx(Ctx& c, const Memory& m) {
  c.r6.u64 = 4, c.r7.u64 = 22, c.r8.u64 = 37, c.r9.u64 = 70;
  const uint32_t r4 = uint32_t(c.r4.u64);
  ExpectStvewx(m, r4 + 4, c.v8);
  ExpectStvewx(m, r4 + 22, c.v90);
  ExpectStvlx(m, r4 + 37, c.v9);
  ExpectStvlx(m, r4 + 70, c.v120);
  ExpectStvlx(m, r4, c.v10);
}

template <typename F>
void Bytewise(VReg& d, const VReg& a, const VReg& b, F f) {
  VReg r;
  for (int j = 0; j < 16; ++j) SetByte(r, j, uint8_t(f(Byte(a, j), Byte(b, j))));
  d = r;
}
void ExpectVectorLogical(Ctx& c, const Memory&) {
  Bytewise(c.v16, c.v17, c.v18, [](int a, int b) { return a | b; });
  c.v19 = c.v20;
  Bytewise(c.v21, c.v22, c.v23, [](int a, int b) { return a ^ b; });
  SetAll(c.v24, 0);
  Bytewise(c.v25, c.v26, c.v27, [](int a, int b) { return a & b; });
  Bytewise(c.v28, c.v29, c.v30, [](int a, int b) { return a & ~b; });
  Bytewise(c.v31, c.v1, c.v2, [](int a, int b) { return ~(a | b); });
  Bytewise(c.v70, c.v71, c.v72, [](int a, int b) { return a | b; });
  c.v73 = c.v74;
  Bytewise(c.v75, c.v76, c.v77, [](int a, int b) { return a ^ b; });
  SetAll(c.v78, 0);
  Bytewise(c.v79, c.v80, c.v81, [](int a, int b) { return a & b; });
  Bytewise(c.v82, c.v83, c.v84, [](int a, int b) { return a & ~b; });
  Bytewise(c.v85, c.v86, c.v87, [](int a, int b) { return ~(a | b); });
  VReg r;
  for (int j = 0; j < 16; ++j) SetByte(r, j, uint8_t((Byte(c.v4, j) & ~Byte(c.v6, j)) | (Byte(c.v5, j) & Byte(c.v6, j))));
  c.v3 = r;
  for (int j = 0; j < 16; ++j)
    SetByte(r, j, uint8_t((Byte(c.v89, j) & ~Byte(c.v88, j)) | (Byte(c.v90, j) & Byte(c.v88, j))));
  c.v88 = r;
}
void MergeHigh(VReg& d, const VReg& a, const VReg& b, int first) {
  VReg r;
  SetWord(r, 0, Word(a, first)), SetWord(r, 1, Word(b, first)), SetWord(r, 2, Word(a, first + 1));
  SetWord(r, 3, Word(b, first + 1));
  d = r;
}
void Splat(VReg& d, const VReg& b, int element) { SetAll(d, Word(b, element)); }
// vpermwi128: element x of vD is element (imm >> 6) & 3 of vB, y (imm >> 4) & 3, z (imm >> 2) & 3, w imm & 3.
void PermuteWords(VReg& d, const VReg& b, int imm) {
  VReg r;
  for (int i = 0; i < 4; ++i) SetWord(r, i, Word(b, (imm >> (6 - 2 * i)) & 3));
  d = r;
}
// vrlimi128: vB rotated left by `rotate` elements, inserted into vD where the mask (x as its bit 3) is set.
void RotateInsert(VReg& d, const VReg& b, int mask, int rotate) {
  VReg r = d;
  for (int i = 0; i < 4; ++i) {
    if (mask & (8 >> i)) SetWord(r, i, Word(b, (i + rotate) & 3));
  }
  d = r;
}
// vsldoi: bytes sh..sh + 15 of vA then vB.
void ShiftDouble(VReg& d, const VReg& a, const VReg& b, int sh) {
  VReg r;
  for (int j = 0; j < 16; ++j) SetByte(r, j, sh + j < 16 ? Byte(a, sh + j) : Byte(b, sh + j - 16));
  d = r;
}
// vperm: byte j of vD is byte (c_j & 31) of vA then vB.
void PermuteBytes(VReg& d, const VReg& a, const VReg& b, const VReg& c) {
  VReg r;
  for (int j = 0; j < 16; ++j) {
    const int k = Byte(c, j) & 31;
    SetByte(r, j, k < 16 ? Byte(a, k) : Byte(b, k - 16));
  }
  d = r;
}
void ExpectVectorPermute(Ctx& c, const Memory&) {
  MergeHigh(c.v1, c.v2, c.v3, 0);
  MergeHigh(c.v4, c.v5, c.v6, 2);
  MergeHigh(c.v100, c.v101, c.v102, 0);
  MergeHigh(c.v103, c.v104, c.v105, 2);
  Splat(c.v7, c.v8, 2);
  Splat(c.v106, c.v107, 1);
  SetAll(c.v9, uint32_t(-5));
  SetAll(c.v108, 15);
  PermuteWords(c.v109, c.v110, 27);
  PermuteWords(c.v99, c.v98, 228);
  RotateInsert(c.v111, c.v112, 9, 1);
  RotateInsert(c.v113, c.v114, 15, 3);
  ShiftDouble(c.v10, c.v11, c.v12, 5);
  ShiftDouble(c.v115, c.v116, c.v117, 12);
  PermuteBytes(c.v13, c.v14, c.v15, c.v16);
  PermuteBytes(c.v118, c.v119, c.v120, c.v5);
  MergeHigh(c.v20, c.v20, c.v21, 0);
}

// lvsl / lvsr: byte j of vD is sh + j / 16 - sh + j, sh the address's low four bits.
void ExpectLvslLvsr(Ctx& c, const Memory&) {
  c.r6.u64 = 3;
  const uint32_t r4 = uint32_t(c.r4.u64);
  auto shift = [](VReg& d, uint32_t ea, bool left) {
    for (int j = 0; j < 16; ++j) SetByte(d, j, uint8_t(left ? (ea & 15) + j : 16 - (ea & 15) + j));
  };
  shift(c.v1, r4 + 3, true);
  shift(c.v2, r4 + 3, false);
  shift(c.v70, r4, true);
  shift(c.v100, r4 + 3, false);
}
// stvrx: the last sh bytes of vS before ea, at its block's start (sh = ea's low four bits; none when aligned).
void ExpectStvrxAt(const Memory& m, uint32_t ea, const VReg& s) {
  const uint32_t sh = ea & 15;
  for (uint32_t i = 0; i < sh; ++i) Store8(m, ea - sh + i, Byte(s, int(16 - sh + i)));
}
void ExpectStvrx(Ctx& c, const Memory& m) {
  c.r6.u64 = 5, c.r7.u64 = 40;
  const uint32_t r4 = uint32_t(c.r4.u64);
  ExpectStvrxAt(m, r4 + 5, c.v3);
  ExpectStvrxAt(m, r4 + 40, c.v90);
  ExpectStvrxAt(m, r4, c.v4);
}
void ExpectStorePartialShifts(Ctx& c, const Memory& m) {
  const uint32_t r4 = uint32_t(c.r4.u64);
  for (uint32_t k = 0; k < 16; ++k) ExpectStvrxAt(m, r4 + 17 * k, c.v3);
  for (uint32_t k = 0; k < 16; ++k) ExpectStvlx(m, r4 + 512 + 17 * k, c.v4);
  c.r6.u64 = c.r4.u64 + 255, c.r7.u64 = c.r4.u64 + 767;
}
void ExpectStreamHints(Ctx& c, const Memory&) { c.r6.u64 = 64; }
void ExpectBlockHints(Ctx&, const Memory&) {}
void ExpectVmx128Lru(Ctx& c, const Memory& m) {
  c.r6.u64 = 3, c.r7.u64 = 13, c.r8.u64 = 69;
  const uint32_t r4 = uint32_t(c.r4.u64);
  ExpectLeft(m, r4 + 13, c.v70);
  ExpectRight(m, r4 + 3, c.v101);
  ExpectStvrxAt(m, r4 + 13, c.v90);
  ExpectVectorStore(m, r4 + 69, c.v127);
}
void ExpectVsplti(Ctx& c, const Memory&) {
  auto bytes = [](VReg& d, int8_t x) {
    for (int j = 0; j < 16; ++j) SetByte(d, j, uint8_t(x));
  };
  auto halves = [](VReg& d, int16_t x) {
    for (int j = 0; j < 16; j += 2) SetByte(d, j, uint8_t(uint16_t(x) >> 8)), SetByte(d, j + 1, uint8_t(x));
  };
  bytes(c.v5, -3);
  halves(c.v6, 7);
  bytes(c.v7, 15);
  halves(c.v8, -16);
}
template <typename F>
void Elementwise(VReg& d, const VReg& b, F f) {
  VReg r;
  for (int i = 0; i < 4; ++i) SetWord(r, i, f(Word(b, i)));
  d = r;
}
// vrefp: 1 / x rounded once (the translation's; the ISA's is an estimate within 1/4096).
uint32_t Reciprocal(uint32_t x) {
  if (IsNan(x)) return Quiet(x);
  return Out(1.0 / In(x));
}
void ExpectVrefp(Ctx& c, const Memory&) {
  EnterVmx(c);
  Elementwise(c.v7, c.v8, Reciprocal);
}
void ExpectVrefp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  Elementwise(c.v64, c.v100, Reciprocal);
}
// vrsqrtefp: the vector unit's estimate table (ppc_model.h, checked against 1 / sqrt by name below); 0 gives inf, a
// negative number the default NaN, inf 0, a NaN itself quieted, a denormal what its zero gives.
uint32_t ReciprocalRoot(uint32_t x) {
  return any360::xdk::ppc_model::detail::VrsqrtefpBits(x, any360::xdk::ppc_model::detail::VrsqrteTable());
}
void ExpectVrsqrtefp(Ctx& c, const Memory&) {
  EnterVmx(c);
  Elementwise(c.v9, c.v10, ReciprocalRoot);
}
void ExpectVrsqrtefp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  Elementwise(c.v101, c.v102, ReciprocalRoot);
}
// vmaxfp / vminfp: the first NaN operand quieted, +0 (-0) of two zeros, else the greater (less); a denormal reads as
// its signed zero.
uint32_t Flushed(uint32_t x) { return (x & 0x7F800000u) == 0 ? x & 0x80000000u : x; }
template <bool kMax>
void ExpectExtreme(VReg& d, const VReg& a, const VReg& b) {
  VReg r;
  for (int i = 0; i < 4; ++i) {
    const uint32_t x = Flushed(Word(a, i)), y = Flushed(Word(b, i));
    const float fx = std::bit_cast<float>(x), fy = std::bit_cast<float>(y);
    SetWord(r, i, IsNan(x) ? Quiet(x) : IsNan(y) ? Quiet(y) : fx == 0 && fy == 0 ? (kMax ? x & y : x | y)
                  : (kMax ? fx > fy : fx < fy) ? x : y);
  }
  d = r;
}
void ExpectVmaxfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectExtreme<true>(c.v11, c.v12, c.v13);
}
void ExpectVminfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectExtreme<false>(c.v14, c.v15, c.v16);
}
void ExpectVmaxfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectExtreme<true>(c.v103, c.v104, c.v105);
}
void ExpectVminfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectExtreme<false>(c.v106, c.v107, c.v108);
}
// vslw / vsrw / vsraw: each element shifted by the low five bits of the same element of vB.
template <int kKind>
void ExpectShift(VReg& d, const VReg& a, const VReg& b) {
  VReg r;
  for (int i = 0; i < 4; ++i) {
    const uint32_t x = Word(a, i), n = Word(b, i) & 31;
    SetWord(r, i, kKind == 0 ? x << n : kKind == 1 ? x >> n : uint32_t(int32_t(x) >> n));
  }
  d = r;
}
void ExpectHalfShift(Ctx& c, const Memory&) {
  for (int i = 0; i < 4; ++i) {
    uint32_t left = 0, right = 0, arithmetic = 0, rotate = 0;
    for (unsigned offset : {0u, 16u}) {
      const uint32_t a = (Word(c.v4, i) >> offset) & 65535;
      const unsigned n = (Word(c.v5, i) >> offset) & 15;
      const uint32_t x = (a << n) & 65535, y = a >> n;
      const uint32_t z = uint16_t(int16_t(x) >> n);
      left |= x << offset;
      right |= y << offset;
      arithmetic |= z << offset;
      rotate |= ((uint32_t(y << (z & 15)) | (y >> (16 - (z & 15)))) & 65535) << offset;
    }
    SetWord(c.v3, i, left);
    SetWord(c.v4, i, right);
    SetWord(c.v5, i, arithmetic);
    SetWord(c.v6, i, rotate);
  }
}
void ExpectVectorShifts(Ctx& c, const Memory&) {
  ExpectShift<0>(c.v17, c.v18, c.v19);
  ExpectShift<1>(c.v20, c.v21, c.v22);
  ExpectShift<2>(c.v23, c.v24, c.v25);
  ExpectShift<0>(c.v65, c.v66, c.v67);
  ExpectShift<1>(c.v68, c.v69, c.v71);
  ExpectShift<2>(c.v72, c.v73, c.v74);
  ExpectShift<1>(c.v26, c.v26, c.v27);
}
void ExpectUnsignedConvert(VReg& d, const VReg& b, int scale) {
  Elementwise(d, b, [scale](uint32_t x) { return Out(std::ldexp(double(x), -scale)); });
}
void ExpectVcfux(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectUnsignedConvert(c.v28, c.v29, 0);
  ExpectUnsignedConvert(c.v30, c.v31, 5);
}
void ExpectVcuxwfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectUnsignedConvert(c.v75, c.v76, 31);
}
// vctsxs: x * 2^scale truncated to a signed word, saturated; a NaN gives 0.
void ExpectToSigned(VReg& d, const VReg& b, int scale) {
  Elementwise(d, b, [scale](uint32_t x) {
    if (IsNan(x)) return 0u;
    const double v = std::trunc(In(x) * std::ldexp(1.0, scale));
    return uint32_t(v >= 2147483647.0 ? INT32_MAX : v <= -2147483648.0 ? INT32_MIN : int32_t(v));
  });
}
void ExpectVctsxs(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectToSigned(c.v1, c.v2, 0);
  ExpectToSigned(c.v3, c.v4, 3);
}
void ExpectVcfpsxws128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectToSigned(c.v77, c.v78, 7);
}
// vupkd3d128, from the D3D vertex formats: element 3 of vB (elements 2-3 for four halves) unpacked into x, y, z, w.
// Integers go into the low mantissa of 3.0 (shorts, 10-bit fields, signed: 3.0 + x * 2^-22) or 1.0 (bytes, the 2-bit
// field); a 10-bit field of -512 gives the default NaN. Halves are the GPU's: no infinity or NaN (exponent 31 is a
// number), denormals read as zero.
uint32_t Short3(int32_t x) { return 0x40400000u + uint32_t(x); }
uint32_t Half(uint32_t h) {
  const uint32_t sign = (h & 0x8000u) << 16, exponent = (h >> 10) & 31, mantissa = h & 0x3FF;
  if (exponent == 0) return sign;
  return sign | std::bit_cast<uint32_t>(float(std::ldexp(1.0 + mantissa / 1024.0, int(exponent) - 15)));
}
void Unpack(VReg& d, const VReg& b, int form) {
  const uint32_t w3 = Word(b, 3), w2 = Word(b, 2);
  VReg r = d;
  auto set = [&](uint32_t x, uint32_t y, uint32_t z, uint32_t w) {
    SetWord(r, 0, x), SetWord(r, 1, y), SetWord(r, 2, z), SetWord(r, 3, w);
  };
  auto field = [](uint32_t v, int shift) { return int32_t(v << (22 - shift)) >> 22; };
  if (form == 0) set(0x3F800000u | ((w3 >> 16) & 0xFF), 0x3F800000u | ((w3 >> 8) & 0xFF), 0x3F800000u | (w3 & 0xFF),
                     0x3F800000u | (w3 >> 24));
  if (form == 1) set(Short3(int16_t(w3 >> 16)), Short3(int16_t(w3)), 0x00000000u, 0x3F800000u);
  if (form == 2) set(field(w3, 0) == -512 ? 0x7FC00000u : Short3(field(w3, 0)), Short3(field(w3, 10)),
                     Short3(field(w3, 20)), 0x3F800000u | (w3 >> 30));
  if (form == 3) set(Half(w3 >> 16), Half(w3 & 0xFFFF), 0x00000000u, 0x3F800000u);
  if (form == 5) set(Half(w2 >> 16), Half(w2 & 0xFFFF), Half(w3 >> 16), Half(w3 & 0xFFFF));
  d = r;
}
void ExpectVupkd3d128(Ctx& c, const Memory&) {
  Unpack(c.v80, c.v81, 0);
  Unpack(c.v82, c.v83, 1);
  Unpack(c.v84, c.v85, 2);
  Unpack(c.v86, c.v87, 3);
  Unpack(c.v88, c.v89, 5);
  Unpack(c.v90, c.v90, 1);
}

// Loads and stores whose base holds an address of the GPU's register window go to the device (cpu_hooks.h's stand-in),
// the others to memory; the device sees each access in program order.
void ExpectMmio(Ctx& c, const Memory& m) {
  c.r11.u64 = 0x7FC80000u;
  c.r3.u64 = MmLoad<uint32_t>(m, 0x7FC80010u);
  MmStore<uint32_t>(m, 0x7FC80014u, uint32_t(c.r4.u64));
  c.r10.u64 = c.r11.u64;
  c.r9.u64 = 8;
  c.r5.u64 = std::byteswap(MmLoad<uint32_t>(m, 0x7FC80008u));
  MmStore<uint64_t>(m, 0x7FC80018u, c.r4.u64);
  c.r11.u64 = 0x40000000u;
  c.r6.u64 = Load32(m, 0x40000000u);
  c.r7.u64 = Load32(m, uint32_t(c.r4.u64));
  c.r12.u64 = c.r10.u64;
  MmStore<uint8_t>(m, 0x7FC80001u, uint8_t(c.r4.u64));
}

// The vector compares: each element all ones when the relation holds (a NaN makes it false), else 0; denormals read
// as zero. The record forms set cr6 as the recompilation does: lt when every element's sign bit is set, eq when none is.
void SetCr6(Ctx& c, const VReg& d) {
  int signs = 0;
  for (int i = 0; i < 4; ++i) signs += int(Word(d, i) >> 31);
  c.cr6.lt = signs == 4, c.cr6.gt = 0, c.cr6.eq = signs == 0, c.cr6.so = 0;
}
template <typename Relation>
void ExpectVectorCompare(Ctx& c, VReg& d, const VReg& a, const VReg& b, Relation relation, bool record) {
  VReg r;
  for (int i = 0; i < 4; ++i) SetWord(r, i, relation(In(Word(a, i)), In(Word(b, i))) ? 0xFFFFFFFFu : 0u);
  d = r;
  if (record) SetCr6(c, d);
}
const auto kEqual = [](double x, double y) { return x == y; };
const auto kGreaterEqual = [](double x, double y) { return x >= y; };
const auto kGreater = [](double x, double y) { return x > y; };
// vcmpbfp: bit 31 unless a <= b, bit 30 unless a >= -b (a NaN sets both); the record form's cr6: eq when every element
// is within its bounds, the other bits 0.
void ExpectBounds(Ctx& c, VReg& d, const VReg& a, const VReg& b, bool record) {
  VReg r;
  for (int i = 0; i < 4; ++i) {
    const double x = In(Word(a, i)), y = In(Word(b, i));
    SetWord(r, i, (x <= y ? 0u : 0x80000000u) | (x >= -y ? 0u : 0x40000000u));
  }
  d = r;
  if (record) {
    c.cr6.lt = c.cr6.gt = c.cr6.so = 0;
    c.cr6.eq = !(Word(d, 0) | Word(d, 1) | Word(d, 2) | Word(d, 3));
  }
}
void ExpectVcmpeqfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorCompare(c, c.v1, c.v2, c.v3, kEqual, false);
}
void ExpectVcmpeqfpRecord(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorCompare(c, c.v4, c.v5, c.v6, kEqual, true);
}
void ExpectVcmpgefp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorCompare(c, c.v7, c.v8, c.v9, kGreaterEqual, false);
  ExpectVectorCompare(c, c.v10, c.v11, c.v12, kGreaterEqual, true);
}
void ExpectVcmpgtfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorCompare(c, c.v13, c.v14, c.v15, kGreater, false);
  ExpectVectorCompare(c, c.v16, c.v16, c.v17, kGreater, true);
}
void ExpectVcmpbfp(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectBounds(c, c.v18, c.v19, c.v20, false);
  ExpectBounds(c, c.v21, c.v22, c.v23, true);
}
void ExpectVcmpequw(Ctx& c, const Memory&) {
  auto equal = [&](VReg& d, const VReg& a, const VReg& b, bool record) {
    VReg r;
    for (int i = 0; i < 4; ++i) SetWord(r, i, Word(a, i) == Word(b, i) ? 0xFFFFFFFFu : 0u);
    d = r;
    if (record) SetCr6(c, d);
  };
  equal(c.v24, c.v25, c.v26, false);
  equal(c.v27, c.v28, c.v28, true);
  equal(c.v64, c.v65, c.v66, false);
  equal(c.v67, c.v68, c.v69, true);
}
void ExpectVcmpeqfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorCompare(c, c.v70, c.v71, c.v72, kEqual, false);
  ExpectVectorCompare(c, c.v73, c.v74, c.v75, kEqual, true);
}
void ExpectVcmpgefp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorCompare(c, c.v76, c.v77, c.v78, kGreaterEqual, false);
  ExpectVectorCompare(c, c.v79, c.v80, c.v81, kGreaterEqual, true);
}
void ExpectVcmpgtfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectVectorCompare(c, c.v82, c.v83, c.v84, kGreater, false);
  ExpectVectorCompare(c, c.v85, c.v86, c.v87, kGreater, true);
}
void ExpectVcmpbfp128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectBounds(c, c.v88, c.v89, c.v90, false);
  ExpectBounds(c, c.v91, c.v92, c.v93, true);
}
// vslb: each byte shifted left by the low three bits of the same byte of vB.
void ExpectVslb(Ctx& c, const Memory&) {
  Bytewise(c.v29, c.v30, c.v31, [](int a, int b) { return (a << (b & 7)) & 0xFF; });
  Bytewise(c.v1, c.v1, c.v2, [](int a, int b) { return (a << (b & 7)) & 0xFF; });
}
// vctuxs: x * 2^scale truncated to an unsigned word, saturated to [0, 2^32 - 1]; a NaN gives 0.
void ExpectToUnsigned(VReg& d, const VReg& b, int scale) {
  Elementwise(d, b, [scale](uint32_t x) {
    if (IsNan(x)) return 0u;
    const double v = std::trunc(In(x) * std::ldexp(1.0, scale));
    return v <= 0 ? 0u : v >= 4294967295.0 ? 0xFFFFFFFFu : uint32_t(v);
  });
}
void ExpectVctuxs(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectToUnsigned(c.v3, c.v4, 0);
  ExpectToUnsigned(c.v5, c.v6, 4);
}
void ExpectVcfpuxws128(Ctx& c, const Memory&) {
  EnterVmx(c);
  ExpectToUnsigned(c.v100, c.v101, 9);
}
// vpkd3d128, from the D3D vertex formats, written into element 3 - shift of vD (its halfwords for 3, 4, 5):
// 0 D3DCOLOR (A R G B from w x y z: each the low byte of the element clamped to [3.0, 3.0 + 255 * 2^-22], a NaN to
// 3.0; mask 2 or 3 also clears the next element; mask 3 with shift 3 only clears element 3), 1 two shorts and 4 four
// (3.0 + x, x saturated to +-32767), 2 a 2:10:10:10 word (x, y, z in [-511, 511], w in [0, 3]), 3 two GPU halves and
// 5 four (no denormal, truncated, saturated to the largest, 131008).
uint32_t PackByte(uint32_t f) {
  const float x = std::bit_cast<float>(f), top = std::bit_cast<float>(0x404000FFu);
  return std::bit_cast<uint32_t>(!(x >= 3.0f) ? 3.0f : (x > top ? top : x)) & 0xFF;
}
uint32_t PackShort(uint32_t f) {
  const int64_t x = int64_t(int32_t(f)) - 0x40400000;
  return uint16_t(x > 32767 ? 32767 : x < -32767 ? -32767 : int32_t(x));
}
uint32_t PackField(uint32_t f, uint32_t low, uint32_t high, uint32_t width) {
  const float x = std::bit_cast<float>(f), lo = std::bit_cast<float>(low), hi = std::bit_cast<float>(high);
  return std::bit_cast<uint32_t>(x < lo ? lo : (x > hi ? hi : x)) & width;
}
uint32_t PackHalf(uint32_t f) {
  const uint32_t sign = (f >> 16) & 0x8000u, magnitude = f & 0x7FFFFFFFu;
  if (magnitude >= 0x47FFE000u) return sign | 0x7FFFu;
  const double v = double(std::bit_cast<float>(magnitude));
  if (v < std::ldexp(1.0, -14)) return sign;
  int e = 0;
  const double m = std::frexp(v, &e);
  return sign | (uint32_t(e - 1 + 15) << 10) | uint32_t(std::floor((m * 2 - 1) * 1024));
}
void SetHalf(VReg& d, int half, uint32_t value) {
  SetByte(d, 2 * half, uint8_t(value >> 8));
  SetByte(d, 2 * half + 1, uint8_t(value));
}
void Pack(VReg& d, const VReg& source, int form, int mask, int shift) {
  const VReg b = source;
  const uint32_t x = Word(b, 0), y = Word(b, 1), z = Word(b, 2), w = Word(b, 3);
  if (form == 0) {
    if (mask == 3 && shift == 3) {
      SetWord(d, 3, 0);
      return;
    }
    SetWord(d, 3 - shift, (PackByte(w) << 24) | (PackByte(x) << 16) | (PackByte(y) << 8) | PackByte(z));
    if (mask >= 2 && shift < 3) SetWord(d, 2 - shift, 0);
  } else if (form == 1) {
    SetWord(d, 3 - shift, (PackShort(x) << 16) | PackShort(y));
  } else if (form == 2) {
    SetWord(d, 3 - shift, PackField(x, 0x403FFE01u, 0x404001FFu, 0x3FF) |
                              (PackField(y, 0x403FFE01u, 0x404001FFu, 0x3FF) << 10) |
                              (PackField(z, 0x403FFE01u, 0x404001FFu, 0x3FF) << 20) |
                              (PackField(w, 0x40400000u, 0x40400003u, 0x3) << 30));
  } else {
    const int count = form == 3 ? 2 : 4;
    for (int i = 0; i < count; ++i) {
      const uint32_t value = form == 4 ? PackShort(Word(b, i)) : PackHalf(Word(b, i));
      SetHalf(d, 7 - ((count - 1 - i) + 2 * shift), value);
    }
  }
}
void ExpectVpkd3d128(Ctx& c, const Memory&) {
  EnterVmx(c);
  Pack(c.v80, c.v81, 0, 1, 3);
  Pack(c.v82, c.v83, 0, 2, 1);
  Pack(c.v84, c.v85, 0, 3, 3);
  Pack(c.v86, c.v87, 1, 1, 2);
  Pack(c.v88, c.v89, 2, 1, 0);
}
void ExpectVpkd3d128Halves(Ctx& c, const Memory&) {
  EnterVmx(c);
  Pack(c.v90, c.v91, 3, 1, 3);
  Pack(c.v92, c.v93, 4, 2, 1);
  Pack(c.v94, c.v95, 5, 2, 0);
  Pack(c.v96, c.v96, 5, 2, 2);
  Pack(c.v97, c.v97, 3, 1, 1);
  Pack(c.v98, c.v98, 4, 2, 0);
}
// Xenia's vpkd3d128 instruction test (src/xenia/cpu/ppc/testing/instr_vpkd3d128.s): vB, form, mask, shift and the vD
// it gives from a vD of CDCDCDCD in every element. Mask 2 writes 64 bits at its shift and keeps the rest of vD.
void PackVectors() {
  struct Vector {
    uint32_t source[4];
    int form, mask, shift;
    uint32_t result[4];
  };
  static constexpr Vector kVectors[] = {
      {{0x00000001, 0x00000002, 0x00000003, 0x00000004}, 0, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x00000000}},
      {{0x40800000, 0x40000000, 0xC2F60000, 0x4B3BDF83}, 0, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0xFFFF0000}},
      {{0x40800000, 0x40000000, 0xC2F60000, 0xFFFFFFFF}, 0, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x00FF0000}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x04010203}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 1, 1, {0xCDCDCDCD, 0xCDCDCDCD, 0x04010203, 0xCDCDCDCD}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 1, 2, {0xCDCDCDCD, 0x04010203, 0xCDCDCDCD, 0xCDCDCDCD}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 1, 3, {0x04010203, 0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 2, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0x00000000, 0x04010203}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 2, 1, {0xCDCDCDCD, 0x00000000, 0x04010203, 0xCDCDCDCD}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 2, 2, {0x00000000, 0x04010203, 0xCDCDCDCD, 0xCDCDCDCD}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 2, 3, {0x04010203, 0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 3, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0x00000000, 0x04010203}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 3, 1, {0xCDCDCDCD, 0x00000000, 0x04010203, 0xCDCDCDCD}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 3, 2, {0x00000000, 0x04010203, 0xCDCDCDCD, 0xCDCDCDCD}},
      {{0x40400001, 0x40400002, 0x40400003, 0x40400004}, 0, 3, 3, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x00000000}},
      {{0x43817E00, 0xC37CFC00, 0x42A23EC8, 0x403DB757}, 1, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x7FFF8001}},
      {{0x412FDF00, 0xC09FBE00, 0x42A23EC8, 0x403DB757}, 1, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x7FFF8001}},
      {{0x40407FFF, 0x403F8001, 0x00000000, 0x00000000}, 1, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x7FFF8001}},
      {{0x40404000, 0x403FC000, 0x40400003, 0x403F8001}, 1, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x4000C000}},
      {{0x4040FFFE, 0x403FF333, 0x42A23EC8, 0x403DB757}, 1, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x7FFFF333}},
      {{0x403F8001, 0x403FFFF8, 0x4040007F, 0x40400000}, 4, 2, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0x8001FFF8, 0x007F0000}},
      {{0xB8FF8000, 0xB8FF8000, 0xC04001FF, 0x4E9A5A5A}, 2, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0xE0180601}},
      {{0x42C80000, 0xC2C80000, 0x40400000, 0x3F800000}, 2, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x000805FF}},
      {{0x3F000000, 0xBF000000, 0x3F800000, 0x00000000}, 2, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x20180601}},
      {{0x3FC00000, 0xBFC00000, 0x42A23EC8, 0x403DB757}, 3, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x3E00BE00}},
      {{0x3F000000, 0xBF000000, 0x00000000, 0x00000000}, 3, 1, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0xCDCDCDCD, 0x3800B800}},
      {{0x3FC00000, 0xBFC00000, 0x3FC00000, 0xBFC00000}, 5, 2, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0x3E00BE00, 0x3E00BE00}},
      {{0x3F000000, 0xBF000000, 0x3F800000, 0xBF800000}, 5, 2, 0, {0xCDCDCDCD, 0xCDCDCDCD, 0x3800B800, 0x3C00BC00}},
  };
  for (const Vector& v : kVectors) {
    VReg b, d;
    for (int i = 0; i < 4; ++i) SetWord(b, i, v.source[i]), SetWord(d, i, 0xCDCDCDCDu);
    Pack(d, b, v.form, v.mask, v.shift);
    for (int i = 0; i < 4; ++i) CHECK(Word(d, i) == v.result[i]);
  }
}
uint32_t HalfOf(const VReg& v, int k) { return uint32_t(Byte(v, 2 * k) << 8) | Byte(v, 2 * k + 1); }
template <typename F>
void Halfwise(VReg& d, const VReg& a, const VReg& b, F f) {
  VReg r;
  for (int k = 0; k < 8; ++k) SetHalf(r, k, uint32_t(f(HalfOf(a, k), HalfOf(b, k))) & 0xFFFF);
  d = r;
}
template <typename F>
void Wordwise(VReg& d, const VReg& a, const VReg& b, F f) {
  VReg r;
  for (int i = 0; i < 4; ++i) SetWord(r, i, uint32_t(f(Word(a, i), Word(b, i))));
  d = r;
}
// vaddubm / vadduhm / vadduwm / vsubuhm modulo; vaddubs / vadduws saturated unsigned; vmaxsw signed; vavgsb / vavgsh
// the signed (a + b + 1) >> 1; vcmpgtuh unsigned, all ones where greater.
void ExpectVectorInteger(Ctx& c, const Memory&) {
  Bytewise(c.v1, c.v2, c.v3, [](int a, int b) { return a + b; });
  Halfwise(c.v4, c.v5, c.v6, [](uint32_t a, uint32_t b) { return a + b; });
  Wordwise(c.v7, c.v8, c.v9, [](uint32_t a, uint32_t b) { return a + b; });
  Halfwise(c.v10, c.v11, c.v12, [](uint32_t a, uint32_t b) { return a - b; });
  Bytewise(c.v13, c.v14, c.v15, [](int a, int b) { return std::min(a + b, 255); });
  Wordwise(c.v16, c.v17, c.v18, [](uint32_t a, uint32_t b) { return uint32_t(std::min<uint64_t>(uint64_t(a) + b, 0xFFFFFFFFu)); });
  Wordwise(c.v19, c.v20, c.v21, [](uint32_t a, uint32_t b) { return uint32_t(std::max(int32_t(a), int32_t(b))); });
  Bytewise(c.v22, c.v23, c.v24, [](int a, int b) { return (int(int8_t(a)) + int8_t(b) + 1) >> 1; });
  Halfwise(c.v25, c.v26, c.v27, [](uint32_t a, uint32_t b) { return (int(int16_t(a)) + int16_t(b) + 1) >> 1; });
  Halfwise(c.v28, c.v29, c.v30, [](uint32_t a, uint32_t b) { return a > b ? 0xFFFFu : 0u; });
  Wordwise(c.v31, c.v31, c.v31, [](uint32_t a, uint32_t b) { return a + b; });
}
// vaddsws / vsubshs: each signed element's sum (difference) held within its range.
void ExpectVectorSaturateSigned(Ctx& c, const Memory&) {
  const auto add = [](uint32_t a, uint32_t b) {
    return uint32_t(int32_t(std::clamp<int64_t>(int64_t(int32_t(a)) + int32_t(b), INT32_MIN, INT32_MAX)));
  };
  const auto subtract = [](uint32_t a, uint32_t b) {
    return uint32_t(std::clamp(int(int16_t(a)) - int16_t(b), -32768, 32767)) & 0xFFFFu;
  };
  Wordwise(c.v1, c.v2, c.v3, add);
  Halfwise(c.v4, c.v5, c.v6, subtract);
  Wordwise(c.v7, c.v7, c.v8, add);
  Halfwise(c.v9, c.v10, c.v9, subtract);
}
// lvehx: the manual defines the halfword ea selects only; the translation loads the whole 16-byte block holding it.
void ExpectLvehx(Ctx& c, const Memory& m) {
  c.r6.u64 = 2, c.r7.u64 = 13;
  const uint32_t r4 = uint32_t(c.r4.u64);
  ExpectVectorLoads(c, m, r4 + 2, c.v1);
  ExpectVectorLoads(c, m, r4 + 13, c.v2);
  ExpectVectorLoads(c, m, r4, c.v3);
}
// vmrghb / vmrghh: the high bytes (halfwords) of vA and vB interleaved, vA's first; vmrglb / vmrglh the low ones.
void MergeBytes(VReg& d, const VReg& a, const VReg& b, int first) {
  VReg r;
  for (int j = 0; j < 8; ++j) SetByte(r, 2 * j, Byte(a, first + j)), SetByte(r, 2 * j + 1, Byte(b, first + j));
  d = r;
}
void MergeHalves(VReg& d, const VReg& a, const VReg& b, int first) {
  VReg r;
  for (int k = 0; k < 4; ++k) SetHalf(r, 2 * k, HalfOf(a, first + k)), SetHalf(r, 2 * k + 1, HalfOf(b, first + k));
  d = r;
}
void ExpectVectorMergeBytes(Ctx& c, const Memory&) {
  MergeBytes(c.v1, c.v2, c.v3, 0);
  MergeHalves(c.v4, c.v5, c.v6, 0);
  MergeBytes(c.v7, c.v8, c.v9, 8);
  MergeHalves(c.v10, c.v11, c.v12, 4);
  MergeBytes(c.v13, c.v13, c.v14, 0);
  MergeHalves(c.v15, c.v16, c.v15, 4);
}
// vspltb / vsplth: byte (halfword) uimm of vB in every byte (halfword).
void SplatByte(VReg& d, const VReg& b, int j) {
  const uint8_t x = Byte(b, j);
  for (int i = 0; i < 16; ++i) SetByte(d, i, x);
}
void SplatHalf(VReg& d, const VReg& b, int k) {
  const uint32_t x = HalfOf(b, k);
  for (int i = 0; i < 8; ++i) SetHalf(d, i, x);
}
void ExpectVectorSplatBytes(Ctx& c, const Memory&) {
  SplatByte(c.v1, c.v2, 0);
  SplatByte(c.v3, c.v4, 11);
  SplatHalf(c.v5, c.v6, 0);
  SplatHalf(c.v7, c.v8, 5);
  SplatByte(c.v9, c.v9, 15);
}
// vupkhsb / vupklsb: bytes 0-7 (8-15) of vB sign-extended to halfwords; vupkhsh / vupklsh: halfwords 0-3 (4-7) to
// words. vupkhsb128 / vupklsb128 with vA 96 are the halfword forms, else the byte ones.
void UnpackBytes(VReg& d, const VReg& b, int first) {
  VReg r;
  for (int k = 0; k < 8; ++k) SetHalf(r, k, uint32_t(int32_t(int8_t(Byte(b, first + k)))) & 0xFFFF);
  d = r;
}
void UnpackHalves(VReg& d, const VReg& b, int first) {
  VReg r;
  for (int i = 0; i < 4; ++i) SetWord(r, i, uint32_t(int32_t(int16_t(HalfOf(b, first + i)))));
  d = r;
}
void ExpectVectorUnpack(Ctx& c, const Memory&) {
  UnpackBytes(c.v1, c.v2, 0);
  UnpackBytes(c.v3, c.v4, 8);
  UnpackHalves(c.v5, c.v6, 0);
  UnpackHalves(c.v7, c.v8, 4);
  UnpackHalves(c.v9, c.v9, 0);
  UnpackHalves(c.v64, c.v65, 0);
  UnpackHalves(c.v66, c.v67, 4);
  UnpackBytes(c.v68, c.v69, 0);
  UnpackBytes(c.v70, c.v71, 8);
}
// vsr: the 128 bits of vA shifted right by the low three bits of vB's byte 15.
void ShiftRight(VReg& d, const VReg& a, const VReg& b) {
  const int n = Byte(b, 15) & 7;
  VReg r;
  for (int j = 0; j < 16; ++j) {
    const int high = j > 0 ? Byte(a, j - 1) : 0;
    SetByte(r, j, uint8_t(((high << 8) | Byte(a, j)) >> n));
  }
  d = r;
}
void ExpectVsr(Ctx& c, const Memory&) {
  ShiftRight(c.v1, c.v2, c.v3);
  ShiftRight(c.v4, c.v4, c.v5);
}
// vrfin / vrfiz / vrfip / vrfim: each element rounded to an integral value (nearest even, toward zero, +inf, -inf); a
// NaN quieted, a denormal read as its signed zero.
template <int kMode>
uint32_t RoundIntegral(uint32_t x) {
  if (IsNan(x)) return Quiet(x);
  x = Flushed(x);
  const float f = std::bit_cast<float>(x);
  const float r = kMode == 0 ? std::nearbyint(f) : kMode == 1 ? std::trunc(f) : kMode == 2 ? std::ceil(f) : std::floor(f);
  return std::bit_cast<uint32_t>(r);
}
void ExpectVectorRound(Ctx& c, const Memory&) {
  EnterVmx(c);
  Elementwise(c.v1, c.v2, RoundIntegral<0>);
  Elementwise(c.v3, c.v4, RoundIntegral<1>);
  Elementwise(c.v5, c.v6, RoundIntegral<2>);
  Elementwise(c.v7, c.v8, RoundIntegral<3>);
  Elementwise(c.v70, c.v71, RoundIntegral<0>);
  Elementwise(c.v72, c.v73, RoundIntegral<1>);
  Elementwise(c.v74, c.v75, RoundIntegral<2>);
  Elementwise(c.v76, c.v77, RoundIntegral<3>);
}
// vexptefp: the reference's estimate (ppc_model.h; checked against 2^x by name below); vlogefp: the host's log2f of
// each element under the flush mode (the ISA's is an estimate within 1/32); their special values the ISA's.
void Exponential(VReg& d, const VReg& b) {
  VReg r;
  _mm_store_ps(r.f32, any360::xdk::ppc_model::Vexptefp(_mm_load_ps(b.f32)));
  for (int i = 0; i < 4; ++i) {
    const uint32_t x = Word(b, i);
    if (IsNan(x)) SetWord(r, i, Quiet(x));
    else if (std::bit_cast<float>(x) >= 128) SetWord(r, i, 0x7F800000u);
    else if (std::bit_cast<float>(x) <= -127) SetWord(r, i, 0);
  }
  d = r;
}
uint32_t Logarithm(uint32_t x) {
  if (IsNan(x)) return Quiet(x);
  if ((x & 0x7F800000u) == 0) return 0xFF800000u;
  if (x >> 31) return kDefaultNan;
  return std::bit_cast<uint32_t>(log2f(std::bit_cast<float>(x)));
}
void ExpectVectorEstimates(Ctx& c, const Memory&) {
  EnterVmx(c);
  Exponential(c.v1, c.v2);
  Elementwise(c.v3, c.v4, Logarithm);
  Exponential(c.v80, c.v81);
  Elementwise(c.v82, c.v83, Logarithm);
}
// vpkswss: the words of vA then vB saturated to signed halfwords; vpkuhus128 / vpkuwus128: unsigned halfwords (words)
// saturated to unsigned bytes (halfwords).
void PackSigned(VReg& d, const VReg& a, const VReg& b) {
  VReg r;
  for (int i = 0; i < 8; ++i) {
    const int32_t x = int32_t(Word(i < 4 ? a : b, i & 3));
    SetHalf(r, i, uint32_t(std::clamp(x, -32768, 32767)) & 0xFFFF);
  }
  d = r;
}
void PackUnsignedHalves(VReg& d, const VReg& a, const VReg& b) {
  VReg r;
  for (int j = 0; j < 16; ++j) SetByte(r, j, uint8_t(std::min(HalfOf(j < 8 ? a : b, j & 7), 255u)));
  d = r;
}
void PackUnsignedWords(VReg& d, const VReg& a, const VReg& b) {
  VReg r;
  for (int k = 0; k < 8; ++k) SetHalf(r, k, std::min(Word(k < 4 ? a : b, k & 3), 0xFFFFu));
  d = r;
}
void ExpectVectorPackSaturate(Ctx& c, const Memory&) {
  PackSigned(c.v1, c.v2, c.v3);
  PackSigned(c.v64, c.v65, c.v66);
  PackUnsignedHalves(c.v67, c.v68, c.v69);
  PackUnsignedWords(c.v70, c.v71, c.v72);
  PackSigned(c.v4, c.v4, c.v4);
}
// vpkuhus / vpkuwus and their 128 forms with vD the same register as vA, vB or both: every source element is read
// before vD is written.
void ExpectVectorPackUnsigned(Ctx& c, const Memory&) {
  PackUnsignedHalves(c.v1, c.v2, c.v3);
  PackUnsignedHalves(c.v4, c.v4, c.v5);
  PackUnsignedHalves(c.v6, c.v7, c.v6);
  PackUnsignedHalves(c.v8, c.v8, c.v8);
  PackUnsignedWords(c.v9, c.v10, c.v11);
  PackUnsignedWords(c.v12, c.v12, c.v13);
  PackUnsignedWords(c.v14, c.v15, c.v14);
  PackUnsignedHalves(c.v80, c.v80, c.v81);
  PackUnsignedHalves(c.v82, c.v83, c.v82);
  PackUnsignedWords(c.v84, c.v84, c.v85);
  PackUnsignedWords(c.v86, c.v87, c.v86);
}
// stvehx: the halfword ea selects, at ea rounded down to a halfword.
void ExpectStvehxAt(const Memory& m, uint32_t ea, const VReg& s) {
  ea &= ~1u;
  Store16(m, ea, uint16_t(HalfOf(s, int((ea & 0xF) >> 1))));
}
void ExpectStvehx(Ctx& c, const Memory& m) {
  c.r6.u64 = 2, c.r7.u64 = 13;
  const uint32_t r4 = uint32_t(c.r4.u64);
  ExpectStvehxAt(m, r4 + 2, c.v8);
  ExpectStvehxAt(m, r4 + 13, c.v9);
  ExpectStvehxAt(m, r4, c.v10);
}
void ExpectStvebx(Ctx& c, const Memory& m) {
  c.r6.u64 = 2, c.r7.u64 = 13;
  const uint32_t r4 = uint32_t(c.r4.u64);
  Store8(m, r4 + 2, Byte(c.v8, int((r4 + 2) & 0xF)));
  Store8(m, r4 + 13, Byte(c.v9, int((r4 + 13) & 0xF)));
  Store8(m, r4, Byte(c.v10, int(r4 & 0xF)));
}

// Operand values of the floating-point cases. kSingle and kDouble: frA and frB any edge (kSingle: the values a single
// holds). kFused: zeros, infinity, a NaN and values whose products and sums are exact in a double. kCompare: any edge
// for both.
const double kAnyEdge[] = {0.0, -0.0, 1.5, -2.25, std::numeric_limits<double>::infinity(),
                           -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN(),
                           double(1e-40f), double(3.0e38f), double(1.0f / 3.0f), double(-1e-45f), 1e-300, 1.0 / 3.0,
                           1e308, 4.9e-324};
const double kFusedEdge[] = {0.0, -0.0, 1.5, -2.25, 0.125, 1024.5, -3.0, std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity()};
constexpr int kSingleEdges = 11;
// kIntegerBits: frA's bits an integer (fcfid). kConvert: values around the conversions' limits and halves, 2^63 left
// out (a known difference). kRounding: frA's low word a rounding mode (0-3), frB halves and values that round
// apart under each. kRoot: zeros, infinity, a NaN, denormals, positive and negative values. kSelect: frA's signs,
// zeros and NaN, frC and frB any edge.
const uint64_t kIntegerBitsEdge[] = {0, 1, ~0ull, 1ull << 63, ~0ull >> 1, (1ull << 53) + 1, ~(1ull << 53), 0x80000000u,
                                     0x7FFFFFFFu, 0x0123456789ABCDEFull, 0xFFFFFFFF00000001ull};
const double kConvertEdge[] = {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                               -std::numeric_limits<double>::infinity(), 0.0, -0.0, 0.5, -0.5, 1.5, 2.5, -1.5, -2.5,
                               2147483646.5, 2147483647.0, 2147483647.5, 2147483648.0, -2147483648.0, -2147483648.5,
                               -2147483649.0, 9223372036854774784.0, -9223372036854775808.0, -1.8446744073709552e19,
                               1e300, -1e300, 4.9e-324, 1e-310, 123456.789};
const double kRoundingEdge[] = {2.5, -2.5, 1.5, -1.5, 0.5, -0.5, 2.7, -2.7, 3.0, 2147483646.5, -2147483648.5};
const double kRootEdge[] = {0.0, -0.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN(),
                            4.9e-324, double(1e-40f), 2.0, 0.25, 1e300, double(3.0e38f), 1.0 / 3.0, 1e-300, -1.5,
                            -std::numeric_limits<double>::infinity()};
const double kSelectEdge[] = {0.0, -0.0, -1.5, 1.5, std::numeric_limits<double>::quiet_NaN(),
                              -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), 4.9e-324,
                              -4.9e-324};

struct Case {
  const char* name;
  Translated translated;
  Expected expected;
  enum R4 { kAnyValue, kPointer, kCount } r4;
  enum Floats { kNoFloats, kSingle, kDouble, kFused, kCompare, kIntegerBits, kConvert, kRoot, kSelect,
               kRounding };
  Floats floats = kNoFloats;
  // The vector floating-point operands: at most one of them holds a NaN in each element (in all their elements when
  // nan_once_in_all, with no infinity beside it), so that no operation picks between two NaNs.
  uint8_t vector_operands[4] = {};
  bool nan_once_in_all = false;
};

void OneNanAmong(Ctx& c, const uint8_t (&operands)[4], bool in_all, uint32_t s) {
  for (int group = 0; group < (in_all ? 1 : 4); ++group) {
    uint32_t* nans[16];
    int count = 0;
    for (uint8_t r : operands) {
      if (!r) break;
      for (int lane = 0; lane < 4; ++lane) {
        if ((in_all || lane == group) && IsNan(c.Vr(r).u32[lane])) nans[count++] = &c.Vr(r).u32[lane];
      }
    }
    for (int k = 0; k < count; ++k) {
      if (k != int(s % uint32_t(count ? count : 1))) *nans[k] = std::bit_cast<uint32_t>(2.5f);
    }
    if (in_all && count) {
      for (uint8_t r : operands) {
        if (!r) break;
        for (uint32_t& lane : c.Vr(r).u32) {
          if ((lane & 0x7FFFFFFFu) == 0x7F800000u) lane = std::bit_cast<uint32_t>(-2.5f);
        }
      }
    }
  }
}

void DrawFloats(Ctx& c, Case::Floats floats, uint32_t s) {
  if (floats == Case::kSingle || floats == Case::kDouble) {
    const int edges = floats == Case::kSingle ? kSingleEdges : int(std::size(kAnyEdge));
    c.f1.f64 = kAnyEdge[s % edges];
    c.f2.f64 = kAnyEdge[(s / edges) % edges];
  } else if (floats == Case::kCompare) {
    const int n = int(std::size(kAnyEdge));
    c.f1.f64 = kAnyEdge[s % n];
    c.f2.f64 = kAnyEdge[(s / n) % n];
  } else if (floats == Case::kIntegerBits) {
    c.f1.u64 = kIntegerBitsEdge[s % std::size(kIntegerBitsEdge)];
  } else if (floats == Case::kConvert) {
    c.f1.f64 = kConvertEdge[s % std::size(kConvertEdge)];
  } else if (floats == Case::kRounding) {
    c.f1.u64 = s % 4;
    c.f2.f64 = kRoundingEdge[(s / 4) % std::size(kRoundingEdge)];
  } else if (floats == Case::kRoot) {
    c.f1.f64 = kRootEdge[s % std::size(kRootEdge)];
  } else if (floats == Case::kSelect) {
    const uint32_t n = uint32_t(std::size(kAnyEdge)), k = uint32_t(std::size(kSelectEdge));
    c.f1.f64 = kSelectEdge[s % k];
    c.f2.f64 = kAnyEdge[(s / k) % n];
    c.f3.f64 = kAnyEdge[(s / k / n) % n];
  } else if (floats == Case::kFused) {
    const int n = int(std::size(kFusedEdge));
    c.f1.f64 = kFusedEdge[s % n];
    c.f2.f64 = kFusedEdge[(s / n) % n];
    c.f3.f64 = kFusedEdge[(s / (n * n)) % n];
  }
}

// lmw / stmw: registers first..31, a word each.
void ExpectLmw(Ctx& c, const Memory& m) {
  const uint32_t ea = uint32_t(c.r4.u64 + 1);
  for (int r = 25; r < 32; ++r) c.Gpr(r).u64 = Load32(m, ea + 4 * (r - 25));
}
void ExpectStmw(Ctx& c, const Memory& m) {
  const uint32_t ea = uint32_t(c.r4.u64 - 3);
  for (int r = 25; r < 32; ++r) Store32(m, ea + 4 * (r - 25), c.Gpr(r).u32);
}
// The string forms byte by byte: from the left of the low word, r31 wrapping to r0, a loaded register cleared first.
void LoadString(Ctx& c, const Memory& m, int first, uint32_t ea, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    auto& r = c.Gpr(int((first + i / 4) % 32));
    if (i % 4 == 0) r.u64 = 0;
    r.u64 |= uint64_t(Load8(m, ea + i)) << (24 - 8 * (i % 4));
  }
}
void StoreString(Ctx& c, const Memory& m, int first, uint32_t ea, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i)
    Store8(m, ea + i, uint8_t(c.Gpr(int((first + i / 4) % 32)).u32 >> (24 - 8 * (i % 4))));
}
void ExpectLswi(Ctx& c, const Memory& m) {
  LoadString(c, m, 30, c.r4.u32, 11);
  LoadString(c, m, 10, c.r4.u32, 32);
  LoadString(c, m, 20, c.r4.u32, 1);
}
void ExpectStswi(Ctx& c, const Memory& m) {
  StoreString(c, m, 30, c.r4.u32, 11);
  c.r9.u64 = c.r4.u64 + 65;
  StoreString(c, m, 10, c.r9.u32, 32);
  c.r9.u64 = c.r4.u64 + 129;
  StoreString(c, m, 20, c.r9.u32, 2);
}
// li rN,value; mtxer rN: SO, OV, CA from the word's top bits.
void ExpectCount(Ctx& c, int64_t value) {
  c.r5.s64 = value;
  c.xer.so = (c.r5.u32 >> 31) & 1, c.xer.ov = (c.r5.u32 >> 30) & 1, c.xer.ca = (c.r5.u32 >> 29) & 1;
}
void ExpectLswx(Ctx& c, const Memory& m) {
  c.r6.u64 = 3;
  ExpectCount(c, 0);
  ExpectCount(c, -121);  // 0xFFFFFF87: 7 bytes, SO, OV and CA set
  c.r8.u64 = 0xE0000007u;
  LoadString(c, m, 31, c.r4.u32 + 3, 7);
  ExpectCount(c, 100);
  LoadString(c, m, 7, c.r4.u32 + 3, 100);
}
void ExpectStswx(Ctx& c, const Memory& m) {
  c.r6.u64 = 3;
  ExpectCount(c, 0);
  ExpectCount(c, 7);
  StoreString(c, m, 31, c.r4.u32 + 3, 7);
  ExpectCount(c, 127);
  c.r6.u64 = 41;
  StoreString(c, m, 7, c.r4.u32 + 41, 127);
}
// The FPSCR from 0 in the moves' words: RN written and read, then FX and OX set and cleared by mcrfs.
void ExpectFpscrBits(Ctx& c, const Memory&) {
  c.f1.u64 = 2, c.f2.u64 = 3, c.f3.u64 = 1, c.f4.u64 = 1;
  c.cr1.lt = 0, c.cr1.gt = 0, c.cr1.eq = 0, c.cr1.so = 1;
  c.cr2.lt = 1, c.cr2.gt = 0, c.cr2.eq = 0, c.cr2.so = 1;
  c.cr3.lt = 0, c.cr3.gt = 0, c.cr3.eq = 1, c.cr3.so = 0;
  c.fpscr.storeFromGuest(1);
}
// Summaries, FX on a new exception, mtfsfi and mtfsf by field, mcrfs clearing what it reads.
void ExpectFpscrSticky(Ctx& c, const Memory&) {
  c.f1.u64 = 0xE1000080u, c.f2.u64 = 0x61000080u, c.f3.u64 = 0x80u;
  c.f4.u64 = 0x6F0000F0u, c.f5.u64 = 0xEF0000F0u, c.f6.u64 = 0xEF0001F0u;
  c.cr1.lt = 0, c.cr1.gt = 0, c.cr1.eq = 0, c.cr1.so = 1;
  c.cr2.lt = 1, c.cr2.gt = 1, c.cr2.eq = 1, c.cr2.so = 0;
  c.cr3.lt = 0, c.cr3.gt = 0, c.cr3.eq = 0, c.cr3.so = 0;
  c.fpscr.storeFromGuest(0);
}
// VSCR is NJ at first; mfvscr reads back what mtvscr wrote.
void ExpectVscr(Ctx& c, const Memory&) {
  c.v3.u64[0] = 0x10000, c.v3.u64[1] = 0;
  c.v5.u64[0] = c.v4.u32[0], c.v5.u64[1] = 0;
}

// VRSAVE is 32 bits: mtvrsave keeps rS's low word, mfvrsave clears the high one.
void ExpectVrsave(Ctx& c, const Memory&) { c.r5.u64 = uint32_t(c.r4.u64), c.r7.u64 = uint32_t(c.r6.u64); }

const Case kCases[] = {
    {"addi_li", ANY360_CPU_TRANSLATED(&isa::addi_li), &ExpectAddiLi, Case::kAnyValue},
    {"addis_lis", ANY360_CPU_TRANSLATED(&isa::addis_lis), &ExpectAddisLis, Case::kAnyValue},
    {"lwz", ANY360_CPU_TRANSLATED(&isa::lwz), &ExpectLwz, Case::kPointer},
    {"stw", ANY360_CPU_TRANSLATED(&isa::stw), &ExpectStw, Case::kPointer},
    {"stwu", ANY360_CPU_TRANSLATED(&isa::stwu), &ExpectStwu, Case::kAnyValue},
    {"ld_std", ANY360_CPU_TRANSLATED(&isa::ld_std), &ExpectLdStd, Case::kPointer},
    {"lfs_fmuls_stfs", ANY360_CPU_TRANSLATED(&isa::lfs_fmuls_stfs), &ExpectLfsFmulsStfs, Case::kPointer},
    {"compare", ANY360_CPU_TRANSLATED(&isa::compare), &ExpectCompare, Case::kAnyValue},
    {"rlwinm", ANY360_CPU_TRANSLATED(&isa::rlwinm), &ExpectRlwinm, Case::kAnyValue},
    {"or_mr", ANY360_CPU_TRANSLATED(&isa::or_mr), &ExpectOrMr, Case::kAnyValue},
    {"add", ANY360_CPU_TRANSLATED(&isa::add), &ExpectAdd, Case::kAnyValue},
    {"spr", ANY360_CPU_TRANSLATED(&isa::spr), &ExpectSpr, Case::kAnyValue},
    {"branch", ANY360_CPU_TRANSLATED(&isa::branch), &ExpectBranch, Case::kAnyValue},
    {"bdnz", ANY360_CPU_TRANSLATED(&isa::bdnz), &ExpectCountedLoop, Case::kCount},
    {"beqlr", ANY360_CPU_TRANSLATED(&isa::beqlr), &ExpectBeqlr, Case::kAnyValue},
    {"conditions", ANY360_CPU_TRANSLATED(&isa::conditions), &ExpectConditions, Case::kAnyValue},
    {"bnelr", ANY360_CPU_TRANSLATED(&isa::bnelr), &ExpectConditionalReturn<Eq, false>, Case::kAnyValue},
    {"bltlr", ANY360_CPU_TRANSLATED(&isa::bltlr), &ExpectConditionalReturn<Lt, true>, Case::kAnyValue},
    {"bsolr", ANY360_CPU_TRANSLATED(&isa::bsolr), &ExpectConditionalReturn<So, true>, Case::kAnyValue},
    {"bnslr", ANY360_CPU_TRANSLATED(&isa::bnslr), &ExpectConditionalReturn<So, false>, Case::kAnyValue},
    {"bgelr", ANY360_CPU_TRANSLATED(&isa::bgelr), &ExpectConditionalReturn<Lt, false>, Case::kAnyValue},
    {"bgtlr", ANY360_CPU_TRANSLATED(&isa::bgtlr), &ExpectConditionalReturn<Gt, true>, Case::kAnyValue},
    {"blelr", ANY360_CPU_TRANSLATED(&isa::blelr), &ExpectConditionalReturn<Gt, false>, Case::kAnyValue},
    {"bdz", ANY360_CPU_TRANSLATED(&isa::bdz), &ExpectCountedLoop, Case::kCount},
    {"bdnzf", ANY360_CPU_TRANSLATED(&isa::bdnzf), &ExpectCountAndCondition<false, Eq, false>, Case::kAnyValue},
    {"bdnzt", ANY360_CPU_TRANSLATED(&isa::bdnzt), &ExpectCountAndCondition<false, Lt, true>, Case::kAnyValue},
    {"bdzf", ANY360_CPU_TRANSLATED(&isa::bdzf), &ExpectCountAndCondition<true, Eq, false>, Case::kAnyValue},
    {"bdzlr", ANY360_CPU_TRANSLATED(&isa::bdzlr), &ExpectBdzlr, Case::kAnyValue},
    {"bdnzlr", ANY360_CPU_TRANSLATED(&isa::bdnzlr), &ExpectBdnzlr, Case::kAnyValue},
    {"mtocrf", ANY360_CPU_TRANSLATED(&isa::mtocrf), &ExpectMtocrf, Case::kAnyValue},
    {"bl_self", ANY360_CPU_TRANSLATED(&isa::bl_self), &ExpectBlSelf, Case::kCount},
    {"lbz_lhz_stb_sth", ANY360_CPU_TRANSLATED(&isa::lbz_lhz_stb_sth), &ExpectLbzLhzStbSth, Case::kPointer},
    {"indexed", ANY360_CPU_TRANSLATED(&isa::indexed), &ExpectIndexed, Case::kPointer},
    {"lfd", ANY360_CPU_TRANSLATED(&isa::lfd), &ExpectLfd, Case::kPointer},
    {"stfd", ANY360_CPU_TRANSLATED(&isa::stfd), &ExpectStfd, Case::kPointer, Case::kDouble},
    {"lfsx", ANY360_CPU_TRANSLATED(&isa::lfsx), &ExpectLfsx, Case::kPointer},
    {"stfsx", ANY360_CPU_TRANSLATED(&isa::stfsx), &ExpectStfsx, Case::kPointer, Case::kSingle},
    {"stfs", ANY360_CPU_TRANSLATED(&isa::stfs), &ExpectStfs, Case::kPointer, Case::kSingle},
    {"fmr", ANY360_CPU_TRANSLATED(&isa::fmr), &ExpectFmr, Case::kAnyValue, Case::kDouble},
    {"fneg", ANY360_CPU_TRANSLATED(&isa::fneg), &ExpectFneg, Case::kAnyValue, Case::kDouble},
    {"fabs", ANY360_CPU_TRANSLATED(&isa::fabs), &ExpectFabs, Case::kAnyValue, Case::kDouble},
    {"frsp", ANY360_CPU_TRANSLATED(&isa::frsp), &ExpectFrsp, Case::kAnyValue, Case::kDouble},
    {"fcmpu", ANY360_CPU_TRANSLATED(&isa::fcmpu), &ExpectFcmpu, Case::kAnyValue, Case::kCompare},
    {"fcmpo", ANY360_CPU_TRANSLATED(&isa::fcmpo), &ExpectFcmpu, Case::kAnyValue, Case::kCompare},
    {"fadds", ANY360_CPU_TRANSLATED(&isa::fadds), &ExpectArithmetic<'+', true>, Case::kAnyValue, Case::kSingle},
    {"fsubs", ANY360_CPU_TRANSLATED(&isa::fsubs), &ExpectArithmetic<'-', true>, Case::kAnyValue, Case::kSingle},
    {"fdivs", ANY360_CPU_TRANSLATED(&isa::fdivs), &ExpectArithmetic<'/', true>, Case::kAnyValue, Case::kSingle},
    {"fmuls", ANY360_CPU_TRANSLATED(&isa::fmuls), &ExpectArithmetic<'*', true>, Case::kAnyValue, Case::kSingle},
    {"fadd", ANY360_CPU_TRANSLATED(&isa::fadd), &ExpectArithmetic<'+', false>, Case::kAnyValue, Case::kDouble},
    {"fsub", ANY360_CPU_TRANSLATED(&isa::fsub), &ExpectArithmetic<'-', false>, Case::kAnyValue, Case::kDouble},
    {"fmul", ANY360_CPU_TRANSLATED(&isa::fmul), &ExpectArithmetic<'*', false>, Case::kAnyValue, Case::kDouble},
    {"fdiv", ANY360_CPU_TRANSLATED(&isa::fdiv), &ExpectArithmetic<'/', false>, Case::kAnyValue, Case::kDouble},
    {"fmadds", ANY360_CPU_TRANSLATED(&isa::fmadds), &ExpectFused<0, true>, Case::kAnyValue, Case::kFused},
    {"fmsubs", ANY360_CPU_TRANSLATED(&isa::fmsubs), &ExpectFused<1, true>, Case::kAnyValue, Case::kFused},
    {"fnmsubs", ANY360_CPU_TRANSLATED(&isa::fnmsubs), &ExpectFused<2, true>, Case::kAnyValue, Case::kFused},
    {"fmadd", ANY360_CPU_TRANSLATED(&isa::fmadd), &ExpectFused<0, false>, Case::kAnyValue, Case::kFused},
    {"fmsub", ANY360_CPU_TRANSLATED(&isa::fmsub), &ExpectFused<1, false>, Case::kAnyValue, Case::kFused},
    {"logical_immediate", ANY360_CPU_TRANSLATED(&isa::logical_immediate), &ExpectLogicalImmediate, Case::kAnyValue},
    {"logical", ANY360_CPU_TRANSLATED(&isa::logical), &ExpectLogical, Case::kAnyValue},
    {"arithmetic", ANY360_CPU_TRANSLATED(&isa::arithmetic), &ExpectIntegerArithmetic, Case::kAnyValue},
    {"shifts", ANY360_CPU_TRANSLATED(&isa::shifts), &ExpectShifts, Case::kAnyValue},
    {"rlwimi", ANY360_CPU_TRANSLATED(&isa::rlwimi), &ExpectRlwimi, Case::kAnyValue},
    {"multiply_carry", ANY360_CPU_TRANSLATED(&isa::multiply_carry), &ExpectMultiplyCarry, Case::kAnyValue},
    {"addze", ANY360_CPU_TRANSLATED(&isa::addze), &ExpectAddze, Case::kAnyValue},
    {"rotate64", ANY360_CPU_TRANSLATED(&isa::rotate64), &ExpectRotate64, Case::kAnyValue},
    {"no_effect", ANY360_CPU_TRANSLATED(&isa::no_effect), &ExpectNoEffect, Case::kAnyValue},
    {"bctrl", ANY360_CPU_TRANSLATED(&isa::bctrl), &ExpectBctrl, Case::kAnyValue},
    {"msr", ANY360_CPU_TRANSLATED(&isa::msr), &ExpectMsr, Case::kAnyValue},
    {"mtmsrd_mask", ANY360_CPU_TRANSLATED(&isa::mtmsrd_mask), &ExpectMtmsrdMask, Case::kAnyValue},
    {"msr_nested", ANY360_CPU_TRANSLATED(&isa::msr_nested), &ExpectMsrNested, Case::kAnyValue},
    {"msr_disable", ANY360_CPU_TRANSLATED(&isa::msr_disable), &ExpectMsrDisable, Case::kAnyValue},
    {"msr_read", ANY360_CPU_TRANSLATED(&isa::msr_read), &ExpectMsrRead, Case::kAnyValue},
    {"timebase", ANY360_CPU_TRANSLATED(&isa::timebase), &ExpectTimebase, Case::kAnyValue},
    {"trap_immediate", ANY360_CPU_TRANSLATED(&isa::trap_immediate), &ExpectTrapImmediate, Case::kAnyValue},
    {"trap_other", ANY360_CPU_TRANSLATED(&isa::trap_other), &ExpectTrapOther, Case::kAnyValue},
    {"trap_register", ANY360_CPU_TRANSLATED(&isa::trap_register), &ExpectTrapRegister, Case::kAnyValue},
    {"imports", ANY360_CPU_TRANSLATED(&isa::imports), &ExpectImports, Case::kAnyValue},
    {"bctr_words", ANY360_CPU_TRANSLATED(&isa::bctr_words), &ExpectBctrWords, Case::kAnyValue},
    {"bctr_bytes", ANY360_CPU_TRANSLATED(&isa::bctr_bytes), &ExpectBctrBytes, Case::kAnyValue},
    {"bctr_tail", ANY360_CPU_TRANSLATED(&isa::bctr_tail), &ExpectBctrTail, Case::kAnyValue},
    {"bnectr", ANY360_CPU_TRANSLATED(&isa::bnectr), &ExpectBnectr, Case::kAnyValue},
    {"blrl", ANY360_CPU_TRANSLATED(&isa::blrl), &ExpectBlrl, Case::kAnyValue},
    {"update_loads", ANY360_CPU_TRANSLATED(&isa::update_loads), &ExpectUpdateLoads, Case::kPointer},
    {"update_stores", ANY360_CPU_TRANSLATED(&isa::update_stores), &ExpectUpdateStores, Case::kPointer},
    {"update_indexed", ANY360_CPU_TRANSLATED(&isa::update_indexed), &ExpectUpdateIndexed, Case::kPointer},
    {"algebraic", ANY360_CPU_TRANSLATED(&isa::algebraic), &ExpectAlgebraic, Case::kPointer},
    {"byte_reverse", ANY360_CPU_TRANSLATED(&isa::byte_reverse), &ExpectByteReverse, Case::kPointer},
    {"reservation", ANY360_CPU_TRANSLATED(&isa::reservation), &ExpectReservation, Case::kPointer},
    {"lockfree_add", ANY360_CPU_TRANSLATED(&isa::lockfree_add), &ExpectLockFreeAdd, Case::kPointer},
    {"lockfree_cas", ANY360_CPU_TRANSLATED(&isa::lockfree_cas), &ExpectLockFreeCas, Case::kPointer},
    {"lockfree_cas_hit", ANY360_CPU_TRANSLATED(&isa::lockfree_cas_hit), &ExpectLockFreeCasHit, Case::kPointer},
    {"locked_store", ANY360_CPU_TRANSLATED(&isa::locked_store), &ExpectLockedStore, Case::kPointer},
    {"entered_section", ANY360_CPU_TRANSLATED(&isa::entered_section), &ExpectEnteredSection, Case::kPointer},
    {"cache_zero", ANY360_CPU_TRANSLATED(&isa::cache_zero), &ExpectCacheZero, Case::kPointer},
    {"cache_hints", ANY360_CPU_TRANSLATED(&isa::cache_hints), &ExpectCacheHints, Case::kAnyValue},
    {"or_hints", ANY360_CPU_TRANSLATED(&isa::or_hints), &ExpectOrHints, Case::kAnyValue},
    {"logical_rest", ANY360_CPU_TRANSLATED(&isa::logical_rest), &ExpectLogicalRest, Case::kAnyValue},
    {"shift64", ANY360_CPU_TRANSLATED(&isa::shift64), &ExpectShift64, Case::kAnyValue},
    {"shift_algebraic", ANY360_CPU_TRANSLATED(&isa::shift_algebraic), &ExpectShiftAlgebraic, Case::kAnyValue},
    {"sraw_ca", ANY360_CPU_TRANSLATED(&isa::sraw_ca), &ExpectSrawCa, Case::kAnyValue},
    {"srad_ca", ANY360_CPU_TRANSLATED(&isa::srad_ca), &ExpectSradCa, Case::kAnyValue},
    {"sradi", ANY360_CPU_TRANSLATED(&isa::sradi), &ExpectSradi, Case::kAnyValue},
    {"count_rotate", ANY360_CPU_TRANSLATED(&isa::count_rotate), &ExpectCountRotate, Case::kAnyValue},
    {"carry_rest", ANY360_CPU_TRANSLATED(&isa::carry_rest), &ExpectCarryRest, Case::kAnyValue},
    {"multiply_high", ANY360_CPU_TRANSLATED(&isa::multiply_high), &ExpectMultiplyHigh, Case::kAnyValue},
    {"divide", ANY360_CPU_TRANSLATED(&isa::divide), &ExpectDivide, Case::kAnyValue},
    {"cr_logic", ANY360_CPU_TRANSLATED(&isa::cr_logic), &ExpectCrLogic, Case::kAnyValue},
    {"cr_moves", ANY360_CPU_TRANSLATED(&isa::cr_moves), &ExpectCrMoves, Case::kAnyValue},
    {"renamed_forms", ANY360_CPU_TRANSLATED(&isa::renamed_forms), &ExpectRenamedForms, Case::kAnyValue},
    {"lfsu", ANY360_CPU_TRANSLATED(&isa::lfsu), &ExpectLfsu, Case::kPointer},
    {"lfdu", ANY360_CPU_TRANSLATED(&isa::lfdu), &ExpectLfdu, Case::kPointer},
    {"stfsu", ANY360_CPU_TRANSLATED(&isa::stfsu), &ExpectStfsu, Case::kPointer, Case::kSingle},
    {"stfdu", ANY360_CPU_TRANSLATED(&isa::stfdu), &ExpectStfdu, Case::kPointer, Case::kDouble},
    {"lfsux", ANY360_CPU_TRANSLATED(&isa::lfsux), &ExpectLfsux, Case::kPointer},
    {"lfdux", ANY360_CPU_TRANSLATED(&isa::lfdux), &ExpectLfdux, Case::kPointer},
    {"stfsux", ANY360_CPU_TRANSLATED(&isa::stfsux), &ExpectStfsux, Case::kPointer, Case::kSingle},
    {"stfdux", ANY360_CPU_TRANSLATED(&isa::stfdux), &ExpectStfdux, Case::kPointer, Case::kDouble},
    {"lfdx", ANY360_CPU_TRANSLATED(&isa::lfdx), &ExpectLfdx, Case::kPointer},
    {"stfdx", ANY360_CPU_TRANSLATED(&isa::stfdx), &ExpectStfdx, Case::kPointer, Case::kDouble},
    {"stfiwx", ANY360_CPU_TRANSLATED(&isa::stfiwx), &ExpectStfiwx, Case::kPointer, Case::kIntegerBits},
    {"fcfid", ANY360_CPU_TRANSLATED(&isa::fcfid), &ExpectFcfid, Case::kAnyValue, Case::kIntegerBits},
    {"fctiw", ANY360_CPU_TRANSLATED(&isa::fctiw), &ExpectConvertWord<false>, Case::kAnyValue, Case::kConvert},
    {"fctiwz", ANY360_CPU_TRANSLATED(&isa::fctiwz), &ExpectConvertWord<true>, Case::kAnyValue, Case::kConvert},
    {"fctid", ANY360_CPU_TRANSLATED(&isa::fctid), &ExpectConvertDouble<false>, Case::kAnyValue, Case::kConvert},
    {"fctidz", ANY360_CPU_TRANSLATED(&isa::fctidz), &ExpectConvertDouble<true>, Case::kAnyValue, Case::kConvert},
    {"fsqrt", ANY360_CPU_TRANSLATED(&isa::fsqrt), &ExpectSquareRoot<false>, Case::kAnyValue, Case::kRoot},
    {"fsqrts", ANY360_CPU_TRANSLATED(&isa::fsqrts), &ExpectSquareRoot<true>, Case::kAnyValue, Case::kRoot},
    {"fres", ANY360_CPU_TRANSLATED(&isa::fres), &ExpectFres, Case::kAnyValue, Case::kRoot},
    {"frsqrte", ANY360_CPU_TRANSLATED(&isa::frsqrte), &ExpectFrsqrte, Case::kAnyValue, Case::kRoot},
    {"fsel", ANY360_CPU_TRANSLATED(&isa::fsel), &ExpectFsel, Case::kAnyValue, Case::kSelect},
    {"fnabs", ANY360_CPU_TRANSLATED(&isa::fnabs), &ExpectFnabs, Case::kAnyValue, Case::kDouble},
    {"fnmadd", ANY360_CPU_TRANSLATED(&isa::fnmadd), &ExpectFused<3, false>, Case::kAnyValue, Case::kFused},
    {"fnmadds", ANY360_CPU_TRANSLATED(&isa::fnmadds), &ExpectFused<3, true>, Case::kAnyValue, Case::kFused},
    {"fnmsub", ANY360_CPU_TRANSLATED(&isa::fnmsub), &ExpectFused<2, false>, Case::kAnyValue, Case::kFused},
    {"lvx_stvx", ANY360_CPU_TRANSLATED(&isa::lvx_stvx), &ExpectLvxStvx, Case::kPointer},
    {"lvx128_stvx128", ANY360_CPU_TRANSLATED(&isa::lvx128_stvx128), &ExpectLvx128Stvx128, Case::kPointer},
    {"lvlx_lvrx", ANY360_CPU_TRANSLATED(&isa::lvlx_lvrx), &ExpectLvlxLvrx, Case::kPointer},
    {"stvewx_stvlx", ANY360_CPU_TRANSLATED(&isa::stvewx_stvlx), &ExpectStvewxStvlx, Case::kPointer},
    {"vaddfp", ANY360_CPU_TRANSLATED(&isa::vaddfp), &ExpectVaddfp, Case::kAnyValue, Case::kNoFloats, {11, 12, 13, 14}},
    {"vaddfp128", ANY360_CPU_TRANSLATED(&isa::vaddfp128), &ExpectVaddfp128, Case::kAnyValue, Case::kNoFloats, {65, 100}},
    {"vsubfp", ANY360_CPU_TRANSLATED(&isa::vsubfp), &ExpectVsubfp, Case::kAnyValue, Case::kNoFloats, {16, 17}},
    {"vsubfp128", ANY360_CPU_TRANSLATED(&isa::vsubfp128), &ExpectVsubfp128, Case::kAnyValue, Case::kNoFloats, {68, 127}},
    {"vmulfp128", ANY360_CPU_TRANSLATED(&isa::vmulfp128), &ExpectVmulfp128, Case::kAnyValue, Case::kNoFloats, {70, 71, 3, 99}},
    {"vmaddfp", ANY360_CPU_TRANSLATED(&isa::vmaddfp), &ExpectVmaddfp, Case::kAnyValue, Case::kNoFloats, {19, 20, 21}},
    {"vmaddfp128", ANY360_CPU_TRANSLATED(&isa::vmaddfp128), &ExpectVmaddfp128, Case::kAnyValue, Case::kNoFloats, {73, 74, 72}},
    {"vmaddcfp128", ANY360_CPU_TRANSLATED(&isa::vmaddcfp128), &ExpectVmaddcfp128, Case::kAnyValue, Case::kNoFloats, {76, 75, 77}},
    {"vnmsubfp", ANY360_CPU_TRANSLATED(&isa::vnmsubfp), &ExpectVnmsubfp, Case::kAnyValue, Case::kNoFloats, {23, 24, 25}},
    {"vnmsubfp128", ANY360_CPU_TRANSLATED(&isa::vnmsubfp128), &ExpectVnmsubfp128, Case::kAnyValue, Case::kNoFloats, {79, 80, 78}},
    {"vmsum3fp128", ANY360_CPU_TRANSLATED(&isa::vmsum3fp128), &ExpectVmsum3fp128, Case::kAnyValue, Case::kNoFloats, {82, 83}, true},
    {"vmsum4fp128", ANY360_CPU_TRANSLATED(&isa::vmsum4fp128), &ExpectVmsum4fp128, Case::kAnyValue, Case::kNoFloats, {85, 86, 87}, true},
    {"vcfsx", ANY360_CPU_TRANSLATED(&isa::vcfsx), &ExpectVcfsx, Case::kAnyValue},
    {"vcsxwfp128", ANY360_CPU_TRANSLATED(&isa::vcsxwfp128), &ExpectVcsxwfp128, Case::kAnyValue},
    {"flush_switch", ANY360_CPU_TRANSLATED(&isa::flush_switch), &ExpectFlushSwitch, Case::kAnyValue, Case::kNoFloats, {2, 3}},
    {"vector_logical", ANY360_CPU_TRANSLATED(&isa::vector_logical), &ExpectVectorLogical, Case::kAnyValue},
    {"vector_permute", ANY360_CPU_TRANSLATED(&isa::vector_permute), &ExpectVectorPermute, Case::kAnyValue},
    {"rounding", ANY360_CPU_TRANSLATED(&isa::rounding), &ExpectRounding, Case::kAnyValue, Case::kRounding},
    {"stream_hints", ANY360_CPU_TRANSLATED(&isa::stream_hints), &ExpectStreamHints, Case::kPointer},
    {"vmx128_lru", ANY360_CPU_TRANSLATED(&isa::vmx128_lru), &ExpectVmx128Lru, Case::kPointer},
    {"lvsl_lvsr", ANY360_CPU_TRANSLATED(&isa::lvsl_lvsr), &ExpectLvslLvsr, Case::kPointer},
    {"stvrx", ANY360_CPU_TRANSLATED(&isa::stvrx), &ExpectStvrx, Case::kPointer},
    {"store_partial_shifts", ANY360_CPU_TRANSLATED(&isa::store_partial_shifts), &ExpectStorePartialShifts, Case::kPointer},
    {"vsplti", ANY360_CPU_TRANSLATED(&isa::vsplti), &ExpectVsplti, Case::kAnyValue},
    {"vrefp", ANY360_CPU_TRANSLATED(&isa::vrefp), &ExpectVrefp, Case::kAnyValue},
    {"vrefp128", ANY360_CPU_TRANSLATED(&isa::vrefp128), &ExpectVrefp128, Case::kAnyValue},
    {"vrsqrtefp", ANY360_CPU_TRANSLATED(&isa::vrsqrtefp), &ExpectVrsqrtefp, Case::kAnyValue},
    {"vrsqrtefp128", ANY360_CPU_TRANSLATED(&isa::vrsqrtefp128), &ExpectVrsqrtefp128, Case::kAnyValue},
    {"vmaxfp", ANY360_CPU_TRANSLATED(&isa::vmaxfp), &ExpectVmaxfp, Case::kAnyValue},
    {"vminfp", ANY360_CPU_TRANSLATED(&isa::vminfp), &ExpectVminfp, Case::kAnyValue},
    {"vmaxfp128", ANY360_CPU_TRANSLATED(&isa::vmaxfp128), &ExpectVmaxfp128, Case::kAnyValue},
    {"vminfp128", ANY360_CPU_TRANSLATED(&isa::vminfp128), &ExpectVminfp128, Case::kAnyValue},
    {"half_shift", ANY360_CPU_TRANSLATED(&isa::half_shift), &ExpectHalfShift, Case::kAnyValue},
    {"vector_shifts", ANY360_CPU_TRANSLATED(&isa::vector_shifts), &ExpectVectorShifts, Case::kAnyValue},
    {"vcfux", ANY360_CPU_TRANSLATED(&isa::vcfux), &ExpectVcfux, Case::kAnyValue},
    {"vcuxwfp128", ANY360_CPU_TRANSLATED(&isa::vcuxwfp128), &ExpectVcuxwfp128, Case::kAnyValue},
    {"vctsxs", ANY360_CPU_TRANSLATED(&isa::vctsxs), &ExpectVctsxs, Case::kAnyValue},
    {"vcfpsxws128", ANY360_CPU_TRANSLATED(&isa::vcfpsxws128), &ExpectVcfpsxws128, Case::kAnyValue},
    {"vupkd3d128", ANY360_CPU_TRANSLATED(&isa::vupkd3d128), &ExpectVupkd3d128, Case::kAnyValue},
    {"mmio", ANY360_CPU_TRANSLATED(&isa::mmio), &ExpectMmio, Case::kPointer},
    {"shared_failure", ANY360_CPU_TRANSLATED(&isa::shared_failure), &ExpectSharedFailure, Case::kPointer},
    {"shared_failure_hit", ANY360_CPU_TRANSLATED(&isa::shared_failure_hit), &ExpectSharedFailureHit, Case::kPointer},
    {"setjmp_longjmp", ANY360_CPU_TRANSLATED(&isa::setjmp_longjmp), &ExpectSetJmpLongJmp<7>, Case::kPointer},
    {"setjmp_longjmp_zero", ANY360_CPU_TRANSLATED(&isa::setjmp_longjmp_zero), &ExpectSetJmpLongJmp<0>, Case::kPointer},
    {"vcmpeqfp", ANY360_CPU_TRANSLATED(&isa::vcmpeqfp), &ExpectVcmpeqfp, Case::kAnyValue},
    {"vcmpeqfp_record", ANY360_CPU_TRANSLATED(&isa::vcmpeqfp_record), &ExpectVcmpeqfpRecord, Case::kAnyValue},
    {"vcmpgefp", ANY360_CPU_TRANSLATED(&isa::vcmpgefp), &ExpectVcmpgefp, Case::kAnyValue},
    {"vcmpgtfp", ANY360_CPU_TRANSLATED(&isa::vcmpgtfp), &ExpectVcmpgtfp, Case::kAnyValue},
    {"vcmpbfp", ANY360_CPU_TRANSLATED(&isa::vcmpbfp), &ExpectVcmpbfp, Case::kAnyValue},
    {"vcmpequw", ANY360_CPU_TRANSLATED(&isa::vcmpequw), &ExpectVcmpequw, Case::kAnyValue},
    {"vcmpeqfp128", ANY360_CPU_TRANSLATED(&isa::vcmpeqfp128), &ExpectVcmpeqfp128, Case::kAnyValue},
    {"vcmpgefp128", ANY360_CPU_TRANSLATED(&isa::vcmpgefp128), &ExpectVcmpgefp128, Case::kAnyValue},
    {"vcmpgtfp128", ANY360_CPU_TRANSLATED(&isa::vcmpgtfp128), &ExpectVcmpgtfp128, Case::kAnyValue},
    {"vcmpbfp128", ANY360_CPU_TRANSLATED(&isa::vcmpbfp128), &ExpectVcmpbfp128, Case::kAnyValue},
    {"vslb", ANY360_CPU_TRANSLATED(&isa::vslb), &ExpectVslb, Case::kAnyValue},
    {"vctuxs", ANY360_CPU_TRANSLATED(&isa::vctuxs), &ExpectVctuxs, Case::kAnyValue},
    {"vcfpuxws128", ANY360_CPU_TRANSLATED(&isa::vcfpuxws128), &ExpectVcfpuxws128, Case::kAnyValue},
    {"vpkd3d128", ANY360_CPU_TRANSLATED(&isa::vpkd3d128), &ExpectVpkd3d128, Case::kAnyValue},
    {"vpkd3d128_halves", ANY360_CPU_TRANSLATED(&isa::vpkd3d128_halves), &ExpectVpkd3d128Halves, Case::kAnyValue},
    {"vector_integer", ANY360_CPU_TRANSLATED(&isa::vector_integer), &ExpectVectorInteger, Case::kAnyValue},
    {"vector_saturate_signed", ANY360_CPU_TRANSLATED(&isa::vector_saturate_signed), &ExpectVectorSaturateSigned,
     Case::kAnyValue},
    {"lvehx", ANY360_CPU_TRANSLATED(&isa::lvehx), &ExpectLvehx, Case::kPointer},
    {"vector_merge_bytes", ANY360_CPU_TRANSLATED(&isa::vector_merge_bytes), &ExpectVectorMergeBytes, Case::kAnyValue},
    {"vector_splat_bytes", ANY360_CPU_TRANSLATED(&isa::vector_splat_bytes), &ExpectVectorSplatBytes, Case::kAnyValue},
    {"vector_unpack", ANY360_CPU_TRANSLATED(&isa::vector_unpack), &ExpectVectorUnpack, Case::kAnyValue},
    {"vsr", ANY360_CPU_TRANSLATED(&isa::vsr), &ExpectVsr, Case::kAnyValue},
    {"vector_round", ANY360_CPU_TRANSLATED(&isa::vector_round), &ExpectVectorRound, Case::kAnyValue},
    {"vector_estimates", ANY360_CPU_TRANSLATED(&isa::vector_estimates), &ExpectVectorEstimates, Case::kAnyValue},
    {"vector_pack_saturate", ANY360_CPU_TRANSLATED(&isa::vector_pack_saturate), &ExpectVectorPackSaturate,
     Case::kAnyValue},
    {"vector_pack_unsigned", ANY360_CPU_TRANSLATED(&isa::vector_pack_unsigned), &ExpectVectorPackUnsigned,
     Case::kAnyValue},
    {"stvehx", ANY360_CPU_TRANSLATED(&isa::stvehx), &ExpectStvehx, Case::kPointer},
    {"stvebx", ANY360_CPU_TRANSLATED(&isa::stvebx), &ExpectStvebx, Case::kPointer},
    {"lmw", ANY360_CPU_TRANSLATED(&isa::lmw), &ExpectLmw, Case::kPointer},
    {"stmw", ANY360_CPU_TRANSLATED(&isa::stmw), &ExpectStmw, Case::kPointer},
    {"lswi", ANY360_CPU_TRANSLATED(&isa::lswi), &ExpectLswi, Case::kPointer},
    {"stswi", ANY360_CPU_TRANSLATED(&isa::stswi), &ExpectStswi, Case::kPointer},
    {"lswx", ANY360_CPU_TRANSLATED(&isa::lswx), &ExpectLswx, Case::kPointer},
    {"stswx", ANY360_CPU_TRANSLATED(&isa::stswx), &ExpectStswx, Case::kPointer},
    {"fpscr_bits", ANY360_CPU_TRANSLATED(&isa::fpscr_bits), &ExpectFpscrBits, Case::kAnyValue},
    {"vscr", ANY360_CPU_TRANSLATED(&isa::vscr), &ExpectVscr, Case::kAnyValue},
    {"branch_bc", ANY360_CPU_TRANSLATED(&isa::branch_bc), &Expect_branch_bc, Case::kCount},
    {"branch_bcl", ANY360_CPU_TRANSLATED(&isa::branch_bcl), &Expect_branch_bcl, Case::kCount},
    {"branch_bcla", ANY360_CPU_TRANSLATED(&isa::branch_bcla), &Expect_branch_bcla, Case::kCount},
    {"branch_bclrl", ANY360_CPU_TRANSLATED(&isa::branch_bclrl), &Expect_branch_bclrl, Case::kCount},
    {"branch_bcctrl", ANY360_CPU_TRANSLATED(&isa::branch_bcctrl), &Expect_branch_bcctrl, Case::kCount},
    {"branch_bclr_0", ANY360_CPU_TRANSLATED(&isa::branch_bclr_0), &Expect_branch_bclr_0, Case::kCount},
    {"branch_bclr_1", ANY360_CPU_TRANSLATED(&isa::branch_bclr_1), &Expect_branch_bclr_1, Case::kCount},
    {"branch_bclr_2", ANY360_CPU_TRANSLATED(&isa::branch_bclr_2), &Expect_branch_bclr_2, Case::kCount},
    {"branch_bcctr_0", ANY360_CPU_TRANSLATED(&isa::branch_bcctr_0), &Expect_branch_bcctr_0, Case::kCount},
    {"branch_bcctr_1", ANY360_CPU_TRANSLATED(&isa::branch_bcctr_1), &Expect_branch_bcctr_1, Case::kCount},
    {"branch_bcctr_2", ANY360_CPU_TRANSLATED(&isa::branch_bcctr_2), &Expect_branch_bcctr_2, Case::kCount},
    {"branch_bca_0", ANY360_CPU_TRANSLATED(&isa::branch_bca_0), &Expect_branch_bca_0, Case::kCount},
    {"branch_bca_1", ANY360_CPU_TRANSLATED(&isa::branch_bca_1), &Expect_branch_bca_1, Case::kCount},
    {"branch_bca_2", ANY360_CPU_TRANSLATED(&isa::branch_bca_2), &Expect_branch_bca_2, Case::kCount},
    {"branch_bca_3", ANY360_CPU_TRANSLATED(&isa::branch_bca_3), &Expect_branch_bca_3, Case::kCount},
    {"branch_tail_0", ANY360_CPU_TRANSLATED(&isa::branch_tail_0), &Expect_branch_tail_0, Case::kCount},
    {"branch_tail_1", ANY360_CPU_TRANSLATED(&isa::branch_tail_1), &Expect_branch_tail_1, Case::kCount},
    {"branch_tail_2", ANY360_CPU_TRANSLATED(&isa::branch_tail_2), &Expect_branch_tail_2, Case::kCount},
    {"branch_ba", ANY360_CPU_TRANSLATED(&isa::branch_ba), &Expect_branch_ba, Case::kCount},
    {"branch_next", ANY360_CPU_TRANSLATED(&isa::branch_next), &Expect_branch_next, Case::kCount},
    {"branch_bla", ANY360_CPU_TRANSLATED(&isa::branch_bla), &Expect_branch_bla, Case::kCount},
    {"fpscr_sticky", ANY360_CPU_TRANSLATED(&isa::fpscr_sticky), &ExpectFpscrSticky, Case::kAnyValue},
    {"vrsave", ANY360_CPU_TRANSLATED(&isa::vrsave), &ExpectVrsave, Case::kAnyValue},
    {"block_hints", ANY360_CPU_TRANSLATED(&isa::block_hints), &ExpectBlockHints, Case::kPointer},
    {"lvlxl_lvrxl", ANY360_CPU_TRANSLATED(&isa::lvlxl_lvrxl), &ExpectLvlxLvrx, Case::kPointer},
    {"stvrxl", ANY360_CPU_TRANSLATED(&isa::stvrxl), &ExpectStvrx, Case::kPointer},
    {"store_partial_shifts_lru", ANY360_CPU_TRANSLATED(&isa::store_partial_shifts_lru), &ExpectStorePartialShifts, Case::kPointer},
};

uint64_t Bits(double x) { return std::bit_cast<uint64_t>(x); }

// Where the titles' recompilation, and so the translation, differs from the ISA: each checked against the
// recompilation's value, the ISA's printed beside it.
void KnownDifferences(const Memory& m) {
  ResetStatus();
  Ctx c;
  c.fpscr.csr = _mm_getcsr();
  c.f1.f64 = 641.0, c.f2.f64 = std::ldexp(6700417.0, -56), c.f3.f64 = 1.0;
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::fmadds)(x, m); }, c);
  const uint32_t single = std::bit_cast<uint32_t>(float(c.f4.f64));
  CHECK(single == 0x3F800001u);
  std::printf("cpu_isa_tests: fmadds 641 * 6700417 * 2^-56 + 1: %08X, rounded once as the console does "
              "(ReXGlue, rounded to double first: %08X)\n", single, 0x3F800000u);
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  volatile double infinity = std::numeric_limits<double>::infinity();
  c.f1.f64 = infinity, c.f2.f64 = -infinity;
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::fadd)(x, m); }, c);
  CHECK(Bits(c.f3.f64) == 0x7FF8000000000000ull);
  std::printf("cpu_isa_tests: fadd inf + -inf: %016llX, the console's (ReXGlue the host's %016llX)\n",
              (unsigned long long)Bits(c.f3.f64), 0xFFF8000000000000ull);
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  c.r4.u64 = kWindow + 0x800, c.f1.f64 = 1.0 / 3.0;
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::stfs)(x, m); }, c);
  const uint32_t stored = Load32(m, kWindow + 0x800 + 40);
  const uint64_t f = Bits(1.0 / 3.0);
  const uint32_t truncated = uint32_t((f >> 32) & 0xC0000000u) | uint32_t((f >> 29) & 0x3FFFFFFFu);
  CHECK(stored == truncated);
  {
    Ctx n;
    n.fpscr.csr = _mm_getcsr();
    volatile uint64_t nan_a = 0x7FF8000020000000ull, nan_b = 0xFFF8000040000000ull;
    n.f1.u64 = nan_a, n.f2.u64 = nan_b;
    RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::fmuls)(x, m); }, n);
    const uint64_t isa_choice = std::bit_cast<uint64_t>(double(std::bit_cast<float>(
        uint32_t(((nan_a >> 32) & 0x80000000u) | 0x7FC00000u | ((nan_a >> 29) & 0x003FFFFFu)))));
    CHECK(n.f3.u64 == isa_choice);
    std::printf("cpu_isa_tests: fmuls of two NaNs, frA %016llX and frC %016llX: %016llX, frA's as the console "
                "(%016llX; ReXGlue the host compiler's operand order)\n", (unsigned long long)nan_a, (unsigned long long)nan_b,
                (unsigned long long)n.f3.u64, (unsigned long long)isa_choice);
  }
  std::printf("cpu_isa_tests: stfs of the double 1/3: %08X, truncated as the console does (ReXGlue, rounded: %08X)\n",
              stored, std::bit_cast<uint32_t>(float(1.0 / 3.0)));
  c = Ctx{};
  c.msr = 0, c.r4.u64 = 0xFFFFFFFFu;
  ResetHooks(0);
  ANY360_CPU_TRANSLATED(&isa::mtmsrd_mask)(c, m);
  CHECK(c.msr == 0x8020u);
  CHECK(g_lock_depth == -1);
  std::printf("cpu_isa_tests: mtmsrd r4,1 of 0xFFFFFFFF: msr %X (EE and IR) and the global lock released (any register "
              "but r13), the ISA %X (EE and RI), the lock's state not an MSR bit\n",
              c.msr, 0x8002u);
  {
    // A section held by one thread does not show in another's msr, and nesting restores what each level read.
    Ctx holder{}, other{};
    holder.msr = other.msr = 0x200A000, holder.r13.u64 = 0x8000;
    ResetHooks(0);
    ANY360_CPU_TRANSLATED(&isa::msr_disable)(holder, m);
    std::thread([&] { ANY360_CPU_TRANSLATED(&isa::msr_read)(other, m); }).join();
    CHECK(g_lock_depth == 1 && g_hook_counts.lock_checks == 0);
    CHECK((holder.msr & 0x8000u) == 0 && other.r3.u64 == 0x8000u);
    Ctx nested{};
    nested.msr = 0x200A000, nested.r13.u64 = 0x8000;
    ResetHooks(0);
    ANY360_CPU_TRANSLATED(&isa::msr_nested)(nested, m);
    CHECK(nested.r3.u64 == 0x8000u && nested.r5.u64 == 0 && nested.r6.u64 == 0);
    CHECK(nested.r7.u64 == 0 && nested.r8.u64 == 0x8000u && nested.msr == 0x200A000u && g_lock_depth == 0);
  }
  {
    // An interrupt callback, as the host enters one: mfmsr reads EE clear, and the thread's msr comes back, also when
    // the call fails.
    Ctx callback{};
    callback.msr = 0x200A000, callback.r3.u64 = 1;
    ResetHooks(0);
    {
      const any360::xdk::InterruptsOff off(callback.msr);
      ANY360_CPU_TRANSLATED(&isa::msr_read)(callback, m);
    }
    CHECK(callback.r3.u64 == 0 && callback.msr == 0x200A000u);
    try {
      const any360::xdk::InterruptsOff off(callback.msr);
      throw 1;
    } catch (int) {
    }
    CHECK(callback.msr == 0x200A000u);
  }
  // A thread's VRSAVE before its first mtvrsave.
  std::thread([] { CHECK(any360::xdk::ppc_status::ReadVrsave() == 0); }).join();
  const std::pair<const char*, Translated> wide_converts[] = {{"fctidz", ANY360_CPU_TRANSLATED(&isa::fctidz)}, {"fctid", ANY360_CPU_TRANSLATED(&isa::fctid)}};
  for (const auto& [name, convert] : wide_converts) {
    c = Ctx{};
    c.fpscr.csr = _mm_getcsr();
    c.f1.f64 = 9223372036854775808.0;
    RunFrom([&](Ctx& x) { convert(x, m); }, c);
    CHECK(c.f3.u64 == 0x7FFFFFFFFFFFFFFFull);
    std::printf("cpu_isa_tests: %s of 2^63: %016llX, the ISA %016llX (saturated; ReXGlue 8000000000000000)\n", name,
                (unsigned long long)c.f3.u64, 0x7FFFFFFFFFFFFFFFull);
  }
  c = Ctx{};
  c.r6.u64 = 0x80000000u;
  ANY360_CPU_TRANSLATED(&isa::sraw_ca)(c, m);
  CHECK(c.xer.ca == 1 && c.r5.u64 == ~0ull);
  std::printf("cpu_isa_tests: sraw of 0x80000000 by 32: CA %d, the console's (ReXGlue 0)\n", c.xer.ca);
  c = Ctx{};
  c.r6.u64 = 1ull << 63;
  ANY360_CPU_TRANSLATED(&isa::srad_ca)(c, m);
  CHECK(c.xer.ca == 1 && c.r15.u64 == ~0ull);
  std::printf("cpu_isa_tests: srad of 2^63 by 64: CA %d, the console's (ReXGlue 0)\n", c.xer.ca);
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  c.f1.f64 = std::numeric_limits<double>::quiet_NaN(), c.f2.f64 = 1.0, c.f3.f64 = 1.0;
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::fnmadds)(x, m); }, c);
  CHECK(Bits(c.f4.f64) == 0x7FF8000000000000ull);
  std::printf("cpu_isa_tests: fnmadds of a NaN frA 7FF8000000000000: %016llX, the NaN as the console (ReXGlue negates "
              "it: %016llX)\n", (unsigned long long)Bits(c.f4.f64), 0xFFF8000000000000ull);
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  volatile double minus_one = -1.0;
  c.f1.f64 = minus_one;
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::fsqrt)(x, m); }, c);
  CHECK(Bits(c.f3.f64) == 0x7FF8000000000000ull);
  std::printf("cpu_isa_tests: fsqrt of -1: %016llX, the console's (ReXGlue the host's %016llX)\n",
              (unsigned long long)Bits(c.f3.f64), 0xFFF8000000000000ull);
  c = Ctx{};
  c.r4.u64 = kWindow + 0x900, c.r3.u64 = 0x12345678u;
  std::memcpy(&c.reserved.u32, any360::xdk::ppc_model::Raw(m, kWindow + 0x900), 4);
  const uint32_t before = Load32(m, kWindow + 0x900);
  ANY360_CPU_TRANSLATED(&isa::stwcx_alone)(c, m);
  const uint32_t after = Load32(m, kWindow + 0x900);
  CHECK(c.cr0.eq == 0 && after == before);
  std::printf("cpu_isa_tests: stwcx. with no lwarx before it, the word %08X equal to the context's reserved value: "
              "%08X, eq %d: not stored, as the console (ReXGlue stores)\n", before, after, c.cr0.eq);
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  volatile float infinity_single = std::numeric_limits<float>::infinity();
  SetAll(c.v11, std::bit_cast<uint32_t>(float(infinity_single)));
  SetAll(c.v12, std::bit_cast<uint32_t>(float(-infinity_single)));
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::vaddfp)(x, m); }, c);
  CHECK(Word(c.v10, 0) == kDefaultNan);
  std::printf("cpu_isa_tests: vaddfp inf + -inf: %08X, the console's (ReXGlue the host's %08X)\n", Word(c.v10, 0),
              0xFFC00000u);
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr() & ~any360::xdk::ppc_model::Fpscr::kFlushMask;
  volatile uint32_t denormal = 0x00000001u, zero = 0;
  SetAll(c.v11, denormal);
  SetAll(c.v12, zero);
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::vaddfp)(x, m); }, c);
  CHECK(Word(c.v10, 0) == 0u);
  std::printf("cpu_isa_tests: vaddfp of the denormal 00000001 and 0, entered with the flush mode off: %08X (non-Java "
              "mode, flushed), Java mode %08X\n", Word(c.v10, 0), 0x00000001u);
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  const float near_one = 1.0f + std::ldexp(1.0f, -12);
  SetAll(c.v19, std::bit_cast<uint32_t>(near_one));
  SetAll(c.v20, std::bit_cast<uint32_t>(near_one));
  SetAll(c.v21, std::bit_cast<uint32_t>(-1.0f));
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::vmaddfp)(x, m); }, c);
  volatile float product = near_one * near_one;
  const float twice = product - 1.0f;
  CHECK(Word(c.v18, 0) == std::bit_cast<uint32_t>(std::ldexp(1.0f + std::ldexp(1.0f, -13), -11)));
  std::printf("cpu_isa_tests: vmaddfp (1 + 2^-12)^2 - 1: %08X (rounded once, as the ISA), %08X rounded twice (the "
              "older recompiler's, Mirror's Edge's reference)\n", Word(c.v18, 0), std::bit_cast<uint32_t>(twice));
  c.f1.u64 = 0xF9, c.f2.f64 = 1.5;
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::rounding)(x, m); }, c);
  CHECK(c.f4.u64 == 0xF9);
  std::printf("cpu_isa_tests: mtfsf 255 of 0xF9 then mffs: %llX, the enables kept as the ISA (ReXGlue 1)\n",
              (unsigned long long)c.f4.u64);
  ResetStatus();
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  c.f1.u64 = 3;
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::mtfsf_field7)(x, m); }, c);
  CHECK(c.f4.u64 == 3);
  std::printf("cpu_isa_tests: mtfsf 1 (field 7, RN) of 3 then mffs: RN %llu, the console's (ReXGlue reads FM from the "
              "other end: 0)\n", (unsigned long long)c.f4.u64);
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  volatile uint32_t quiet_nan = 0x7FC00001u, one = 0x3F800000u;
  SetAll(c.v12, quiet_nan);
  SetAll(c.v13, one);
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::vmaxfp)(x, m); }, c);
  CHECK(Word(c.v11, 0) == 0x7FC00001u);
  std::printf("cpu_isa_tests: vmaxfp of the NaN 7FC00001 and 1.0: %08X, the NaN as the console (ReXGlue vB: "
              "3F800000)\n", Word(c.v11, 0));
  c = Ctx{};
  c.fpscr.csr = _mm_getcsr();
  volatile uint32_t three = 0x40400000u;
  SetAll(c.v8, three);
  RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::vrefp)(x, m); }, c);
  CHECK(Word(c.v7, 0) == std::bit_cast<uint32_t>(1.0f / 3.0f));
  std::printf("cpu_isa_tests: vrefp of 3.0: %08X (1 / 3 rounded once), the ISA an estimate within 1/4096 of it\n",
              Word(c.v7, 0));
  double worst = 0;
  int above = 0;
  for (uint32_t i = 0; i < (1u << 20); ++i) {
    const uint32_t x = 0x00800000u + i * 0x7EF;
    const double exact = 1.0 / std::sqrt(double(std::bit_cast<float>(x)));
    const double estimate = double(std::bit_cast<float>(ReciprocalRoot(x)));
    worst = std::max(worst, std::fabs(estimate - exact) / exact);
    above += estimate > exact;
  }
  CHECK(worst < 1.0 / 4096);
  {
    Ctx v;
    v.fpscr.csr = _mm_getcsr();
    volatile uint32_t nan = 0x7FC00000u, one = 0x3F800000u, three = 0x40400000u;
    SetAll(v.v19, nan);
    SetAll(v.v20, one);
    SetAll(v.v22, three);
    SetAll(v.v23, one);
    RunFrom([&](Ctx& x) { ANY360_CPU_TRANSLATED(&isa::vcmpbfp)(x, m); }, v);
    CHECK(Word(v.v18, 0) == 0xC0000000u);
    CHECK(v.cr6.lt == 0);
    std::printf("cpu_isa_tests: vcmpbfp of a NaN against 1.0: %08X, the console's (ReXGlue 0); vcmpbfp. of 3.0 against "
                "1.0 in every element: cr6 lt %d, the console's (ReXGlue 1)\n", Word(v.v18, 0), v.cr6.lt);
  }
  std::printf("cpu_isa_tests: vrsqrtefp over 1,048,576 positive normals: relative error at most %.3g (the ISA allows "
              "1/4096), %d estimates above 1 / sqrt(x)\n", worst, above);
  double worst_exp = 0;
  for (int i = 0; i < 253 * 4096; i += 4) {
    alignas(16) float in[4], out[4];
    for (int k = 0; k < 4; ++k) in[k] = -126.0f + float(i + k) / 4096.0f;
    _mm_store_ps(out, any360::xdk::ppc_model::Vexptefp(_mm_load_ps(in)));
    for (int k = 0; k < 4; ++k) {
      const double exact = std::exp2(double(in[k]));
      worst_exp = std::max(worst_exp, std::fabs(double(out[k]) - exact) / exact);
    }
  }
  CHECK(worst_exp < 1.0 / 16);
  std::printf("cpu_isa_tests: vexptefp over [-126, 127) in steps of 1/4096: relative error at most %.3g (the ISA allows "
              "1/16)\n", worst_exp);
}

// The e2e test's aimed states (cpu_space.h, cpu_test.h): the variants of a value, the memory two spaces aimed alike
// fill, and the registers an aimed state draws.
void AimedDraws(Space& a, Space& b) {
  CHECK(Replicated(0x3D) == 0x3D3D3D3Du);
  CHECK(Replicated(0x1234) == 0x12341234u);
  CHECK(Replicated(0x12345) == 0x12345u);
  uint32_t seen[8] = {};
  for (uint32_t h = 0; h < 64; ++h) seen[h & 7] = Variant(0x3D, h);
  CHECK(seen[0] == 0x3D && seen[1] == 0x3E && seen[2] == 0x3C && (seen[3] & ~0x3Du) == 0);
  CHECK(seen[4] == 0x3D3D3D3Du && seen[5] == 0x3D3D3D3Du && seen[6] == 0x3E3E3E3Eu && seen[7] == 0x3C3C3C3Cu);

  static constexpr uint32_t kValues[] = {0x3D, 0xFF00};
  const uint32_t page = kWindow / kPage;
  std::vector<uint8_t> plain(a.Page(page), a.Page(page) + kPage);
  a.Reset();
  a.Aim(kValues, 2);
  b.Aim(kValues, 2);
  CHECK(std::memcmp(a.Page(page), b.Page(page), kPage) == 0);
  CHECK(std::memcmp(a.Page(page), plain.data(), kPage) != 0);
  uint32_t aimed = 0;
  for (uint32_t i = 0; i < kPage; i += 4) {
    const uint32_t w = Load32(Memory{a.base()}, kWindow + i);
    for (uint32_t v : kValues) {
      for (uint32_t h = 0; h < 8; ++h) aimed += w != 0 && w == Variant(v, h);
    }
  }
  CHECK(aimed > kPage / 4 / 8);
  a.Reset();
  b.Reset();
  a.Aim(nullptr, 0);
  b.Aim(nullptr, 0);
  CHECK(std::memcmp(a.Page(page), plain.data(), kPage) == 0);
  a.Reset();
  b.Reset();

  const Ctx plain_state = RandomState(99), state = AimedState(99, kValues, 2);
  int drawn = 0;
  for (int r = 3; r < 32; ++r) {
    const uint32_t v = uint32_t(const_cast<Ctx&>(state).Gpr(r).u64);
    bool from_values = false;
    for (uint32_t k : kValues) {
      for (uint32_t h = 0; h < 8; ++h) from_values |= v == Variant(k, h);
    }
    drawn += from_values && v != uint32_t(const_cast<Ctx&>(plain_state).Gpr(r).u64);
  }
  CHECK(drawn >= 6);
  CHECK(state.r1.u64 == plain_state.r1.u64 && state.r13.u64 == plain_state.r13.u64);
  CHECK(Differences(AimedState(5, nullptr, 0), RandomState(5)).empty());
  std::printf("cpu_isa_tests: aimed draws: %d of 28 registers and %u of %u words of a page from the values\n", drawn,
              aimed, kPage / 4);
}

}  // namespace

int main() {
  Space translated_space(7), expected_space(7);
  const Memory translated_memory{translated_space.base()}, expected_memory{expected_space.base()};
  constexpr uint32_t kStates = 4096;
  int checked = 0;
  for (const Case& c : kCases) {
    int failed = 0;
    for (uint32_t s = 0; s < kStates; ++s) {
      Ctx input = RandomState(s * 31 + 1);
      static constexpr uint64_t kEdges[] = {0, 0xFFFFFFFFFFFFFFFFull, 0x80000000u, 0x7FFFFFFFu, 1, 0x100000001ull};
      if (s % 8 < 6) input.r4.u64 = kEdges[s % 8];
      if (s % 16 == 7) input.r5.u64 = input.r3.u64;
      if (c.r4 == Case::kPointer) input.r4.u64 = kWindow + 0x800 + (s % 64) * 8;
      if (c.r4 == Case::kCount) input.r4.u64 = 1 + s % 63;
      DrawFloats(input, c.floats, s);
      if (c.vector_operands[0]) OneNanAmong(input, c.vector_operands, c.nan_once_in_all, s);
      Ctx translated = input, expected = input;
      ResetHooks(s);
      ResetStatus();
      WriteCaseData(translated_memory);
      WriteCaseData(expected_memory);
      RunFrom([&](Ctx& x) { c.translated(x, translated_memory); }, translated);
      const uint64_t translated_hooks = g_hook_trace, translated_lock = g_lock_trace;
      ResetHooks(s);
      RunFrom([&](Ctx& x) { c.expected(x, expected_memory); }, expected);
      const std::string registers = Differences(translated, expected);
      uint32_t where = 0;
      const bool memory = MemoryDiffers(translated_space, expected_space, &where);
      const bool hooks = translated_hooks != g_hook_trace || translated_lock != g_lock_trace;
      if ((!registers.empty() || memory || hooks) && failed++ < 3) {
        std::printf("FAILED %s state %u:%s%s%s\n", c.name, s, registers.c_str(),
                    memory ? (" memory at " + std::to_string(where)).c_str() : "", hooks ? " runtime hooks" : "");
      }
      translated_space.Reset();
      expected_space.Reset();
    }
    if (failed) ++g_failures;
    checked += kStates;
  }
  KnownDifferences(translated_memory);
  translated_space.Reset();
  PackVectors();
  AimedDraws(translated_space, expected_space);
  std::printf("cpu_isa_tests: %s%zu cases, %d states, %s\n", kContext, sizeof kCases / sizeof kCases[0], checked,
              g_failures ? "FAILED" : "all match the ISA");
  return g_failures ? 1 : 0;
}
