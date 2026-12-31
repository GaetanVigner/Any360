// The vector unit's integer instructions as the shortest x86-64-v3 sequences found (docs/CPU.md, "The vector integer
// family"): what tools/ppc_translate.py's statements call where one intrinsic is not enough. Written from Motorola's
// AltiVec Technology Programming Environments Manual, chapter 6; checked against layer/cpu/tests/vmx_integer_reference.h.
//
// A register holds the guest's 16 bytes reversed: guest element i is host lane n - 1 - i, so that an operation on the
// elements of both operands at the same place needs no shuffle, and the whole register is the guest's 128-bit number.
// In a guest word the even halfword (element 2k) is the host's high half.
#pragma once

#include <cstdint>

#include <immintrin.h>

namespace any360::xdk::ppc_vector {

#define ANY360_PPC_VI __attribute__((target("avx2"))) inline

// Unsigned compares: a > b unless min(a, b) is a.
ANY360_PPC_VI __m128i Ones() { return _mm_set1_epi32(-1); }
ANY360_PPC_VI __m128i CmpgtEpu8(__m128i a, __m128i b) { return _mm_xor_si128(_mm_cmpeq_epi8(_mm_min_epu8(a, b), a), Ones()); }
ANY360_PPC_VI __m128i CmpgtEpu16(__m128i a, __m128i b) { return _mm_xor_si128(_mm_cmpeq_epi16(_mm_min_epu16(a, b), a), Ones()); }
ANY360_PPC_VI __m128i CmpgtEpu32(__m128i a, __m128i b) { return _mm_xor_si128(_mm_cmpeq_epi32(_mm_min_epu32(a, b), a), Ones()); }

// Saturated words. An overflow has the sum's sign other than both operands' (for a difference: than a's, b's other).
ANY360_PPC_VI __m128i Saturated(__m128i r, __m128i a, __m128i overflow) {
  const __m128i end = _mm_xor_si128(_mm_srai_epi32(a, 31), _mm_set1_epi32(0x7FFFFFFF));
  return _mm_castps_si128(_mm_blendv_ps(_mm_castsi128_ps(r), _mm_castsi128_ps(end), _mm_castsi128_ps(overflow)));
}
ANY360_PPC_VI __m128i AddsEpi32(__m128i a, __m128i b) {
  const __m128i r = _mm_add_epi32(a, b);
  return Saturated(r, a, _mm_and_si128(_mm_xor_si128(a, r), _mm_xor_si128(b, r)));
}
ANY360_PPC_VI __m128i SubsEpi32(__m128i a, __m128i b) {
  const __m128i r = _mm_sub_epi32(a, b);
  return Saturated(r, a, _mm_and_si128(_mm_xor_si128(a, b), _mm_xor_si128(a, r)));
}
ANY360_PPC_VI __m128i AddsEpu32(__m128i a, __m128i b) {
  return _mm_add_epi32(a, _mm_min_epu32(_mm_xor_si128(a, Ones()), b));
}
ANY360_PPC_VI __m128i SubsEpu32(__m128i a, __m128i b) { return _mm_sub_epi32(_mm_max_epu32(a, b), b); }
// The carry of a + b; that of a + ~b + 1 (1 unless a < b).
ANY360_PPC_VI __m128i CarryEpu32(__m128i a, __m128i b) {
  const __m128i sum = _mm_add_epi32(a, b);
  return _mm_add_epi32(_mm_cmpeq_epi32(_mm_min_epu32(sum, a), a), _mm_set1_epi32(1));
}
ANY360_PPC_VI __m128i NoBorrowEpu32(__m128i a, __m128i b) {
  return _mm_srli_epi32(_mm_cmpeq_epi32(_mm_max_epu32(a, b), a), 31);
}

// (a + b + 1) >> 1 = (a | b) - ((a ^ b) >> 1).
ANY360_PPC_VI __m128i AvgEpu32(__m128i a, __m128i b) {
  return _mm_sub_epi32(_mm_or_si128(a, b), _mm_srli_epi32(_mm_xor_si128(a, b), 1));
}
ANY360_PPC_VI __m128i AvgEpi32(__m128i a, __m128i b) {
  return _mm_sub_epi32(_mm_or_si128(a, b), _mm_srai_epi32(_mm_xor_si128(a, b), 1));
}

// The low (high) halfword of each word from a (from b).
ANY360_PPC_VI __m128i Halves(__m128i low, __m128i high) { return _mm_blend_epi16(low, high, 0xAA); }
ANY360_PPC_VI __m128i LowHalf(__m128i a) { return Halves(a, _mm_setzero_si128()); }
ANY360_PPC_VI __m128i HighHalf(__m128i a) { return Halves(_mm_setzero_si128(), a); }

// Shifts of each halfword by the low four bits of b's: the two halves of a word by the word shifts.
ANY360_PPC_VI __m128i ShiftOfLow(__m128i b) { return _mm_and_si128(b, _mm_set1_epi32(15)); }
ANY360_PPC_VI __m128i ShiftOfHigh(__m128i b) { return _mm_and_si128(_mm_srli_epi32(b, 16), _mm_set1_epi32(15)); }
ANY360_PPC_VI __m128i Vslh(__m128i a, __m128i b) {
  return Halves(_mm_sllv_epi32(a, ShiftOfLow(b)), _mm_sllv_epi32(HighHalf(a), ShiftOfHigh(b)));
}
ANY360_PPC_VI __m128i Vsrh(__m128i a, __m128i b) {
  return Halves(_mm_srlv_epi32(LowHalf(a), ShiftOfLow(b)), _mm_srlv_epi32(a, ShiftOfHigh(b)));
}
ANY360_PPC_VI __m128i Vsrah(__m128i a, __m128i b) {
  const __m128i low = _mm_srai_epi32(_mm_slli_epi32(a, 16), 16);
  return Halves(_mm_srav_epi32(low, ShiftOfLow(b)), _mm_srav_epi32(a, ShiftOfHigh(b)));
}
ANY360_PPC_VI __m128i Vrlw(__m128i a, __m128i b) {
  const __m128i n = _mm_and_si128(b, _mm_set1_epi32(31));
  return _mm_or_si128(_mm_sllv_epi32(a, n), _mm_srlv_epi32(a, _mm_sub_epi32(_mm_set1_epi32(32), n)));
}
// The halfword doubled in a word, shifted left: its high half is the rotation.
ANY360_PPC_VI __m128i Vrlh(__m128i a, __m128i b) {
  const __m128i low = _mm_or_si128(LowHalf(a), _mm_slli_epi32(a, 16));
  const __m128i high = _mm_or_si128(HighHalf(a), _mm_srli_epi32(a, 16));
  return Halves(_mm_srli_epi32(_mm_sllv_epi32(low, ShiftOfLow(b)), 16), _mm_sllv_epi32(high, ShiftOfHigh(b)));
}

// Shifts of each byte by the low three bits of b's: products by a power of two looked up in a table, the even and the
// odd bytes apart. Right shifts multiply twice the byte by 2^(7 - n) and take the product's high byte.
ANY360_PPC_VI __m128i Powers(__m128i b, __m128i table) {
  return _mm_shuffle_epi8(table, _mm_and_si128(b, _mm_set1_epi8(7)));
}
ANY360_PPC_VI __m128i LeftPowers(__m128i b) { return Powers(b, _mm_set1_epi64x(int64_t(0x8040201008040201ull))); }
ANY360_PPC_VI __m128i RightPowers(__m128i b) { return Powers(b, _mm_set1_epi64x(0x0102040810204080ll)); }
ANY360_PPC_VI __m128i LowBytes() { return _mm_set1_epi16(0x00FF); }
ANY360_PPC_VI __m128i Bytes(__m128i low, __m128i high) { return _mm_blendv_epi8(high, low, LowBytes()); }
ANY360_PPC_VI __m128i Vslb(__m128i a, __m128i b) {
  const __m128i p = LeftPowers(b);
  return Bytes(_mm_mullo_epi16(a, p), _mm_mullo_epi16(_mm_andnot_si128(LowBytes(), a), _mm_srli_epi16(p, 8)));
}
ANY360_PPC_VI __m128i Vsrb(__m128i a, __m128i b) {
  const __m128i p = RightPowers(b), twice = _mm_add_epi16(_mm_and_si128(a, LowBytes()), _mm_and_si128(a, LowBytes()));
  const __m128i high = _mm_srli_epi16(a, 8);
  return Bytes(_mm_srli_epi16(_mm_mullo_epi16(twice, _mm_and_si128(p, LowBytes())), 8),
               _mm_mullo_epi16(_mm_add_epi16(high, high), _mm_srli_epi16(p, 8)));
}
ANY360_PPC_VI __m128i Vsrab(__m128i a, __m128i b) {
  const __m128i p = RightPowers(b);
  const __m128i low = _mm_srai_epi16(_mm_slli_epi16(a, 8), 7);
  const __m128i high = _mm_srai_epi16(a, 8);
  return Bytes(_mm_srli_epi16(_mm_mullo_epi16(low, _mm_and_si128(p, LowBytes())), 8),
               _mm_mullo_epi16(_mm_add_epi16(high, high), _mm_srli_epi16(p, 8)));
}
ANY360_PPC_VI __m128i Vrlb(__m128i a, __m128i b) {
  const __m128i p = LeftPowers(b);
  const __m128i low = _mm_mullo_epi16(_mm_and_si128(a, LowBytes()), _mm_and_si128(p, LowBytes()));
  const __m128i high = _mm_mullo_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(p, 8));
  return Bytes(_mm_or_si128(low, _mm_srli_epi16(low, 8)), _mm_or_si128(high, _mm_slli_epi16(high, 8)));
}

// The whole register: vsl by the low three bits of vB's last byte (its other bytes must have the same: undefined
// otherwise), vslo / vsro by the bytes its bits 121-124 count.
ANY360_PPC_VI __m128i Vsl(__m128i a, __m128i b) {
  const __m128i n = _mm_and_si128(b, _mm_set_epi64x(0, 7));
  return _mm_or_si128(_mm_sll_epi64(a, n),
                      _mm_srl_epi64(_mm_slli_si128(a, 8), _mm_sub_epi64(_mm_set_epi64x(0, 64), n)));
}
ANY360_PPC_VI __m128i Octets(__m128i b) {
  return _mm_and_si128(_mm_srli_epi16(_mm_broadcastb_epi8(b), 3), _mm_set1_epi8(15));
}
ANY360_PPC_VI __m128i Vslo(__m128i a, __m128i b) {
  const __m128i place = _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
  return _mm_shuffle_epi8(a, _mm_sub_epi8(place, Octets(b)));
}
ANY360_PPC_VI __m128i Vsro(__m128i a, __m128i b) {
  const __m128i place = _mm_setr_epi8(0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x7B, 0x7C, 0x7D,
                                      0x7E, 0x7F);
  return _mm_shuffle_epi8(a, _mm_add_epi8(place, Octets(b)));
}

// Packs of the low half of each element.
ANY360_PPC_VI __m128i Vpkuwum(__m128i a, __m128i b) { return _mm_packus_epi32(LowHalf(b), LowHalf(a)); }
ANY360_PPC_VI __m128i Vpkuhum(__m128i a, __m128i b) {
  return _mm_packus_epi16(_mm_and_si128(b, LowBytes()), _mm_and_si128(a, LowBytes()));
}
// vpkpx: a word's bit 24 and the top five bits of its three low bytes, as 1:5:5:5; vupkhpx / vupklpx back, the bit as
// a whole byte, the colours' top three bits 0.
ANY360_PPC_VI __m128i PixelOf(__m128i w) {
  return _mm_or_si128(_mm_and_si128(_mm_srli_epi32(w, 9), _mm_set1_epi32(0xFC00)),
                      _mm_or_si128(_mm_and_si128(_mm_srli_epi32(w, 6), _mm_set1_epi32(0x03E0)),
                                   _mm_and_si128(_mm_srli_epi32(w, 3), _mm_set1_epi32(0x001F))));
}
ANY360_PPC_VI __m128i Vpkpx(__m128i a, __m128i b) { return _mm_packus_epi32(PixelOf(b), PixelOf(a)); }
ANY360_PPC_VI __m128i Vupklpx(__m128i b) {
  const __m128i w = _mm_cvtepi16_epi32(b);
  return _mm_or_si128(
      _mm_or_si128(_mm_and_si128(w, _mm_set1_epi32(int(0xFF00001Fu))), _mm_and_si128(_mm_slli_epi32(w, 6), _mm_set1_epi32(0x1F0000))),
      _mm_and_si128(_mm_slli_epi32(w, 3), _mm_set1_epi32(0x1F00)));
}
ANY360_PPC_VI __m128i Vupkhpx(__m128i b) { return Vupklpx(_mm_unpackhi_epi64(b, b)); }

// Products of the even (host: high) and odd (low) elements.
ANY360_PPC_VI __m128i Vmulesb(__m128i a, __m128i b) { return _mm_mullo_epi16(_mm_srai_epi16(a, 8), _mm_srai_epi16(b, 8)); }
ANY360_PPC_VI __m128i Vmulosb(__m128i a, __m128i b) {
  return _mm_mullo_epi16(_mm_srai_epi16(_mm_slli_epi16(a, 8), 8), _mm_srai_epi16(_mm_slli_epi16(b, 8), 8));
}
ANY360_PPC_VI __m128i Vmuleub(__m128i a, __m128i b) { return _mm_mullo_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(b, 8)); }
ANY360_PPC_VI __m128i Vmuloub(__m128i a, __m128i b) {
  return _mm_mullo_epi16(_mm_and_si128(a, LowBytes()), _mm_and_si128(b, LowBytes()));
}
ANY360_PPC_VI __m128i Vmulesh(__m128i a, __m128i b) { return _mm_madd_epi16(HighHalf(a), b); }
ANY360_PPC_VI __m128i Vmulosh(__m128i a, __m128i b) { return _mm_madd_epi16(LowHalf(a), b); }
ANY360_PPC_VI __m128i Vmuleuh(__m128i a, __m128i b) {
  return Halves(_mm_srli_epi32(_mm_mullo_epi16(a, b), 16), _mm_mulhi_epu16(a, b));
}
ANY360_PPC_VI __m128i Vmulouh(__m128i a, __m128i b) {
  return Halves(_mm_mullo_epi16(a, b), _mm_slli_epi32(_mm_mulhi_epu16(a, b), 16));
}

// vmhaddshs / vmhraddshs: a * b >> 15 (rounded for the second) + c, saturated. The product's one value that no
// halfword holds, 2^15, comes out as -2^15: taken as 2^15 - 1 and, for a negative c, one added to the sum.
ANY360_PPC_VI __m128i HalfProductPlus(__m128i p, __m128i c) {
  const __m128i top = _mm_cmpeq_epi16(p, _mm_set1_epi16(short(0x8000)));
  return _mm_sub_epi16(_mm_adds_epi16(_mm_xor_si128(p, top), c), _mm_and_si128(top, _mm_srai_epi16(c, 15)));
}
ANY360_PPC_VI __m128i Vmhaddshs(__m128i a, __m128i b, __m128i c) {
  const __m128i high = _mm_mulhi_epi16(a, b);
  return HalfProductPlus(_mm_or_si128(_mm_add_epi16(high, high), _mm_srli_epi16(_mm_mullo_epi16(a, b), 15)), c);
}
ANY360_PPC_VI __m128i Vmhraddshs(__m128i a, __m128i b, __m128i c) { return HalfProductPlus(_mm_mulhrs_epi16(a, b), c); }
ANY360_PPC_VI __m128i Vmladduhm(__m128i a, __m128i b, __m128i c) { return _mm_add_epi16(_mm_mullo_epi16(a, b), c); }

// The products of a word's elements summed with c.
ANY360_PPC_VI __m128i Vmsumubm(__m128i a, __m128i b, __m128i c) {
  const __m128i low = _mm_madd_epi16(_mm_and_si128(a, LowBytes()), _mm_and_si128(b, LowBytes()));
  return _mm_add_epi32(_mm_add_epi32(low, _mm_madd_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(b, 8))), c);
}
ANY360_PPC_VI __m128i Vmsummbm(__m128i a, __m128i b, __m128i c) {
  const __m128i low = _mm_madd_epi16(_mm_srai_epi16(_mm_slli_epi16(a, 8), 8), _mm_and_si128(b, LowBytes()));
  return _mm_add_epi32(_mm_add_epi32(low, _mm_madd_epi16(_mm_srai_epi16(a, 8), _mm_srli_epi16(b, 8))), c);
}
ANY360_PPC_VI __m128i Vmsumshm(__m128i a, __m128i b, __m128i c) { return _mm_add_epi32(_mm_madd_epi16(a, b), c); }
// The sum of two products is a signed word but for 2^31 (four times -2^15), handled as in HalfProductPlus.
ANY360_PPC_VI __m128i Vmsumshs(__m128i a, __m128i b, __m128i c) {
  const __m128i p = _mm_madd_epi16(a, b);
  const __m128i top = _mm_cmpeq_epi32(p, _mm_set1_epi32(int(0x80000000u)));
  return _mm_sub_epi32(AddsEpi32(_mm_xor_si128(p, top), c), _mm_and_si128(top, _mm_srai_epi32(c, 31)));
}
ANY360_PPC_VI __m128i Vmsumuhm(__m128i a, __m128i b, __m128i c) {
  return _mm_add_epi32(_mm_add_epi32(Vmuleuh(a, b), Vmulouh(a, b)), c);
}
ANY360_PPC_VI __m128i Vmsumuhs(__m128i a, __m128i b, __m128i c) {
  return AddsEpu32(AddsEpu32(Vmuleuh(a, b), Vmulouh(a, b)), c);
}

// vsum4*: a word's elements of a summed, with b's word, saturated.
ANY360_PPC_VI __m128i Vsum4ubs(__m128i a, __m128i b) {
  return AddsEpu32(_mm_madd_epi16(_mm_maddubs_epi16(a, _mm_set1_epi8(1)), _mm_set1_epi16(1)), b);
}
ANY360_PPC_VI __m128i Vsum4sbs(__m128i a, __m128i b) {
  return AddsEpi32(_mm_madd_epi16(_mm_maddubs_epi16(_mm_set1_epi8(1), a), _mm_set1_epi16(1)), b);
}
ANY360_PPC_VI __m128i Vsum4shs(__m128i a, __m128i b) { return AddsEpi32(_mm_madd_epi16(a, _mm_set1_epi16(1)), b); }
// Each doubleword's words as signed doublewords, and a signed doubleword saturated into its low word (the high one 0).
ANY360_PPC_VI __m128i LowWords(__m128i a) {
  return _mm_blend_epi32(a, _mm_slli_epi64(_mm_srai_epi32(a, 31), 32), 0xA);
}
ANY360_PPC_VI __m128i HighWords(__m128i a) { return _mm_blend_epi32(_mm_srli_epi64(a, 32), _mm_srai_epi32(a, 31), 0xA); }
ANY360_PPC_VI __m128i SaturatedLow(__m128i s) {
  const __m128i high = _mm_shuffle_epi32(s, 0xF5);
  const __m128i fits = _mm_cmpeq_epi32(_mm_srai_epi32(s, 31), high);
  const __m128i end = _mm_xor_si128(_mm_srai_epi32(high, 31), _mm_set1_epi32(0x7FFFFFFF));
  return _mm_and_si128(_mm_blendv_epi8(end, s, fits), _mm_set1_epi64x(0xFFFFFFFFll));
}
ANY360_PPC_VI __m128i Vsum2sws(__m128i a, __m128i b) {
  return SaturatedLow(_mm_add_epi64(_mm_add_epi64(LowWords(a), HighWords(a)), LowWords(b)));
}
ANY360_PPC_VI __m128i Vsumsws(__m128i a, __m128i b) {
  const __m128i pairs = _mm_add_epi64(LowWords(a), HighWords(a));
  const __m128i sum = _mm_add_epi64(_mm_add_epi64(pairs, _mm_unpackhi_epi64(pairs, pairs)), LowWords(b));
  return _mm_move_epi64(SaturatedLow(sum));
}

}  // namespace any360::xdk::ppc_vector
