// zlib 1.2.3's inflate_fast(strm, start), native: the decoding loop of inflate() in every title that links zlib 1.2
// (where each title has it: db/xdk_seed.json). zlib 1.1.4's, of six arguments, is any360/xdk/zlib.h. Its model, the
// function's own PowerPC step by step, is any360/xdk/zlib_123_reference.h; the registers and the layout are described
// there. What differs from one title's build to another is InflateFast123Build.
//
// What it takes and what it leaves:
// - It declines (returns false, nothing written, the function's own code runs) a call whose state is outside what
//   inflate() gives it: under 6 bytes of input or 258 of room, a bit count over 31 or bits above it, lookup bits above
//   10, a window whose counts pass its size, a range that is not plain memory, or output over anything it reads
//   (input, window, tables, state, stream, the stack's slots).
// - Every other call it does whole, the errors with their message included. Two loops share the work:
//   - the fast one takes the symbols zlib's tables give, away from the ends of the input and of the output, on a
//     64-bit bit buffer. Beside it goes the bit count the function would have (`bits`): the function leaves on the
//     bytes it has read ahead, so the symbol it stops at depends on it;
//   - the plain one does what the PowerPC does, one step at a time, on the function's own 32-bit buffer. It takes the
//     last symbols, the ends of blocks, the invalid codes, and any entry zlib's tables do not have.
// - It reads no byte past the input's end and writes no byte the function does not write: a copy stores whole blocks
//   inside its own bytes only.
// - It writes the output, the stream's and the state's fields and the table entry the function keeps at r1 - 144. The
//   registers saved below r1 are the binding's to write (any360/host/xdk_natives.h).
// Allocates nothing.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>

#include <emmintrin.h>

#include "any360/xdk/crt.h"
#include "any360/xdk/zlib.h"

namespace any360::xdk {

struct InflateFast123Build {
  uint32_t far_message = 0;       // "invalid distance too far back"
  uint32_t distance_message = 0;  // "invalid distance code"
  uint32_t literal_message = 0;   // "invalid literal/length code"
  uint8_t save_first = 16;        // the first register __savegprlr_N keeps below r1
  uint8_t bad_mode = 27;          // the state's mode after an invalid code (zlib 1.2.5: 29)
  bool value_first = false;       // a table entry is value, operation, bits (else operation, bits, value)
  bool spills = true;             // the last table entry read is left at r1 - 144
  bool checks_sane = false;       // zlib 1.2.5: a distance too far back is an error only when state + 7104 is set
};

namespace detail {

// The registers of the function's loop, as host values: the next byte to read and to write.
struct Inflate123State {
  uint32_t in, out, hold, bits, entry;
};

// The function's loop from its test (in < last && out < end), and its way out. `s.entry`: the last table
// entry read, 0 when none has been.
template <bool kValueFirst>
[[gnu::noinline]] inline void Inflate123Plain(const Memory& memory, uint32_t strm, uint32_t state, uint32_t begin,
                                              uint32_t last, uint32_t end, const InflateFast123Build& build,
                                              Inflate123State& s) {
  const auto slw = [](uint32_t v, uint32_t n) -> uint32_t { return (n & 32) ? 0 : v << (n & 31); };
  uint32_t in = s.in, out = s.out, hold = s.hold, bits = s.bits, word = s.entry;
  const uint32_t wsize = GuestLoad32(memory, state + 40), whave = GuestLoad32(memory, state + 44);
  const uint32_t write = GuestLoad32(memory, state + 48), window = GuestLoad32(memory, state + 52);
  const uint32_t lens = GuestLoad32(memory, state + 76), dists = GuestLoad32(memory, state + 80);
  const uint32_t lens_mask = (1u << GuestLoad32(memory, state + 84)) - 1;
  const uint32_t dists_mask = (1u << GuestLoad32(memory, state + 88)) - 1;
  uint32_t op = 0, value = 0, message = 0;
  const auto byte_in = [&] { hold += slw(*memory.Host(in++), bits), bits += 8; };
  const auto entry = [&](uint32_t table, uint32_t index) {
    word = GuestLoad32(memory, table + (index << 2));
    uint32_t drop;
    if constexpr (kValueFirst) {
      value = word >> 16, op = (word >> 8) & 255, drop = word & 255;
    } else {
      op = word >> 24, drop = (word >> 16) & 255, value = word & 0xFFFF;
    }
    hold = Srw(hold, drop), bits -= drop;
  };
  const auto copy = [&](uint32_t from, uint32_t count) {
    for (; count; --count) *memory.Host(out++) = *memory.Host(from++);
  };
  while (in < last && out < end) {
    if (bits < 15) byte_in(), byte_in();
    entry(lens, hold & lens_mask);
    while (op && !(op & 16)) {
      if (op & 64) {
        if (op & 32) {
          GuestStore32(memory, state, 11);
          goto leave;
        }
        message = build.literal_message;
        goto bad;
      }
      entry(lens, ((slw(1, op) - 1) & hold) + value);
    }
    if (op == 0) {
      *memory.Host(out++) = uint8_t(value);
      continue;
    }
    {
      uint32_t length = value, extra = op & 15;
      if (extra) {
        if (bits < extra) byte_in();
        length += ((1u << extra) - 1) & hold;
        bits -= extra, hold >>= extra;
      }
      if (bits < 15) byte_in(), byte_in();
      entry(dists, hold & dists_mask);
      while (!(op & 16)) {
        if (op & 64) {
          message = build.distance_message;
          goto bad;
        }
        entry(dists, ((slw(1, op) - 1) & hold) + value);
      }
      extra = op & 15;
      if (bits < extra) {
        byte_in();
        if (bits < extra) byte_in();
      }
      const uint32_t distance = value + (((1u << extra) - 1) & hold);
      bits -= extra, hold >>= extra;
      const uint32_t written = out - begin;
      if (distance > written) {
        uint32_t back = distance - written;
        if (back > whave && (!build.checks_sane || GuestLoad32(memory, state + 7104) != 0)) {
          message = build.far_message;
          goto bad;
        }
        // The window's bytes end at `write`; what is older is at its end.
        uint32_t from = window + (write == 0 ? wsize - back : write < back ? wsize + write - back : write - back);
        if (write != 0 && write < back) {
          back -= write;
          if (back < length) {
            length -= back;
            copy(from, back);
            from = window, back = write;
          } else {
            back = length;
          }
        }
        if (back < length) {
          length -= back;
          copy(from, back);
          from = out - distance;
        }
        copy(from, length);
      } else {
        copy(out - distance, length);
      }
    }
  }
  goto leave;
bad:
  GuestStore32(memory, strm + 24, message);
  GuestStore32(memory, state, build.bad_mode);
leave:
  s = {in, out, hold, bits, word};
}

// `count` bytes (3 to 258) from `from` to `to`, `apart` bytes ahead of it, as a copy a byte at a time gives them: each
// store inside [to, to + count).
inline void Inflate123Copy(uint8_t* to, const uint8_t* from, size_t apart, size_t count) {
  const auto load = [](const uint8_t* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); };
  const auto store = [](uint8_t* p, __m128i v) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v); };
  if (apart >= count || apart >= 16) [[likely]] {
    if (count >= 16) {
      size_t i = 0;
      do store(to + i, load(from + i)), i += 16;
      while (i + 16 <= count);
      if (i != count) store(to + count - 16, load(from + count - 16));
      return;
    }
    if (count >= 8) {
      const uint64_t a = Load64(from), b = Load64(from + count - 8);
      std::memcpy(to, &a, 8), std::memcpy(to + count - 8, &b, 8);
      return;
    }
    if (count >= 4) {
      const uint32_t a = Load32(from), b = Load32(from + count - 4);
      std::memcpy(to, &a, 4), std::memcpy(to + count - 4, &b, 4);
      return;
    }
    to[0] = from[0], to[1] = from[1], to[2] = from[2];
    return;
  }
  if (apart == 1) {
    std::memset(to, from[0], count);
    return;
  }
  // A repeated pattern of 2 to 15 bytes, longer than itself: what is written doubles until 16 bytes are apart.
  size_t done = 0;
  while (apart < 16) {
    const size_t part = std::min(apart, count - done);
    for (size_t i = 0; i < part; ++i) to[done + i] = from[i];
    done += part;
    if (done == count) return;
    apart += part;
  }
  for (; done + 16 <= count; done += 16) store(to + done, load(to + done - apart));
  for (; done < count; ++done) to[done] = to[done - apart];
}

}  // namespace detail

// The call that meets the end of its block at its first symbol: it moves the input on and marks the block's end,
// whatever the output and the window are. `word`: that symbol's entry, `hold` and `bits` with the `taken` bytes in.
template <bool kValueFirst>
[[gnu::noinline, gnu::cold]] inline bool InflateFast123Empty(const Memory& memory, uint32_t strm, uint32_t state,
                                                             uint32_t r1, const InflateFast123Build& build,
                                                             uint32_t next_in, uint32_t avail_in, uint32_t hold,
                                                             uint32_t bits, uint32_t taken, uint32_t word) {
  using detail::GuestStore32;
  const uint32_t drop = kValueFirst ? word & 255 : (word >> 16) & 255;
  if (drop > bits) return false;
  hold >>= drop, bits -= drop;
  const uint32_t whole = bits >> 3, in = next_in + taken - whole;
  bits -= whole << 3;
  GuestStore32(memory, state, 11);
  GuestStore32(memory, strm + 0, in);
  GuestStore32(memory, strm + 4, next_in + avail_in - in);
  GuestStore32(memory, state + 56, hold & ((1u << bits) - 1));
  GuestStore32(memory, state + 60, bits);
  if (build.spills) GuestStore32(memory, r1 - 144, word);
  return true;
}

template <bool kValueFirst>
[[gnu::noinline]] inline bool InflateFast123Form(const Memory& memory, uint32_t strm, uint32_t start, uint32_t r1,
                                                 const InflateFast123Build& build) {
  using detail::GuestLoad32;
  using detail::GuestStore32;
  if (!IsPlainMemory(strm, 32)) return false;
  const uint32_t state = GuestLoad32(memory, strm + 28);
  if (!IsPlainMemory(state, 7108) || !IsPlainMemory(r1 - 144, 144)) return false;
  const uint32_t next_in = GuestLoad32(memory, strm), avail_in = GuestLoad32(memory, strm + 4);
  const uint32_t next_out = GuestLoad32(memory, strm + 12), avail_out = GuestLoad32(memory, strm + 16);
  const uint32_t wsize = GuestLoad32(memory, state + 40), whave = GuestLoad32(memory, state + 44);
  const uint32_t write = GuestLoad32(memory, state + 48), window = GuestLoad32(memory, state + 52);
  const uint32_t hold = GuestLoad32(memory, state + 56), bits = GuestLoad32(memory, state + 60);
  const uint32_t lens = GuestLoad32(memory, state + 76), dists = GuestLoad32(memory, state + 80);
  const uint32_t lens_bits = GuestLoad32(memory, state + 84), dists_bits = GuestLoad32(memory, state + 88);
  // The first symbol, looked at for the end of the block alone.
  if (avail_in >= 6 && bits <= 31 && !(hold >> bits) && lens_bits <= 10 && IsPlainMemory(next_in, avail_in)) {
    uint32_t first = hold, held = bits, taken = 0;
    if (held < 15) {
      first += uint32_t(*memory.Host(next_in)) << held;
      first += uint32_t(*memory.Host(next_in + 1)) << (held + 8);
      held += 16, taken = 2;
    }
    const uint32_t at = lens + ((first & ((1u << lens_bits) - 1)) << 2);
    if (IsPlainMemory(at, 4)) {
      const uint32_t word = GuestLoad32(memory, at);
      const uint32_t op = kValueFirst ? (word >> 8) & 255 : word >> 24;
      if ((op & (16 | 32 | 64)) == (32 | 64)) [[unlikely]] {
        if (InflateFast123Empty<kValueFirst>(memory, strm, state, r1, build, next_in, avail_in, first, held, taken,
                                             word)) {
          return true;
        }
      }
    }
  }
  constexpr uint32_t kTable = 2048 * 4;  // more than zlib's largest tables
  if (avail_in < 6 || avail_out < 258 || start < avail_out || bits > 31 || (hold >> bits) || lens_bits > 10 ||
      dists_bits > 10 || whave > wsize || write > wsize || next_out < start - avail_out) {
    return false;
  }
  const uint32_t begin = next_out - (start - avail_out);  // the first byte this inflate() wrote
  if (!IsPlainMemory(next_in, avail_in) || !IsPlainMemory(begin, start) || !IsPlainMemory(window, wsize) ||
      !IsPlainMemory(lens, kTable) || !IsPlainMemory(dists, kTable)) {
    return false;
  }
  const auto over = [&](uint32_t a, uint32_t size) {
    return a < uint64_t(next_out) + avail_out && next_out < uint64_t(a) + size;
  };
  if (over(next_in, avail_in) || over(window, wsize) || over(lens, kTable) || over(dists, kTable) || over(state, 7108) ||
      over(strm, 56) || over(r1 - 144, 144)) {
    return false;
  }

  detail::Inflate123State s{next_in, next_out, hold, bits, 0};
  const uint32_t last = next_in + avail_in - 5, end = next_out + avail_out - 257;
  uint32_t entry = 0;  // the last one read, as the host loads it
  if (avail_in >= 24 && avail_out >= 262) {
    const uint8_t* const in_begin = memory.Host(next_in);
    const uint8_t* const in_end = in_begin + avail_in - 16;  // two refills from here stay inside the input
    uint8_t* const out_begin = memory.Host(next_out);
    uint8_t* const out_end = out_begin + avail_out - 257 - 1;  // a literal before it does not reach the end
    const uint8_t* const lens_table = memory.Host(lens);
    const uint8_t* const dists_table = memory.Host(dists);
    const uint8_t* const window_begin = memory.Host(window);
    const size_t earlier = next_out - begin;
    const uint64_t lens_mask = (1u << lens_bits) - 1, dists_mask = (1u << dists_bits) - 1;
    const uint8_t* in = in_begin;
    uint8_t* out = out_begin;
    uint64_t buffer = hold;
    uint32_t have = bits;   // the buffer's bits (what is above them is the input's too)
    uint32_t count = bits;  // the function's

    const auto refill = [&] {
      buffer |= detail::Load64(in) << have;
      in += (63 - have) >> 3;
      have |= 56;
    };
    const auto top_up = [](uint32_t c) { return c + (((c - 15) >> 27) & 16); };  // under 15 bits, two bytes more
    const auto load = [](const uint8_t* table, uint64_t index) { return detail::Load32(table + index * 4); };
    // An entry's fields; the bits are a shift's amount, which takes its low 6 bits only.
    const auto drop = [](uint32_t e) { return kValueFirst ? e >> 24 : (e >> 8) & 255; };
    const auto operation = [](uint32_t e) { return kValueFirst ? (e >> 16) & 255 : e & 255; };
    const auto value_of = [](uint32_t e) -> uint32_t {
      return std::byteswap(uint16_t(kValueFirst ? e : e >> 16));
    };
    // A literal of the first table, its bits 15 at most.
    const auto is_literal = [](uint32_t e) { return (e & (kValueFirst ? 0xF0FF0000u : 0x0000F0FFu)) == 0; };
    const auto literal_of = [](uint32_t e) { return uint8_t(kValueFirst ? e >> 8 : e >> 24); };

    while (in <= in_end && out < out_end) {
      refill();
      uint32_t e = load(lens_table, buffer & lens_mask);
      count = top_up(count);
      if (is_literal(e)) {
        buffer >>= drop(e), have -= drop(e), count -= drop(e);
        *out++ = literal_of(e);
        entry = e;
        e = load(lens_table, buffer & lens_mask);
        count = top_up(count);
        if (is_literal(e)) {
          buffer >>= drop(e), have -= drop(e), count -= drop(e);
          *out++ = literal_of(e);
          entry = e;
          continue;
        }
        refill();
      }
      // Not a literal of the first table: the symbol is read whole on copies, then taken.
      uint64_t b = buffer;
      uint32_t c = count, op = operation(e);
      b >>= drop(e), c -= drop(e);
      if (int32_t(c) < 0) break;
      if (!(op & 16)) {
        if (op - 1 > 14) break;  // the end of the block, an invalid code: the plain loop's
        const uint64_t index = value_of(e) + (b & ((1u << op) - 1));
        if (index >= kTable / 4) break;
        e = load(lens_table, index);
        op = operation(e);
        b >>= drop(e), c -= drop(e);
        if (int32_t(c) < 0) break;
        if (op == 0) {
          have -= count - c, count = c, buffer = b;
          *out++ = literal_of(e);
          entry = e;
          continue;
        }
        if (!(op & 16)) break;
      }
      uint32_t extra = op & 15;
      const uint32_t length = value_of(e) + uint32_t(b & ((1u << extra) - 1));
      b >>= extra;
      uint32_t used = count - c + extra;
      c += c < extra ? 8 : 0;
      if (c < extra) break;
      c = top_up(c - extra);
      e = load(dists_table, b & dists_mask);
      op = operation(e);
      b >>= drop(e), c -= drop(e), used += drop(e);
      if (!(op & 16)) {
        if (op > 15) break;
        const uint64_t index = value_of(e) + (b & ((1u << op) - 1));
        if (index >= kTable / 4) break;
        e = load(dists_table, index);
        op = operation(e);
        b >>= drop(e), c -= drop(e), used += drop(e);
        if (!(op & 16)) break;
      }
      if (int32_t(c) < 0) break;
      extra = op & 15;
      const uint32_t distance = value_of(e) + uint32_t(b & ((1u << extra) - 1));
      used += extra;
      if (used > 48 || length - 3 > 255) break;
      if (c < extra) c += 8;
      if (c < extra) c += 8;
      c -= extra;
      const size_t written = size_t(out - out_begin) + earlier;
      if (size_t(distance) - 1 >= written) {
        // From the window: its bytes end at `write`, what is older is at its end.
        uint32_t back = distance - uint32_t(written), left = length;
        if (distance == 0 || back > whave) break;
        uint8_t* to = out;
        if (back > write) {
          const uint32_t older = back - write, part = std::min(older, left);
          std::memcpy(to, window_begin + wsize - older, part);
          to += part, left -= part, back = write;
        }
        if (left && back) {
          const uint32_t part = std::min(back, left);
          std::memcpy(to, window_begin + write - back, part);
          to += part, left -= part;
        }
        for (; left; --left, ++to) *to = *(to - distance);
      } else {
        detail::Inflate123Copy(out, out - distance, distance, length);
      }
      out += length;
      buffer = b >> extra, have -= used, count = c;
      entry = e;
    }
    // The function's own buffer, at the symbol where the fast loop stopped.
    buffer &= (uint64_t(1) << have) - 1;
    // The byte count its bits need, given back or read.
    while (have >= count + 8) have -= 8, --in;
    while (have < count) buffer |= uint64_t(*in++) << have, have += 8;
    s.in = next_in + uint32_t(in - in_begin), s.out = next_out + uint32_t(out - out_begin);
    s.hold = uint32_t(buffer & ((uint64_t(1) << count) - 1)), s.bits = count;
    s.entry = std::byteswap(entry);
  }
  detail::Inflate123Plain<kValueFirst>(memory, strm, state, begin, last, end, build, s);

  const uint32_t whole = s.bits >> 3;
  s.in -= whole, s.bits -= whole << 3;
  GuestStore32(memory, strm + 0, s.in);
  GuestStore32(memory, strm + 4, last - s.in + 5);
  GuestStore32(memory, strm + 12, s.out);
  GuestStore32(memory, strm + 16, end - s.out + 257);
  GuestStore32(memory, state + 56, s.hold & ((1u << s.bits) - 1));
  GuestStore32(memory, state + 60, s.bits);
  if (build.spills) GuestStore32(memory, r1 - 144, s.entry);
  return true;
}

// r3 the stream, r4 the avail_out inflate() was entered with, r1 the stack pointer. False: declined, nothing written.
inline bool InflateFast123(const Memory& memory, uint32_t strm, uint32_t start, uint32_t r1,
                           const InflateFast123Build& build) {
  return build.value_first ? InflateFast123Form<true>(memory, strm, start, r1, build)
                           : InflateFast123Form<false>(memory, strm, start, r1, build);
}

}  // namespace any360::xdk
