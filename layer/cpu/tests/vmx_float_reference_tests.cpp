// vmx_float_reference.h against hand-computed cases: NaN precedence by field with three distinct payloads in every
// subset, quieting, the default NaN, signed zeros, non-Java mode, rounding once, the compares and their cr6, the
// estimates' special values and bounds, the conversions and the roundings.
#include <cstdint>
#include <cstdio>
#include <string>

#include "vmx_float_reference.h"

namespace {

namespace ref = any360::cpu::vmx_reference;
using ref::Kind;

int g_failures = 0;
int g_checks = 0;

void Expect(const char* what, const ref::Result& r, uint32_t bits) {
  ++g_checks;
  if (r.kind != Kind::kSettled || r.bits != bits) {
    std::printf("FAILED %s: kind %d bits %08X, expected settled %08X\n", what, int(r.kind), r.bits, bits);
    ++g_failures;
  }
}

void ExpectKind(const char* what, const ref::Result& r, Kind kind) {
  ++g_checks;
  if (r.kind != kind) {
    std::printf("FAILED %s: kind %d, expected %d\n", what, int(r.kind), int(kind));
    ++g_failures;
  }
}

void ExpectTrue(const char* what, bool value) {
  ++g_checks;
  if (!value) {
    std::printf("FAILED %s\n", what);
    ++g_failures;
  }
}

constexpr uint32_t kOne = 0x3F800000u, kMinusOne = 0xBF800000u, kTwo = 0x40000000u, kThree = 0x40400000u;
constexpr uint32_t kZero = 0, kMinusZero = 0x80000000u, kInf = 0x7F800000u, kMinusInf = 0xFF800000u;
constexpr uint32_t kQA = 0x7FC00011u, kQB = 0xFFC00022u, kSC = 0x7F800033u;  // three NaNs, payloads 11, 22, 33
constexpr uint32_t kDenormal = 0x00000001u, kMinusDenormal = 0x807FFFFFu, kMinNormal = 0x00800000u;
constexpr uint32_t kMax = 0x7F7FFFFFu;

void NaNPrecedence() {
  // vaddfp / vsubfp: vA then vB, made quiet, sign and payload kept.
  Expect("vaddfp qA,qB", ref::Vaddfp(kQA, kQB, false), kQA);
  Expect("vaddfp qB,qA", ref::Vaddfp(kQB, kQA, false), kQB);
  Expect("vaddfp 1,sC", ref::Vaddfp(kOne, kSC, false), kSC | 0x00400000u);
  Expect("vsubfp sC,qA", ref::Vsubfp(kSC, kQA, false), 0x7FC00033u);
  Expect("vsubfp 1,qB (not negated)", ref::Vsubfp(kOne, kQB, false), kQB);
  // vmaddfp vD,vA,vC,vB: vA * vC + vB, precedence vA, vB, vC: factor, addend, factor.
  const uint32_t a = kQA, b = kQB, c = kSC, q = 0x00400000u;
  Expect("vmaddfp a,b,c all NaN", ref::Vmaddfp(a, b, c, false), a);
  Expect("vmaddfp NaN in vB and vC", ref::Vmaddfp(kOne, b, c, false), b);
  Expect("vmaddfp NaN in vA and vC", ref::Vmaddfp(a, kOne, c, false), a);
  Expect("vmaddfp NaN in vA and vB", ref::Vmaddfp(a, b, kOne, false), a);
  Expect("vmaddfp NaN in vC only", ref::Vmaddfp(kOne, kOne, c, false), c | q);
  Expect("vmaddfp NaN in vB only", ref::Vmaddfp(kOne, b, kOne, false), b);
  Expect("vmaddfp NaN in vA only", ref::Vmaddfp(a, kOne, kOne, false), a);
  // vnmsubfp: the same order, the NaN not negated.
  Expect("vnmsubfp NaN in vB and vC", ref::Vnmsubfp(kOne, b, c, false), b);
  Expect("vnmsubfp NaN in vC only", ref::Vnmsubfp(kOne, kOne, c, false), c | q);
  Expect("vnmsubfp 0 * inf", ref::Vnmsubfp(kZero, kOne, kInf, false), ref::kDefaultNaN);
  // vmaxfp / vminfp: the NaN, not the other operand.
  Expect("vmaxfp qA,1", ref::Vmaxfp(kQA, kOne, false), kQA);
  Expect("vmaxfp 1,sC", ref::Vmaxfp(kOne, kSC, false), kSC | q);
  Expect("vminfp qB,qA", ref::Vminfp(kQB, kQA, false), kQB);
  // The VMX128 forms: one NaN settled, two or more not.
  Expect("vmulfp128 1,qB", ref::Vmulfp128(kOne, kQB, false), kQB);
  ExpectKind("vmulfp128 qA,qB", ref::Vmulfp128(kQA, kQB, false), Kind::kUnknown);
  Expect("vmaddfp128 NaN in vD only", ref::Vmaddfp128(kOne, kOne, kSC, false), kSC | q);
  ExpectKind("vmaddfp128 NaN in vB and vD", ref::Vmaddfp128(kOne, kQB, kSC, false), Kind::kUnknown);
  ExpectKind("vmaddcfp128 NaN in vA and vD", ref::Vmaddcfp128(kQA, kOne, kSC, false), Kind::kUnknown);
  ExpectKind("vnmsubfp128 all NaN", ref::Vnmsubfp128(kQA, kQB, kSC, false), Kind::kUnknown);
  ExpectKind("vmsum4fp128", ref::Vmsumfp128(), Kind::kUnknown);
}

void Arithmetic() {
  Expect("vaddfp inf + -inf", ref::Vaddfp(kInf, kMinusInf, false), ref::kDefaultNaN);
  Expect("vsubfp inf - inf", ref::Vsubfp(kInf, kInf, false), ref::kDefaultNaN);
  Expect("vmulfp128 0 * -inf", ref::Vmulfp128(kZero, kMinusInf, false), ref::kDefaultNaN);
  Expect("vaddfp 1 + 2", ref::Vaddfp(kOne, kTwo, false), kThree);
  Expect("vaddfp 1 + -1", ref::Vaddfp(kOne, kMinusOne, false), kZero);
  Expect("vaddfp -0 + -0", ref::Vaddfp(kMinusZero, kMinusZero, false), kMinusZero);
  Expect("vaddfp max + max", ref::Vaddfp(kMax, kMax, false), kInf);
  // Rounded once: (1 + 2^-12)^2 - 1 = 2^-11 + 2^-24, which a separate product would round to 2^-11.
  const uint32_t near_one = 0x3F800800u;
  Expect("vmaddfp rounds once", ref::Vmaddfp(near_one, kMinusOne, near_one, false), 0x3A000400u);
  // vmaddfp vD,vA,vC,vB is vA * vC + vB: 2 * 3 + 1 = 7 (not 2 * 1 + 3 = 5).
  Expect("vmaddfp field roles", ref::Vmaddfp(kTwo, kOne, kThree, false), 0x40E00000u);
  Expect("vnmsubfp 2 * 3 - 1 negated", ref::Vnmsubfp(kTwo, kOne, kThree, false), 0xC0A00000u);
  Expect("vnmsubfp exact zero gives -0", ref::Vnmsubfp(kOne, kOne, kOne, false), kMinusZero);
  Expect("vmaddfp inf * 1 + -inf", ref::Vmaddfp(kInf, kMinusInf, kOne, false), ref::kDefaultNaN);
  Expect("vmaddfp inf * 1 + inf", ref::Vmaddfp(kInf, kInf, kOne, false), kInf);
  // vmaddfp128 vD,vA,vB,vD is vA * vB + vD; vmaddcfp128 vD,vA,vD,vB is vA * vD + vB.
  Expect("vmaddfp128 2 * 1 + 3", ref::Vmaddfp128(kTwo, kOne, kThree, false), 0x40A00000u);
  Expect("vmaddcfp128 2 * 3 + 1", ref::Vmaddcfp128(kTwo, kOne, kThree, false), 0x40E00000u);
  Expect("vnmsubfp128 -(2 * 1 - 3)", ref::Vnmsubfp128(kTwo, kOne, kThree, false), kOne);
}

void NonJava() {
  // A denormal operand reads as the zero of its sign; a denormal result is the zero of its sign.
  Expect("vaddfp denormal + 0, Java", ref::Vaddfp(kDenormal, kZero, false), kDenormal);
  Expect("vaddfp denormal + 0, non-Java", ref::Vaddfp(kDenormal, kZero, true), kZero);
  Expect("vaddfp -denormal + -0, non-Java", ref::Vaddfp(kMinusDenormal, kMinusZero, true), kMinusZero);
  // 2^-126 * 0.5 = 2^-127: a denormal in Java mode, -> +0 in non-Java mode.
  Expect("vmulfp128 2^-127, Java", ref::Vmulfp128(kMinNormal, 0x3F000000u, false), 0x00400000u);
  Expect("vmulfp128 2^-127, non-Java", ref::Vmulfp128(kMinNormal, 0x3F000000u, true), kZero);
  // (1 - 2^-24) * 2^-126 is tiny before rounding and rounds to 2^-126: 2^-126 in Java mode, unknown in non-Java.
  Expect("vmulfp128 rounds up to 2^-126, Java", ref::Vmulfp128(0x3F7FFFFFu, kMinNormal, false), kMinNormal);
  ExpectKind("vmulfp128 rounds up to 2^-126, non-Java", ref::Vmulfp128(0x3F7FFFFFu, kMinNormal, true),
             Kind::kUnknown);
  ExpectKind("vmaddfp rounds up to 2^-126, non-Java", ref::Vmaddfp(0x3F7FFFFFu, kZero, kMinNormal, true),
             Kind::kUnknown);
  ExpectKind("vnmsubfp rounds up to 2^-126, non-Java", ref::Vnmsubfp(0x3F7FFFFFu, kZero, kMinNormal, true),
             Kind::kUnknown);
  ExpectKind("vnmsubfp128 rounds up to 2^-126, non-Java", ref::Vnmsubfp128(0x3F7FFFFFu, kMinNormal, kZero, true),
             Kind::kUnknown);
  ExpectKind("either mode: a denormal operand", ref::EitherMode(ref::Vaddfp(0x00000001u, kZero, true),
             ref::Vaddfp(0x00000001u, kZero, false)), Kind::kUnknown);
  Expect("either mode: normal operands", ref::EitherMode(ref::Vaddfp(kOne, kOne, true), ref::Vaddfp(kOne, kOne, false)),
         0x40000000u);
  Expect("vmaxfp -denormal, -0, non-Java", ref::Vmaxfp(kMinusDenormal, kMinusZero, true), kMinusZero);
  Expect("vcmpeqfp denormal, 0, non-Java", ref::Vcmpeqfp(kDenormal, kZero, true), 0xFFFFFFFFu);
  Expect("vcmpeqfp denormal, 0, Java", ref::Vcmpeqfp(kDenormal, kZero, false), 0u);
  Expect("vrefp denormal, non-Java", ref::Vrefp(kDenormal, true), kInf);
}

void MaxMinZeros() {
  Expect("vmaxfp +0,-0", ref::Vmaxfp(kZero, kMinusZero, false), kZero);
  Expect("vmaxfp -0,+0", ref::Vmaxfp(kMinusZero, kZero, false), kZero);
  Expect("vmaxfp -0,-0", ref::Vmaxfp(kMinusZero, kMinusZero, false), kMinusZero);
  Expect("vminfp +0,-0", ref::Vminfp(kZero, kMinusZero, false), kMinusZero);
  Expect("vminfp -0,+0", ref::Vminfp(kMinusZero, kZero, false), kMinusZero);
  Expect("vminfp +0,+0", ref::Vminfp(kZero, kZero, false), kZero);
  Expect("vmaxfp 1,2", ref::Vmaxfp(kOne, kTwo, false), kTwo);
  Expect("vminfp -inf,1", ref::Vminfp(kMinusInf, kOne, false), kMinusInf);
}

void Compares() {
  Expect("vcmpeqfp NaN,NaN", ref::Vcmpeqfp(kQA, kQA, false), 0u);
  Expect("vcmpeqfp +0,-0", ref::Vcmpeqfp(kZero, kMinusZero, false), 0xFFFFFFFFu);
  Expect("vcmpgefp 1,NaN", ref::Vcmpgefp(kOne, kQB, false), 0u);
  Expect("vcmpgtfp 2,1", ref::Vcmpgtfp(kTwo, kOne, false), 0xFFFFFFFFu);
  Expect("vcmpbfp NaN in vA", ref::Vcmpbfp(kQA, kOne, false), 0xC0000000u);
  Expect("vcmpbfp NaN in vB", ref::Vcmpbfp(kOne, kSC, false), 0xC0000000u);
  Expect("vcmpbfp 0.5 within 1", ref::Vcmpbfp(0x3F000000u, kOne, false), 0u);
  Expect("vcmpbfp 2 above 1", ref::Vcmpbfp(kTwo, kOne, false), 0x80000000u);
  Expect("vcmpbfp -2 below -1", ref::Vcmpbfp(0xC0000000u, kOne, false), 0x40000000u);
  Expect("vcmpbfp 0 against -1 (negative bound)", ref::Vcmpbfp(kZero, kMinusOne, false), 0xC0000000u);
  const uint32_t all_true[4] = {~0u, ~0u, ~0u, ~0u}, none[4] = {0, 0, 0, 0}, some[4] = {~0u, 0, 0, 0};
  ExpectTrue("cr6 all true", ref::Cr6Compare(all_true) == ref::Cr6{true, false, false, false});
  ExpectTrue("cr6 none", ref::Cr6Compare(none) == ref::Cr6{false, false, true, false});
  ExpectTrue("cr6 some", ref::Cr6Compare(some) == ref::Cr6{});
  const uint32_t out[4] = {0xC0000000u, 0xC0000000u, 0x80000000u, 0x40000000u};
  ExpectTrue("cr6 bounds, none within: lt stays 0", ref::Cr6Bounds(out) == ref::Cr6{});
  ExpectTrue("cr6 bounds, all within", ref::Cr6Bounds(none) == ref::Cr6{false, false, true, false});
}

void Estimates() {
  Expect("vrefp -inf", ref::Vrefp(kMinusInf, false), kMinusZero);
  Expect("vrefp -0", ref::Vrefp(kMinusZero, false), kMinusInf);
  Expect("vrefp +inf", ref::Vrefp(kInf, false), kZero);
  Expect("vrefp sNaN", ref::Vrefp(kSC, false), 0x7FC00033u);
  Expect("vrsqrtefp -1", ref::Vrsqrtefp(kMinusOne, false), ref::kDefaultNaN);
  Expect("vrsqrtefp -inf", ref::Vrsqrtefp(kMinusInf, false), ref::kDefaultNaN);
  Expect("vrsqrtefp -0", ref::Vrsqrtefp(kMinusZero, false), kMinusInf);
  Expect("vrsqrtefp +inf", ref::Vrsqrtefp(kInf, false), kZero);
  Expect("vexptefp -inf", ref::Vexptefp(kMinusInf, false), kZero);
  Expect("vexptefp -0", ref::Vexptefp(kMinusZero, false), kOne);
  Expect("vexptefp 3 (exact)", ref::Vexptefp(kThree, false), 0x41000000u);
  Expect("vexptefp -1 (exact)", ref::Vexptefp(kMinusOne, false), 0x3F000000u);
  Expect("vlogefp -0", ref::Vlogefp(kMinusZero, false), kMinusInf);
  Expect("vlogefp -2", ref::Vlogefp(0xC0000000u, false), ref::kDefaultNaN);
  Expect("vlogefp qB", ref::Vlogefp(kQB, false), kQB);
  const ref::Result r = ref::Vrefp(kThree, false);
  ExpectKind("vrefp 3 is an estimate", r, Kind::kEstimate);
  ExpectTrue("vrefp 3: 1/3 admitted", ref::Admits(r, 0x3EAAAAABu, false));
  ExpectTrue("vrefp 3: 1/3 (1 + 2^-13) admitted", ref::Admits(r, 0x3EAAB000u, false));
  ExpectTrue("vrefp 3: 1/3 (1 + 2^-11) refused", !ref::Admits(r, 0x3EAAC000u, false));
  const ref::Result e = ref::Vexptefp(0x3F000000u, false);
  ExpectTrue("vexptefp 0.5: 1.4 admitted (1% off)", ref::Admits(e, 0x3FB33333u, false));
  ExpectTrue("vexptefp 0.5: 1.52 refused (7.5% off)", !ref::Admits(e, 0x3FC28F5Cu, false));
  const ref::Result l = ref::Vlogefp(0x40400000u, false);
  ExpectTrue("vlogefp 3: log2(3) + 0.03 admitted", ref::Admits(l, 0x3FCEB717u, false));
  ExpectTrue("vlogefp 3: log2(3) + 0.04 refused", !ref::Admits(l, 0x3FCFFEC5u, false));
}

void Conversions() {
  Expect("vctsxs NaN", ref::Vctsxs(kQB, 0, false), 0u);
  Expect("vctsxs -2.5", ref::Vctsxs(0xC0200000u, 0, false), 0xFFFFFFFEu);
  Expect("vctsxs 2^31", ref::Vctsxs(0x4F000000u, 0, false), 0x7FFFFFFFu);
  Expect("vctsxs -inf", ref::Vctsxs(kMinusInf, 0, false), 0x80000000u);
  Expect("vctsxs 1.5 * 2^5", ref::Vctsxs(0x3FC00000u, 5, false), 48u);
  Expect("vctuxs NaN", ref::Vctuxs(kSC, 0, false), 0u);
  Expect("vctuxs -1", ref::Vctuxs(kMinusOne, 0, false), 0u);
  Expect("vctuxs 2^32", ref::Vctuxs(0x4F800000u, 0, false), 0xFFFFFFFFu);
  Expect("vctuxs 2^31", ref::Vctuxs(0x4F000000u, 0, false), 0x80000000u);
  Expect("vcfsx -1", ref::Vcfsx(0xFFFFFFFFu, 0), kMinusOne);
  Expect("vcfsx 3 / 2^1", ref::Vcfsx(3, 1), 0x3FC00000u);
  Expect("vcfux 0xFFFFFFFF", ref::Vcfux(0xFFFFFFFFu, 0), 0x4F800000u);
  Expect("vcfsx 2^24 + 1 rounds to even", ref::Vcfsx(0x01000001u, 0), 0x4B800000u);
}

void Roundings() {
  Expect("vrfin 2.5 (ties to even)", ref::Vrfi(0x40200000u, 'n', false), 0x40000000u);
  Expect("vrfin -0.4", ref::Vrfi(0xBECCCCCDu, 'n', false), kMinusZero);
  Expect("vrfiz -2.5", ref::Vrfi(0xC0200000u, 'z', false), 0xC0000000u);
  Expect("vrfip -0.5", ref::Vrfi(0xBF000000u, 'p', false), kMinusZero);
  Expect("vrfim 0.5", ref::Vrfi(0x3F000000u, 'm', false), kZero);
  Expect("vrfim -0.5", ref::Vrfi(0xBF000000u, 'm', false), kMinusOne);
  Expect("vrfip sNaN", ref::Vrfi(kSC, 'p', false), 0x7FC00033u);
  Expect("vrfiz -inf", ref::Vrfi(kMinusInf, 'z', false), kMinusInf);
}

// An unknown case is a difference whatever the result: it never passes, not even with the bits the host gave or the
// bits a known rule would give.
void Verdicts() {
  using ref::Verdict;
  const ref::Result two_nans = ref::Vmulfp128(kQA, kQB, true);
  for (uint32_t got : {kQA, kQB, kQA | 0x80000000u, ref::kDefaultNaN, kOne}) {
    ExpectTrue("unknown: different, console's result unknown",
               ref::Check(two_nans, got, true) == Verdict::kDifferentUnknown);
    ExpectTrue("unknown: the check fails", !ref::Passes(ref::Check(two_nans, got, true)));
  }
  ExpectTrue("unknown: vmsum fails", !ref::Passes(ref::Check(ref::Vmsumfp128(), 0, true)));
  ExpectTrue("unknown: printed on its own", std::string(ref::VerdictText(Verdict::kDifferentUnknown)) ==
                                                "different, console's result unknown");
  ExpectTrue("settled, same bits: expected", ref::Check(ref::Vaddfp(kOne, kOne, true), kTwo, true) == Verdict::kExpected);
  ExpectTrue("settled, other bits: different",
             ref::Check(ref::Vaddfp(kOne, kOne, true), kThree, true) == Verdict::kDifferent);
  ExpectTrue("settled NaN, other sign: different",
             ref::Check(ref::Vaddfp(kInf, kMinusInf, true), 0xFFC00000u, true) == Verdict::kDifferent);
  ExpectTrue("estimate inside its bound: passes", ref::Passes(ref::Check(ref::Vrefp(kTwo, true), 0x3F000400u, true)));
}

}  // namespace

int main() {
  NaNPrecedence();
  Arithmetic();
  NonJava();
  MaxMinZeros();
  Compares();
  Estimates();
  Conversions();
  Roundings();
  Verdicts();
  if (g_failures) {
    std::printf("vmx_float_reference_tests: %d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("vmx_float_reference_tests: %d checks passed\n", g_checks);
  return 0;
}
