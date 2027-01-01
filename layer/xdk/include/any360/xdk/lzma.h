// The LZMA SDK's LzmaDec_DecodeReal as Far Cry 3 has it: the decoder's loop on a CLzmaDec (r3) up to a position in its
// dictionary (r4), with the end of the input added to the structure (+76). r3 back: 0, or 1 for data no encoder writes.
//
// What it leaves is the function's: the dictionary, the probabilities, and in the structure
// - every field at the position reached or at the end marker;
// - only the dictionary's position and the count of bytes when the input ends inside a symbol;
// - nothing for bad data.
// The input may lie in the dictionary (decompression in place): bytes are read and written in the function's order.
// It declines (nothing written) a state the SDK's own functions do not make: positions, repeats or literal bits out of
// their ranges, memory that is not plain, the probabilities sharing bytes with the dictionary, the structure or the
// input, the structure sharing bytes with the dictionary.
//
// Long calls work on a copy of the probabilities in the host's byte order, on the stack; short ones in place.
#pragma once

#include <cstdint>
#include <cstring>

#include "crt.h"

namespace any360::xdk {

// CLzmaDec's words, by their offsets.
namespace lzma {
constexpr uint32_t kLc = 0, kLp = 4, kPb = 8, kProbs = 16, kDic = 20, kBuf = 24, kRange = 28, kCode = 32, kDicPos = 36,
                   kDicSize = 40, kProcessed = 44, kCheckDicSize = 48, kState = 52, kReps = 56, kBufEnd = 76, kSize = 80;
// The probabilities, by their index: the SDK's layout.
constexpr uint32_t kIsRep = 192, kIsRepG0 = 204, kIsRepG1 = 216, kIsRepG2 = 228, kIsRep0Long = 240, kPosSlot = 432,
                   kSpecPos = 688, kAlign = 802, kLenCoder = 818, kRepLenCoder = 1332, kLiteral = 1846;
constexpr uint32_t kLenMid = 2 + 128, kLenHigh = 2 + 128 + 128;
constexpr uint32_t kLiteralSize = 0x300, kStates = 12, kLiteralStates = 7;
constexpr uint8_t kLiteralNext[kStates] = {0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 4, 5};
constexpr uint32_t kSymbolInput = 48;  // the bits of the longest symbol: a bit reads one byte at most
constexpr uint32_t kCopiedProbs = kLiteral + (kLiteralSize << 4), kCopyFrom = 4 * kCopiedProbs;
constexpr uint32_t Probs(uint32_t lc, uint32_t lp) { return kLiteral + (kLiteralSize << (lc + lp)); }
}  // namespace lzma

struct LzmaDecodeCall {
  uint32_t decoder, limit;
};
enum class LzmaOutcome { kDeclined, kDone };

namespace detail {

#define ANY360_LZMA_INLINE __attribute__((always_inline)) inline

struct LzmaGuestProbs {
  uint8_t* at;
  ANY360_LZMA_INLINE uint32_t Get(uint32_t i) const {
    uint16_t v;
    std::memcpy(&v, at + 2 * size_t(i), 2);
    return __builtin_bswap16(v);
  }
  ANY360_LZMA_INLINE void Set(uint32_t i, uint32_t p) const {
    const uint16_t v = __builtin_bswap16(uint16_t(p));
    std::memcpy(at + 2 * size_t(i), &v, 2);
  }
};
struct LzmaHostProbs {
  uint16_t* at;
  ANY360_LZMA_INLINE uint32_t Get(uint32_t i) const { return at[i]; }
  ANY360_LZMA_INLINE void Set(uint32_t i, uint32_t p) const { at[i] = uint16_t(p); }
};

// The range decoder. A step returns false where the input ends before it; with kInput false the caller has seen that
// there is enough.
template <class P>
struct LzmaRange {
  P probs;
  uint32_t range, code;
  const uint8_t *in, *in_end;

  template <bool kInput>
  ANY360_LZMA_INLINE bool Normalize() {
    if (range < 1u << 24) {
      if (kInput && in == in_end) return false;
      code = code << 8 | *in++;
      range <<= 8;
    }
    return true;
  }
  // A bit the program branches on.
  template <bool kInput>
  ANY360_LZMA_INLINE bool Flag(uint32_t i, bool& one) {
    if (!Normalize<kInput>()) return false;
    const uint32_t p = probs.Get(i), bound = (range >> 11) * p;
    if (code < bound) {
      range = bound, one = false;
      probs.Set(i, p + ((2048 - p) >> 5));
    } else {
      range -= bound, code -= bound, one = true;
      probs.Set(i, p - (p >> 5));
    }
    return true;
  }
  // A bit of a number: 2 * m + the bit, without a branch.
  template <bool kInput>
  ANY360_LZMA_INLINE bool Bit(uint32_t table, uint32_t& m) {
    if (!Normalize<kInput>()) return false;
    const uint32_t i = table + m, p = probs.Get(i), bound = (range >> 11) * p;
    const uint32_t less = code - bound, rest = range - bound;
    const bool zero = __builtin_unpredictable(code < bound);
    range = zero ? bound : rest;
    code = zero ? code : less;
    probs.Set(i, p - uint32_t(int32_t(p - (zero ? 2017 : 0)) >> 5));
    m = 2 * m + 1 - zero;
    return true;
  }
  template <bool kInput, uint32_t kBits>
  ANY360_LZMA_INLINE bool Tree(uint32_t table, uint32_t& m) {
    m = 1;
#pragma clang loop unroll(full)
    for (uint32_t i = 0; i < kBits; ++i)
      if (!Bit<kInput>(table, m)) return false;
    return true;
  }
  template <bool kInput>
  ANY360_LZMA_INLINE bool MatchedLiteral(uint32_t table, uint32_t byte, uint32_t& m) {
    uint32_t offset = 0x100;
    m = 1;
#pragma clang loop unroll(full)
    for (uint32_t i = 0; i < 8; ++i) {
      byte <<= 1;
      const uint32_t bit = byte & offset;
      if (!Bit<kInput>(table + offset + bit, m)) return false;
      offset = (m & 1) ? bit : offset & ~bit;
    }
    return true;
  }
  // The length less 2.
  template <bool kInput>
  ANY360_LZMA_INLINE bool Length(uint32_t coder, uint32_t pos_state, uint32_t& length) {
    bool one;
    if (!Flag<kInput>(coder, one)) return false;
    if (!one) {
      if (!Tree<kInput, 3>(coder + 2 + 8 * pos_state, length)) return false;
      length -= 8;
      return true;
    }
    if (!Flag<kInput>(coder + 1, one)) return false;
    if (!one) {
      if (!Tree<kInput, 3>(coder + lzma::kLenMid + 8 * pos_state, length)) return false;
      return true;
    }
    if (!Tree<kInput, 8>(coder + lzma::kLenHigh, length)) return false;
    length -= 256 - 16;
    return true;
  }
  // The distance less 1; 0xFFFFFFFF is the end marker.
  template <bool kInput>
  ANY360_LZMA_INLINE bool Distance(uint32_t length, uint32_t& distance) {
    uint32_t slot;
    if (!Tree<kInput, 6>(lzma::kPosSlot + 64 * (length < 4 ? length : 3), slot)) return false;
    slot -= 64;
    if (slot < 4) {
      distance = slot;
      return true;
    }
    uint32_t bits = (slot >> 1) - 1;
    distance = 2 | (slot & 1);
    if (slot < 14) {
      distance <<= bits;
      const uint32_t table = lzma::kSpecPos + distance - slot - 1;
      uint32_t m = 1;
      for (uint32_t i = 0; i < bits; ++i) {
        if (!Bit<kInput>(table, m)) return false;
        distance |= (m & 1) << i;
      }
      return true;
    }
    for (bits -= 4; bits; --bits) {
      if (!Normalize<kInput>()) return false;
      range >>= 1;
      code -= range;
      const uint32_t below = uint32_t(int32_t(code) >> 31);
      code += range & below;
      distance = 2 * distance + 1 + below;
    }
    distance <<= 4;
    uint32_t m = 1;
#pragma clang loop unroll(full)
    for (uint32_t i = 0; i < 4; ++i) {
      if (!Bit<kInput>(lzma::kAlign, m)) return false;
      distance |= (m & 1) << i;
    }
    return true;
  }
};

// 16 bytes and more, the ranges 16 bytes apart or more.
ANY360_LZMA_INLINE void LzmaCopy16(uint8_t* to, const uint8_t* from, uint32_t count) {
  struct {
    uint64_t v[2];
  } c;
  for (uint32_t i = 0; i + 16 <= count; i += 16) std::memcpy(&c, from + i, 16), std::memcpy(to + i, &c, 16);
  if (count & 15) std::memcpy(&c, from + count - 16, 16), std::memcpy(to + count - 16, &c, 16);
}
// `count` bytes from `distance` bytes back, each as the byte loop leaves it, nothing written past them.
ANY360_LZMA_INLINE void LzmaCopy(uint8_t* to, uint32_t distance, uint32_t count) {
  const uint8_t* from = to - size_t(distance);
  if (distance >= count) {
    if (count >= 16) {
      LzmaCopy16(to, from, count);
      return;
    }
    if (count >= 8) {
      uint64_t a, b;
      std::memcpy(&a, from, 8), std::memcpy(&b, from + count - 8, 8);
      std::memcpy(to, &a, 8), std::memcpy(to + count - 8, &b, 8);
      return;
    }
    if (count >= 4) {
      uint32_t a, b;
      std::memcpy(&a, from, 4), std::memcpy(&b, from + count - 4, 4);
      std::memcpy(to, &a, 4), std::memcpy(to + count - 4, &b, 4);
      return;
    }
  } else if (distance == 1) {
    std::memset(to, *from, count);
    return;
  } else if (distance >= 16) {
    LzmaCopy16(to, from, count);
    return;
  }
  do *to++ = *from++;
  while (--count);
}

struct LzmaState {
  uint32_t lc, literal_mask, pos_mask, dic_size, limit, check_dic_size;
  uint32_t dic_pos, processed, state, reps[4];
  uint8_t* dic;
};
enum class LzmaEnd { kReached, kMarker, kInput, kBad };

// The symbols up to the limit; it returns kReached early where fewer than `kSymbolInput` bytes are left and kInput is
// false.
template <bool kInput, class P>
inline LzmaEnd LzmaSymbols(LzmaRange<P>& shared, LzmaState& of) {
  LzmaRange<P> r = shared;
  uint32_t dic_pos = of.dic_pos, processed = of.processed, state = of.state;
  uint32_t rep0 = of.reps[0], rep1 = of.reps[1], rep2 = of.reps[2], rep3 = of.reps[3];
  uint8_t* const dic = of.dic;
  const uint32_t limit = of.limit, dic_size = of.dic_size, check = of.check_dic_size;
  const uint32_t pos_mask = of.pos_mask, literal_mask = of.literal_mask, lc = of.lc;
  LzmaEnd end = LzmaEnd::kReached;
#define ANY360_LZMA_STEP(step) \
  if (!(step)) {               \
    end = LzmaEnd::kInput;     \
    break;                     \
  }
  do {
    if (!kInput && uint32_t(r.in_end - r.in) < lzma::kSymbolInput) break;
    const uint32_t pos_state = processed & pos_mask;
    bool one;
    ANY360_LZMA_STEP(r.template Flag<kInput>(16 * state + pos_state, one));
    if (!one) {
      uint32_t table = lzma::kLiteral, symbol;
      if (check || processed) {
        const uint32_t before = dic[(dic_pos ? dic_pos : dic_size) - 1];
        table += lzma::kLiteralSize * (((processed & literal_mask) << lc) + (before >> (8 - lc)));
      }
      if (state < lzma::kLiteralStates) {
        ANY360_LZMA_STEP((r.template Tree<kInput, 8>(table, symbol)));
      } else {
        const uint32_t match = dic[dic_pos - rep0 + (dic_pos < rep0 ? dic_size : 0)];
        ANY360_LZMA_STEP(r.template MatchedLiteral<kInput>(table, match, symbol));
      }
      state = lzma::kLiteralNext[state];
      dic[dic_pos++] = uint8_t(symbol);
      ++processed;
      continue;
    }
    uint32_t length;
    ANY360_LZMA_STEP(r.template Flag<kInput>(lzma::kIsRep + state, one));
    if (one) {
      if (!check && !processed) {
        end = LzmaEnd::kBad;
        break;
      }
      ANY360_LZMA_STEP(r.template Flag<kInput>(lzma::kIsRepG0 + state, one));
      if (!one) {
        ANY360_LZMA_STEP(r.template Flag<kInput>(lzma::kIsRep0Long + 16 * state + pos_state, one));
        if (!one) {
          dic[dic_pos] = dic[dic_pos - rep0 + (dic_pos < rep0 ? dic_size : 0)];
          ++dic_pos, ++processed;
          state = state < lzma::kLiteralStates ? 9 : 11;
          continue;
        }
      } else {
        uint32_t distance;
        ANY360_LZMA_STEP(r.template Flag<kInput>(lzma::kIsRepG1 + state, one));
        if (!one) {
          distance = rep1;
        } else {
          ANY360_LZMA_STEP(r.template Flag<kInput>(lzma::kIsRepG2 + state, one));
          if (!one) distance = rep2;
          else distance = rep3, rep3 = rep2;
          rep2 = rep1;
        }
        rep1 = rep0, rep0 = distance;
      }
      ANY360_LZMA_STEP(r.template Length<kInput>(lzma::kRepLenCoder, pos_state, length));
      state = state < lzma::kLiteralStates ? 8 : 11;
    } else {
      uint32_t distance;
      ANY360_LZMA_STEP(r.template Length<kInput>(lzma::kLenCoder, pos_state, length));
      ANY360_LZMA_STEP(r.template Distance<kInput>(length, distance));
      if (distance == 0xFFFFFFFFu) {
        end = LzmaEnd::kMarker;
        break;
      }
      rep3 = rep2, rep2 = rep1, rep1 = rep0, rep0 = distance + 1;
      if (distance >= (check ? check : processed)) {
        end = LzmaEnd::kBad;
        break;
      }
      state = state < lzma::kLiteralStates ? 7 : 10;
    }
    uint32_t count = length + 2;
    if (count > limit - dic_pos) count = limit - dic_pos;
    processed += count;
    uint32_t from = dic_pos - rep0 + (dic_pos < rep0 ? dic_size : 0);
    if (dic_pos >= rep0) {
      LzmaCopy(dic + dic_pos, rep0, count);
      dic_pos += count;
    } else {
      for (; count; --count) {
        dic[dic_pos++] = dic[from++];
        if (from == dic_size) from = 0;
      }
    }
  } while (dic_pos < limit);
#undef ANY360_LZMA_STEP
  shared = r;
  of.dic_pos = dic_pos, of.processed = processed, of.state = state;
  of.reps[0] = rep0, of.reps[1] = rep1, of.reps[2] = rep2, of.reps[3] = rep3;
  return end;
}

template <class P>
inline LzmaEnd LzmaRun(LzmaRange<P>& r, LzmaState& s) {
  if (uint32_t(r.in_end - r.in) >= lzma::kSymbolInput) {
    const LzmaEnd end = LzmaSymbols<false>(r, s);
    if (end != LzmaEnd::kReached || s.dic_pos >= s.limit) return end;
  }
  return LzmaSymbols<true>(r, s);
}

inline void LzmaSwapProbs(void* to, const void* from, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    uint16_t v;
    std::memcpy(&v, static_cast<const uint8_t*>(from) + 2 * size_t(i), 2);
    v = __builtin_bswap16(v);
    std::memcpy(static_cast<uint8_t*>(to) + 2 * size_t(i), &v, 2);
  }
}
__attribute__((noinline)) inline LzmaEnd LzmaRunCopied(uint8_t* probs, uint32_t count, LzmaRange<LzmaGuestProbs>& r,
                                                      LzmaState& s) {
  uint16_t copy[lzma::kCopiedProbs];
  LzmaSwapProbs(copy, probs, count);
  LzmaRange<LzmaHostProbs> host{{copy}, r.range, r.code, r.in, r.in_end};
  const LzmaEnd end = LzmaRun(host, s);
  LzmaSwapProbs(probs, copy, count);
  r.range = host.range, r.code = host.code;
  return end;
}

inline bool LzmaApart(uint32_t a, uint64_t a_size, uint32_t b, uint64_t b_size) {
  return a + a_size <= b || b + b_size <= a;
}

}  // namespace detail

inline LzmaOutcome LzmaDecodeReal(const Memory& memory, const LzmaDecodeCall& call, uint64_t& r3) {
  using namespace detail;
  if (!IsPlainMemory(call.decoder, lzma::kSize)) return LzmaOutcome::kDeclined;
  uint8_t* const d = memory.Host(call.decoder);
  const auto word = [&](uint32_t at) {
    uint32_t v;
    std::memcpy(&v, d + at, 4);
    return __builtin_bswap32(v);
  };
  const auto put = [&](uint32_t at, uint32_t v) { Store32(d + at, __builtin_bswap32(v)); };
  const uint32_t lc = word(lzma::kLc), lp = word(lzma::kLp), pb = word(lzma::kPb);
  if (lc > 8 || lp > 4 || pb > 4) return LzmaOutcome::kDeclined;
  LzmaState s;
  s.lc = lc, s.literal_mask = (1u << lp) - 1, s.pos_mask = (1u << pb) - 1;
  s.dic_size = word(lzma::kDicSize), s.limit = call.limit, s.check_dic_size = word(lzma::kCheckDicSize);
  s.dic_pos = word(lzma::kDicPos), s.processed = word(lzma::kProcessed), s.state = word(lzma::kState);
  for (uint32_t i = 0; i < 4; ++i) {
    s.reps[i] = word(lzma::kReps + 4 * i);
    if (s.reps[i] - 1 >= s.dic_size) return LzmaOutcome::kDeclined;
  }
  const uint32_t probs = word(lzma::kProbs), dic = word(lzma::kDic), in = word(lzma::kBuf), in_end = word(lzma::kBufEnd);
  const uint32_t count = lzma::Probs(lc, lp);
  if (s.state >= lzma::kStates || s.dic_pos >= s.limit || s.limit > s.dic_size || s.check_dic_size > s.dic_size ||
      (!s.check_dic_size && uint64_t(s.processed) + (s.limit - s.dic_pos) > s.dic_size) || in > in_end || (probs & 1) ||
      !IsPlainMemory(probs, 2 * count) || !IsPlainMemory(dic, s.dic_size) || !IsPlainMemory(in, in_end - in) ||
      !LzmaApart(probs, 2 * count, dic, s.dic_size) || !LzmaApart(probs, 2 * count, call.decoder, lzma::kSize) ||
      !LzmaApart(dic, s.dic_size, call.decoder, lzma::kSize) || !LzmaApart(probs, 2 * count, in, in_end - in))
    return LzmaOutcome::kDeclined;
  s.dic = memory.Host(dic);
  LzmaRange<LzmaGuestProbs> r{
      {memory.Host(probs)}, word(lzma::kRange), word(lzma::kCode), memory.Host(in), memory.Host(in) + (in_end - in)};
  const bool copied = count <= lzma::kCopiedProbs && s.limit - s.dic_pos >= lzma::kCopyFrom;
  const LzmaEnd end = copied ? LzmaRunCopied(memory.Host(probs), count, r, s) : LzmaRun(r, s);
  r3 = end == LzmaEnd::kBad;
  if (end == LzmaEnd::kBad) return LzmaOutcome::kDone;
  put(lzma::kDicPos, s.dic_pos), put(lzma::kProcessed, s.processed);
  if (end == LzmaEnd::kInput) return LzmaOutcome::kDone;
  put(lzma::kRange, r.range), put(lzma::kCode, r.code), put(lzma::kState, s.state);
  for (uint32_t i = 0; i < 4; ++i) put(lzma::kReps + 4 * i, s.reps[i]);
  return LzmaOutcome::kDone;
}
#undef ANY360_LZMA_INLINE

}  // namespace any360::xdk
