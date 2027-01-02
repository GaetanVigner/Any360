// One PowerPC instruction at a time (tools/instruction_bench.py): Any360's translation of a word against ReXGlue's
// statements for it and, where layer/cpu/tests/float_reference.h has the instruction, against the console's result,
// on many contexts and the memory around the access. Each run is one of:
// - same: the translation and ReXGlue leave the same context and memory (and the reference, when it settles the
//   result, agrees with them);
// - expected: they differ, the reference settles the result, the translation has every bit of it and
//   isa_differences.json declares a condition the reference found in the operands;
// - unknown: no document settles the console's result for these operands. Never counted as a pass: printed apart, and
//   tools/cpu_tested.py keeps the instruction out of the "translated" state;
// - different: anything else. The test fails.
// The hand-written form must equal the translation wherever the result is settled. The scalar floating-point
// instructions run in the guest's four rounding modes.
//
//   cpu_instruction_tests [runs an instruction and rounding mode]
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <immintrin.h>

#include "any360/xdk/ppc_model.h"
#include "any360/xdk/ppc_reservation.h"
#include "any360/xdk/ppc_status.h"
#include "cpu_instruction_tables.h"
#include "cpu_scalar_corpus.h"
#include "vmx_float_reference.h"
#include "integer_reference.h"
#include "vmx_integer_reference.h"

namespace {

using namespace any360::cpu;
using namespace any360::cpu::instructions;
namespace model = any360::xdk::ppc_model;
using ref::Rounding;

constexpr uint32_t kMemory = 0x20000, kWindow = 512;

struct Random {
  uint64_t state;
  uint64_t operator()() {
    state += 0x9E3779B97F4A7C15ull;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
};

uint64_t SingleBits(uint32_t x) {  // a single's value as a double's bits, a signalling NaN's kept
  const uint64_t sign = uint64_t(x >> 31) << 63;
  const uint32_t field = (x >> 23) & 0xFF, fraction = x & 0x7FFFFF;
  if (field == 0xFF) return sign | 0x7FF0000000000000ull | uint64_t(fraction) << 29;
  if (field) return sign | uint64_t(field + 896) << 52 | uint64_t(fraction) << 29;
  ref::Exact e;
  e.kind = fraction ? ref::Exact::kFinite : ref::Exact::kZero, e.negative = sign != 0, e.significand = fraction;
  e.exponent = -149;
  return ref::ToDouble(e, Rounding::kNearest);
}

// A double: an operand of the corpus, any bits, a single (any, near 1, or an edge).
uint64_t DrawDouble(Random& next) {
  static const std::vector<double> corpus = scalar_bench::Corpus();
  static constexpr uint32_t kEdges[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u, 0xFF800000u,
                                        0x7FC00001u, 0xFFC00002u, 0x7F800003u, 0xFFA00004u, 0x00000001u, 0x807FFFFFu,
                                        0x00800000u, 0x7F7FFFFFu, 0x3F7FFFFFu, 0x3F800001u};
  const uint64_t h = next();
  switch (h & 7) {
    case 0: return std::bit_cast<uint64_t>(corpus[(h >> 8) % corpus.size()]);
    case 1: return next();
    case 2: case 3: return SingleBits(kEdges[(h >> 8) & 15]);
    case 4: return SingleBits(uint32_t(h >> 32));
    default: return SingleBits((uint32_t(h >> 32) & 0x807FFFFFu) | ((120 + uint32_t(h >> 8) % 16) << 23));
  }
}

uint64_t DrawInteger(Random& next) {
  static constexpr uint64_t kEdges[] = {0, ~0ull, 1, 0x80000000u, 0x7FFFFFFFu, 0xFFFFFFFF80000000ull, 1ull << 63,
                                        ~0ull >> 1, 0xFFFFFFFFu, 0x100000000ull, 0x8000000080000000ull, 0xFFFF8000u};
  const uint64_t h = next();
  switch (h & 7) {
    case 0: case 1: return kEdges[(h >> 8) % std::size(kEdges)];
    case 2: case 3: return (h >> 8) & 0x7F;
    case 4: return uint32_t(next());
    case 5: return uint64_t(int64_t(int32_t(next())));
    default: return next();
  }
}

uint32_t DrawLane(Random& next) {
  static constexpr uint32_t kEdges[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u, 0xFF800000u,
                                        0x7FC00001u, 0xFFA00002u, 0x00000001u, 0x807FFFFFu, 0x00800000u, 0x7F7FFFFFu,
                                        0x7FFFFFFFu, 0xFFFFFFFFu, 0x7F7F8080u, 0x7FFF8000u};
  const uint64_t h = next();
  if (h & 1) return kEdges[(h >> 8) & 15];
  if (h & 2) return uint32_t(h >> 32);
  return (uint32_t(h >> 32) & 0x807FFFFFu) | ((120 + uint32_t(h >> 8) % 16) << 23);
}

struct Fields {
  int d, a, b, c, op, xo5, xo10;
  explicit Fields(uint32_t w)
      : d((w >> 21) & 31), a((w >> 16) & 31), b((w >> 11) & 31), c((w >> 6) & 31), op(w >> 26), xo5((w >> 1) & 31),
        xo10((w >> 1) & 0x3FF) {}
};

struct Scalar {
  ref::Op op;
  bool single, negated;
};
const std::map<std::string, Scalar> kScalars = {
    {"fadd", {ref::Op::kAdd, false, false}},          {"fadds", {ref::Op::kAdd, true, false}},
    {"fsub", {ref::Op::kSubtract, false, false}},     {"fsubs", {ref::Op::kSubtract, true, false}},
    {"fmul", {ref::Op::kMultiply, false, false}},     {"fmuls", {ref::Op::kMultiply, true, false}},
    {"fdiv", {ref::Op::kDivide, false, false}},       {"fdivs", {ref::Op::kDivide, true, false}},
    {"fsqrt", {ref::Op::kRoot, false, false}},        {"fsqrts", {ref::Op::kRoot, true, false}},
    {"fmadd", {ref::Op::kMultiplyAdd, false, false}}, {"fmadds", {ref::Op::kMultiplyAdd, true, false}},
    {"fmsub", {ref::Op::kMultiplySubtract, false, false}},  {"fmsubs", {ref::Op::kMultiplySubtract, true, false}},
    {"fnmadd", {ref::Op::kMultiplyAdd, false, true}},       {"fnmadds", {ref::Op::kMultiplyAdd, true, true}},
    {"fnmsub", {ref::Op::kMultiplySubtract, false, true}},  {"fnmsubs", {ref::Op::kMultiplySubtract, true, true}},
};

bool Starts(const std::string& s, const char* with) { return s.rfind(with, 0) == 0; }

// Operands of a fused operation whose product is half way between two singles, moved off it or not by a tiny addend.
void AimHalfWay(PPCContext& ctx, const Fields& f, Random& next) {
  const uint64_t h = next();
  uint64_t x = 0, y = 0;
  do {
    x = (next() & 0xFFF) | 0x801, y = (next() & 0x1FFF) | 0x1001;
  } while (ref::Width(x * y) != 25);
  const auto put = [&](int r, uint64_t bits) { model::FprOf(ctx, r).u64 = bits; };
  const int scale = int(h % 90) - 45;
  const auto exact = [&](uint64_t m, int e, bool negative) {
    ref::Exact v;
    v.kind = ref::Exact::kFinite, v.significand = m, v.exponent = e, v.negative = negative;
    return ref::ToDouble(v, Rounding::kNearest);
  };
  put(f.a, exact(x, scale, h & 0x100));
  put(f.c, exact(y, -scale, h & 0x200));
  put(f.b, h & 0x400 ? exact(1, -100 + int((h >> 16) % 90), h & 0x800) : (h & 0x800) << 52);
}

// The vector floating-point instructions, an element at a time (vmx_float_reference.h), entered with `out` the input;
// `ours` the translation's result, taken for the elements whose bits no document settles once they are within what the
// documents do say (an estimate's bound). No document says whether the console's titles run with VSCR[NJ] set: a result
// that depends on it is not settled either, and must be the one of a set NJ. False: an instruction not in the reference.
bool ConsoleVector(const std::string& name, uint32_t w, PPCContext& out, const PPCContext& ours, ref::Result& r,
                   bool& refused) {
  namespace vmx = vmx_reference;
  const bool record = name.back() == '.';
  std::string base = record ? name.substr(0, name.size() - 1) : name;
  const bool wide = base.size() > 3 && base.compare(base.size() - 3, 3, "128") == 0;
  if (wide) base.resize(base.size() - 3);
  const bool va_form = !wide && (base == "vmaddfp" || base == "vnmsubfp");
  int d = (w >> 21) & 31, a = (w >> 16) & 31, b = (w >> 11) & 31;
  const int c = (w >> 6) & 31;
  const uint32_t uimm = (w >> 16) & 31;
  if (wide) d |= (w << 3) & 0x60, a |= ((w >> 4) & 0x40) | (w & 0x20), b |= (w << 5) & 0x60;
  using Element = vmx::Result (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, bool);
#define ANY360_ELEMENT(call) \
  [](uint32_t va, uint32_t vb, uint32_t vc, uint32_t vd, uint32_t imm, bool nj) -> vmx::Result { \
    (void)va, (void)vb, (void)vc, (void)vd, (void)imm, (void)nj; \
    return vmx::call; \
  }
  static const std::map<std::string, Element> kElements = {
      {"vaddfp", ANY360_ELEMENT(Vaddfp(va, vb, nj))},         {"vsubfp", ANY360_ELEMENT(Vsubfp(va, vb, nj))},
      {"vmaxfp", ANY360_ELEMENT(Vmaxfp(va, vb, nj))},         {"vminfp", ANY360_ELEMENT(Vminfp(va, vb, nj))},
      {"vmulfp", ANY360_ELEMENT(Vmulfp128(va, vb, nj))},      {"vmaddcfp", ANY360_ELEMENT(Vmaddcfp128(va, vb, vd, nj))},
      {"vcmpeqfp", ANY360_ELEMENT(Vcmpeqfp(va, vb, nj))},     {"vcmpgefp", ANY360_ELEMENT(Vcmpgefp(va, vb, nj))},
      {"vcmpgtfp", ANY360_ELEMENT(Vcmpgtfp(va, vb, nj))},     {"vcmpbfp", ANY360_ELEMENT(Vcmpbfp(va, vb, nj))},
      {"vrefp", ANY360_ELEMENT(Vrefp(vb, nj))},               {"vrsqrtefp", ANY360_ELEMENT(Vrsqrtefp(vb, nj))},
      {"vexptefp", ANY360_ELEMENT(Vexptefp(vb, nj))},         {"vlogefp", ANY360_ELEMENT(Vlogefp(vb, nj))},
      {"vmsum3fp", ANY360_ELEMENT(Vmsumfp128())},             {"vmsum4fp", ANY360_ELEMENT(Vmsumfp128())},
      {"vctsxs", ANY360_ELEMENT(Vctsxs(vb, imm, nj))},        {"vctuxs", ANY360_ELEMENT(Vctuxs(vb, imm, nj))},
      {"vcfpsxws", ANY360_ELEMENT(Vctsxs(vb, imm, nj))},      {"vcfpuxws", ANY360_ELEMENT(Vctuxs(vb, imm, nj))},
      {"vcfsx", ANY360_ELEMENT(Vcfsx(vb, imm))},              {"vcfux", ANY360_ELEMENT(Vcfux(vb, imm))},
      {"vcsxwfp", ANY360_ELEMENT(Vcfsx(vb, imm))},            {"vcuxwfp", ANY360_ELEMENT(Vcfux(vb, imm))},
      {"vrfin", ANY360_ELEMENT(Vrfi(vb, 'n', nj))},           {"vrfiz", ANY360_ELEMENT(Vrfi(vb, 'z', nj))},
      {"vrfip", ANY360_ELEMENT(Vrfi(vb, 'p', nj))},           {"vrfim", ANY360_ELEMENT(Vrfi(vb, 'm', nj))},
  };
  Element element;
  if (base == "vmaddfp") element = va_form ? ANY360_ELEMENT(Vmaddfp(va, vb, vc, nj)) : ANY360_ELEMENT(Vmaddfp128(va, vb, vd, nj));
  else if (base == "vnmsubfp") element = va_form ? ANY360_ELEMENT(Vnmsubfp(va, vb, vc, nj)) : ANY360_ELEMENT(Vnmsubfp128(va, vb, vd, nj));
  else if (const auto found = kElements.find(base); found != kElements.end()) element = found->second;
  else return false;
#undef ANY360_ELEMENT
  const PPCContext in = out;
  const auto& va = model::VrOf(in, a).u32;
  const auto& vb = model::VrOf(in, b).u32;
  const auto& vc = model::VrOf(in, c).u32;
  const auto& vd = model::VrOf(in, d).u32;
  const auto& got = model::VrOf(ours, d).u32;
  uint32_t elements[4];
  for (int i = 0; i < 4; ++i) {
    const vmx::Result set = element(va[i], vb[i], vc[i], vd[i], uimm, true);
    const vmx::Result clear = element(va[i], vb[i], vc[i], vd[i], uimm, false);
    elements[i] = set.bits;
    if (set.kind != vmx::Kind::kSettled) {
      r.settled = false;
      if (set.kind == vmx::Kind::kEstimate && !vmx::Admits(set, got[i], true)) refused = true;
      elements[i] = got[i];
    } else if (vmx::EitherMode(set, clear).kind == vmx::Kind::kUnknown) {
      r.settled = false;
    }
    const bool compare = Starts(base, "vcmp"), one = Starts(base, "vexp") || Starts(base, "vlog") || Starts(base, "vr");
    if (vmx::IsNaN(elements[i]) && !compare) r.conditions |= ref::kVmxNan;
    if ((base == "vmaxfp" || base == "vminfp") && !(vmx::detail::In(va[i], true) << 1) && !(vmx::detail::In(vb[i], true) << 1))
      r.conditions |= ref::kVmxZeros;
    if (base == "vcmpbfp" && (record || vmx::IsNaN(va[i]) || vmx::IsNaN(vb[i]))) r.conditions |= ref::kVmxBounds;
    if (one && ((base == "vexptefp" && std::fabs(vmx::F(vb[i])) >= 128) || (base == "vlogefp" && vmx::IsDenormal(vb[i]))))
      r.conditions |= ref::kVmxRange;
    model::VrOf(out, d).u32[i] = elements[i];
  }
  if (record) {
    const vmx::Cr6 c6 = base == "vcmpbfp" ? vmx::Cr6Bounds(elements) : vmx::Cr6Compare(elements);
    out.cr6.lt = c6.lt, out.cr6.gt = c6.gt, out.cr6.eq = c6.eq, out.cr6.so = c6.so;
  }
  return true;
}

// The vector integer instructions (vmx_integer_reference.h). False: an instruction not in the reference.
bool ConsoleVectorInteger(const std::string& name, uint32_t w, PPCContext& out, ref::Result& r) {
  std::string base = name.back() == '.' ? name.substr(0, name.size() - 1) : name;
  int d = (w >> 21) & 31, a = (w >> 16) & 31, b = (w >> 11) & 31;
  if (base.size() > 3 && base.compare(base.size() - 3, 3, "128") == 0) {
    base.resize(base.size() - 3);
    d |= (w << 3) & 0x60, a |= ((w >> 4) & 0x40) | (w & 0x20), b |= (w << 5) & 0x60;
  }
  const auto found = vmx_integer::Functions().find(base);
  if (found == vmx_integer::Functions().end()) return false;
  const auto load = [&](int n) {
    vmx_integer::Vector v;
    for (size_t i = 0; i < 16; ++i) v.byte[i] = model::VrOf(out, n).u8[15 - i];
    return v;
  };
  const vmx_integer::Result got = found->second(load(a), load(b), load((w >> 6) & 31));
  r.settled = got.settled;
  for (size_t i = 0; i < 16; ++i) model::VrOf(out, d).u8[15 - i] = got.d.byte[i];
  if (name.back() == '.') {
    bool all = true, none = true;
    for (uint8_t x : got.d.byte) all &= x == 0xFF, none &= x == 0;
    out.cr6.lt = all, out.cr6.gt = 0, out.cr6.eq = none, out.cr6.so = 0;
  }
  return true;
}

// The vector loads and stores, byte by byte in the guest's order. lvebx / lvehx / lvewx leave the elements beside the
// one loaded undefined: `ours` gives them, and the result is not settled. lvlx / lvrx / stvlx / stvrx, which the
// AltiVec manual has not, are the bytes from the address to its block's end, first in the register, and those from the
// block's start to the address, last in it, as cpu_isa_tests has them.
bool ConsoleVectorMemory(const std::string& name, uint32_t w, PPCContext& out, const PPCContext& ours, uint8_t* memory,
                         uint32_t ea, ref::Result& r) {
  std::string base = name;
  int d = (w >> 21) & 31;
  if (base.size() > 3 && base.compare(base.size() - 3, 3, "128") == 0) base.resize(base.size() - 3), d |= (w << 3) & 0x60;
  const bool load = Starts(base, "lv"), store = Starts(base, "stv");
  if (!load && !store) return false;
  std::string kind = base.substr(load ? 2 : 3);
  if (kind.size() > 1 && kind.back() == 'l' && kind[kind.size() - 2] == 'x') kind.pop_back();
  auto& v = model::VrOf(out, d).u8;
  const uint32_t block = ea & ~15u, at = ea & 15;
  uint32_t first = 0, count = 16, shift = 0;  // register byte i + shift - first ... of memory byte block + i
  if (kind == "sl" || kind == "sr") {
    for (uint32_t i = 0; i < 16; ++i) v[15 - i] = uint8_t((kind == "sl" ? at : 16 - at) + i);
    return true;
  }
  if (kind == "ebx" || kind == "ehx" || kind == "ewx") {
    count = kind == "ebx" ? 1 : kind == "ehx" ? 2 : 4;
    first = at & ~(count - 1);
    if (load) r.settled = false, std::memcpy(&v, &model::VrOf(ours, d).u8, 16);
  } else if (kind == "lx") {
    first = at, count = 16 - at, shift = at;
    if (load) std::memset(&v, 0, 16);
  } else if (kind == "rx") {
    count = at, shift = at - 16;
    if (load) std::memset(&v, 0, 16);
  } else if (kind != "x") {
    return false;
  }
  for (uint32_t i = first; i < first + count; ++i) {
    uint8_t& lane = v[15 - (i - shift)];
    if (load) lane = memory[block + i];
    else memory[block + i] = lane;
  }
  return true;
}

// The context the console leaves, from the instruction's operands in `out` (a copy of the input): false when
// float_reference.h has not the instruction.
bool Console(const std::string& name, uint32_t word, Rounding rounding, PPCContext& out, uint8_t* memory, uint32_t ea,
             ref::Result& r, const PPCContext& ours, bool& refused) {
  const Fields f(word);
  const auto fpr = [&](int n) -> uint64_t& { return model::FprOf(out, n).u64; };
  const auto scalar = kScalars.find(name);
  if (scalar != kScalars.end()) {
    const Scalar& s = scalar->second;
    r = ref::Scalar(s.op, s.single, s.negated, fpr(f.a), fpr(f.b), fpr(f.c), rounding);
    fpr(f.d) = r.bits;
    return true;
  }
  if (name == "fres" || name == "frsqrte") {
    // PEM, the tables of special values; elsewhere an estimate within one part in 256 (32), its bits the
    // implementation's.
    const bool root = name == "frsqrte";
    const uint64_t b = fpr(f.b), sign = b & ref::kSign;
    if (ref::IsNan(b)) r.bits = b | ref::kQuiet, r.settled = root || ref::IsSingle(b), r.conditions = ref::kNanOperand;
    else if (ref::IsZero(b)) r.bits = sign | ref::kInfinity;
    else if (root && sign) r.bits = ref::kMadeNan, r.conditions = ref::kNanMade;
    else if (ref::IsInfinite(b)) r.bits = sign;
    else {
      r.settled = false;
      r.bits = model::FprOf(const_cast<PPCContext&>(ours), f.d).u64;
      const double x = std::bit_cast<double>(b), got = std::bit_cast<double>(r.bits);
      const double exact = root ? 1.0 / std::sqrt(x) : 1.0 / x;
      const bool in_range = std::fabs(exact) >= 0x1p-126 && std::fabs(exact) <= 0x1.FFFFFEp127;
      refused = in_range && !(std::fabs(got - exact) <= std::fabs(exact) * (root ? 1.0 / 32 : 1.0 / 256));
    }
    fpr(f.d) = r.bits;
    return true;
  }
  if (Starts(name, "fcti")) {
    const bool narrow = name[4] == 'w';
    r = ref::ConvertToInteger(fpr(f.b), narrow, name.back() == 'z', rounding);
    fpr(f.d) = r.bits;
    return true;
  }
  if (name == "stwcx." || name == "stdcx.") {  // no load and reserve before it: no store
    out.cr0.lt = 0, out.cr0.gt = 0, out.cr0.eq = 0, out.cr0.so = out.xer.so;
    r.conditions = ref::kNoReservation;
    return true;
  }
  if (Starts(name, "stfs")) {
    r = ref::StoreSingle(fpr(f.d));
    const uint32_t big = __builtin_bswap32(uint32_t(r.bits));
    std::memcpy(memory + ea, &big, 4);
    if (name.find('u') != std::string::npos) model::GprOf(out, f.a).u32 = ea;
    return true;
  }
  if ((Starts(name, "sraw") && name.find('i') == std::string::npos) || name == "srad" || name == "srad.") {
    bool carry = false;
    r = ref::ShiftRightAlgebraic(name[3] == 'd', model::GprOf(out, f.d).u64, model::GprOf(out, f.b).u64, carry);
    model::GprOf(out, f.a).u64 = r.bits;
    out.xer.ca = carry;
    if (name.back() == '.') {
      const int32_t low = int32_t(r.bits);
      out.cr0.lt = low < 0, out.cr0.gt = low > 0, out.cr0.eq = low == 0, out.cr0.so = out.xer.so;
    }
    return true;
  }
  return false;
}

// The integer, compare and condition register instructions (integer_reference.h).
bool ConsoleInteger(uint32_t word, PPCContext& out, const PPCContext& ours, ref::Result& r) {
  integer_reference::Machine<PPCContext> machine{
      out, ours, [](PPCContext& c, int n) -> uint64_t& { return model::GprOf(c, n).u64; },
      [](const PPCContext& c, int n) { return model::GprOf(const_cast<PPCContext&>(c), n).u64; }};
  const integer_reference::Result got = machine.Run(word);
  r.settled = got.settled;
  return got.found;
}

struct Outcome {
  PPCContext ctx;
  std::unique_ptr<uint8_t[]> memory{new uint8_t[kMemory]()};
};

int g_failures = 0;

}  // namespace

int main(int argc, char** argv) {
  const uint32_t runs = argc > 1 ? uint32_t(std::atoi(argv[1])) : 4096;
  static Outcome theirs, ours, hand, console;
  std::vector<uint8_t> window(kWindow);
  uint64_t total = 0;
  int instructions = 0, modelled = 0, explained = 0, open = 0;
  std::printf("%-14s %9s %9s %9s %9s %9s  %s\n", "instruction", "runs", "same", "expected", "different", "unknown",
              "against");
  for (int i = 0; i < kRows; ++i) {
    const Row& row = kTable[i];
    const std::string name = row.name;
    // Rows of the table for the bench only: cpu_isa_tests has their results (isa_cases.txt).
    if (std::string_view(" lmw stmw lswi stswi lswx stswx mtfsb0 mtfsb1 mtfsfi mcrfs mffs mtfsf mfvscr mtvscr dst dstt dstst dststt dss dssall isync dcbfl icbi ")
            .find(" " + name + " ") != std::string_view::npos)
      continue;
    const Fields f(row.word);
    const bool vector = f.op == 4 || f.op == 5 || f.op == 6;
    const bool floats = f.op == 59 || f.op == 63;
    uint64_t same = 0, expected = 0, different = 0, unknown = 0, hand_wrong = 0, count = 0;
    bool has_model = false;
    Random next{0xC0FFEEull + uint64_t(i) * 1000003};
    for (Outcome* o : {&theirs, &ours, &hand, &console}) std::memset(o->memory.get(), 0, kMemory);
    for (int mode = 0; mode < (floats ? 4 : 1); ++mode) {
      static constexpr uint32_t kHostRounding[] = {0x0000, 0x6000, 0x4000, 0x2000};
      const uint32_t saved = _mm_getcsr();
      const uint32_t csr = (saved & ~0xE07Fu) | kHostRounding[mode] | (vector ? 0x8040u : 0u);
      for (uint32_t n = 0; n < runs; ++n) {
        PPCContext input;
        std::memset(static_cast<void*>(&input), 0, sizeof input);
        for (int r = 0; r < 32; ++r) model::GprOf(input, r).u64 = DrawInteger(next);
        for (int r = 0; r < 32; ++r) model::FprOf(input, r).u64 = DrawDouble(next);
        for (int r = 0; r < 128; ++r)
          for (uint32_t& lane : model::VrOf(input, r).u32) lane = DrawLane(next);
        const uint64_t h = next();
        input.xer.so = h & 1, input.xer.ca = (h >> 1) & 1, input.xer.ov = (h >> 40) & 1;
        for (int k = 0; k < 8; ++k) {
          auto& field = (&input.cr0)[k];
          field.lt = (h >> (41 + k)) & 1, field.gt = (h >> (43 + k)) & 1, field.eq = (h >> (47 + k)) & 1, field.so = (h >> (53 + k)) & 1;
        }
        input.cr0.lt = (h >> 2) & 1, input.cr0.gt = (h >> 3) & 1, input.cr0.eq = (h >> 4) & 1, input.cr6.eq = (h >> 5) & 1;
        input.lr = next(), input.ctr.u64 = next(), input.reserved.u64 = next();
        input.fpscr.csr = csr;
        if (floats && f.xo5 >= 28 && (n & 3) == 0) AimHalfWay(input, f, next);
        // The single fused forms at the edges of the exponent range their one test takes: 1 * frC + (+/-0), frC with
        // exponent 0x380, 0x381, 0x47E or 0x47F, exact or half way between two singles, either sign, every mode.
        if (n < 32 && (name == "fmadds" || name == "fmsubs" || name == "fnmadds" || name == "fnmsubs")) {
          static constexpr uint64_t kExponents[] = {0x380, 0x381, 0x47E, 0x47F};
          const uint64_t fraction = !(n & 4) ? 0 : (n & 16) ? 0x30000000 : 0x10000000;
          model::FprOf(input, f.a).f64 = 1.0;
          model::FprOf(input, f.c).u64 = uint64_t((n >> 3) & 1) << 63 | kExponents[n & 3] << 52 | fraction;
          model::FprOf(input, f.b).u64 = uint64_t((n >> 1) & 1) << 63;
        }
        if ((name == "vsl" || name == "vsr") && (n & 7)) {  // the operands the manual gives a result for
          for (uint8_t& x : model::VrOf(input, f.b).u8) x = uint8_t((x & ~7) | (h >> 40 & 7));
        }
        uint32_t ea = 0;
        if (row.memory) {
          const uint32_t skew = uint32_t(h >> 8) & 15;
          for (int k = 0; k < 2; ++k) {
            if (!row.bases[k].value) continue;
            model::GprOf(input, row.bases[k].number).u64 = row.bases[k].value + (k ? 0 : skew);
            ea += row.bases[k].value + (k ? 0 : skew);
          }
          if (f.op >= 32) {
            const int32_t d = int16_t(row.word & 0xFFFF);
            ea += uint32_t(f.op == 58 || f.op == 62 ? d & ~3 : d);
          }
        }
        const uint32_t start = row.memory ? (ea - 128) & ~63u : 0;
        if (row.memory) {
          for (size_t b = 0; b < window.size(); b += 8) {
            const uint64_t v = (h >> 20) & 3 ? next() : DrawDouble(next);
            std::memcpy(&window[b], &v, 8);
          }
          if ((h >> 24) & 1) std::memcpy(&input.reserved, &window[ea - start], 8);
        }
        const auto run = [&](Run fn, Outcome& o) {
          std::memcpy(static_cast<void*>(&o.ctx), &input, sizeof input);
          if (row.memory) std::memcpy(o.memory.get() + start, window.data(), kWindow);
          any360::xdk::ppc_reservation::t_reserved = 0;
          any360::xdk::ppc_status::t_xer_byte_count = 0;
          _mm_setcsr(csr);
          fn(o.ctx, o.memory.get());
          _mm_setcsr(saved);
        };
        const auto equal = [&](const Outcome& x, const Outcome& y) {
          return std::memcmp(&x.ctx, &y.ctx, sizeof(PPCContext)) == 0 &&
                 (!row.memory || std::memcmp(x.memory.get() + start, y.memory.get() + start, kWindow) == 0);
        };
        run(kAny360[i].one, ours);
        run(kRexglue[i].one ? kRexglue[i].one : kAny360[i].one, theirs);
        if (kHand[i].one) run(kHand[i].one, hand);
        std::memcpy(static_cast<void*>(&console.ctx), &input, sizeof input);
        if (row.memory) std::memcpy(console.memory.get() + start, window.data(), kWindow);
        ref::Result r;
        bool refused = false;
        const bool scalar_model = Console(name, row.word, Rounding(mode), console.ctx, console.memory.get(), ea, r, ours.ctx, refused);
        const bool vector_model =
            !scalar_model && vector && ConsoleVector(name, row.word, console.ctx, ours.ctx, r, refused);
        const bool integer_model = !scalar_model && !vector_model && vector &&
                                   ConsoleVectorInteger(name, row.word, console.ctx, r);
        const bool memory_model = row.memory && !scalar_model &&
                                  ConsoleVectorMemory(name, row.word, console.ctx, ours.ctx, console.memory.get(), ea, r);
        const bool general_model = !scalar_model && !vector && !row.memory && ConsoleInteger(row.word, console.ctx, ours.ctx, r);
        has_model = scalar_model || vector_model || integer_model || memory_model || general_model;
        if (vector_model) console.ctx.fpscr = ours.ctx.fpscr;  // the host's modes, not the guest's
        ++count;
        if (has_model && Starts(name, "fctiw")) {  // the high word: undefined
          model::FprOf(console.ctx, f.d).u64 = (model::FprOf(ours.ctx, f.d).u64 & ~0xFFFFFFFFull) | uint32_t(r.bits);
        }
        const bool as_rexglue = equal(ours, theirs), as_console = !has_model || equal(ours, console);
        if (kHand[i].one && (!has_model || r.settled) && !equal(hand, ours)) ++hand_wrong;
        if (has_model && !r.settled && !refused && (scalar_model || as_console)) {
          ++unknown;
        } else if (as_rexglue && as_console) {
          ++same;
        } else if (!as_rexglue && has_model && as_console && (r.conditions & row.expected)) {
          ++expected;
        } else if (different++ < 3) {
          std::printf("DIFFERENT %s %08X mode %d: frA %016llX frB %016llX frC %016llX frS %016llX rS %016llX rB %016llX: "
                      "ours %016llX ReXGlue %016llX console %016llX (conditions %X)\n",
                      row.name, row.word, mode, (unsigned long long)model::FprOf(input, f.a).u64,
                      (unsigned long long)model::FprOf(input, f.b).u64, (unsigned long long)model::FprOf(input, f.c).u64,
                      (unsigned long long)model::FprOf(input, f.d).u64, (unsigned long long)model::GprOf(input, f.d).u64,
                      (unsigned long long)model::GprOf(input, f.b).u64, (unsigned long long)model::FprOf(ours.ctx, f.d).u64,
                      (unsigned long long)model::FprOf(theirs.ctx, f.d).u64, (unsigned long long)r.bits, r.conditions);
        }
      }
    }
    // Nothing was stored outside the window compared after each run.
    for (Outcome* o : {&theirs, &ours, &hand}) {
      if (row.memory) std::memset(o->memory.get() + 0x8000 - 1024, 0, 0x10000 + 2048);
      for (uint32_t b = 0; row.memory && b < kMemory; ++b) {
        if (o->memory[b]) {
          std::printf("DIFFERENT %s: stored at %05X\n", row.name, b), ++different;
          break;
        }
      }
    }
    if (hand_wrong) std::printf("DIFFERENT %s: the hand form, %llu runs\n", row.name, (unsigned long long)hand_wrong);
    std::printf("%-14s %9llu %9llu %9llu %9llu %9llu  %s%s\n", row.name, (unsigned long long)count,
                (unsigned long long)same, (unsigned long long)expected, (unsigned long long)different,
                (unsigned long long)unknown, !kRexglue[i].one ? "the console's reference" : has_model ? "ReXGlue and the console's reference" : "ReXGlue",
                kHand[i].one ? ", the hand form" : "");
    if (!kRexglue[i].one && !has_model) {
      std::printf("DIFFERENT %s: compared with nothing, neither ReXGlue nor a reference has it\n", row.name);
      ++g_failures;
    }
    // A condition declared and never met is a declaration nothing proves.
    if (row.expected && !expected && kRexglue[i].one) {
      std::printf("DIFFERENT %s: declared in isa_differences.json, never seen\n", row.name);
      ++g_failures;
    }
    g_failures += different != 0 || hand_wrong != 0;
    total += count, ++instructions, modelled += has_model, explained += expected != 0, open += unknown != 0;
  }
  std::printf("cpu_instruction_tests: %d instructions, %llu runs, %d also against the console's reference, %d with "
              "expected differences from ReXGlue, %d with results no document settles, %d FAILED\n",
              instructions, (unsigned long long)total, modelled, explained, open, g_failures);
  return g_failures ? 1 : 0;
}
