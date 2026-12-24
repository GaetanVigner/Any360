// XAudio's submit of its XMA contexts to the decoder (named after what it does; its name is not in the titles): Fable
// II sub_82CD42B8, SmackDown vs. Raw 2009 sub_8275A458, Mirror's Edge sub_8282C598, GTA IV sub_8216C968, Burnout
// Paradise sub_825E2290 and sub_886B0530, Crackdown sub_82A52850, Forza Motorsport 2 sub_823E9AC8, Call of Duty:
// Black Ops sub_8253C0B0, Split/Second sub_88DBEA70, The Simpsons Game sub_82C4B4C8, Test Drive Unlimited
// sub_826A88F8, Sonic the Hedgehog sub_8255CF10: the same loads, stores and register writes in every build. r3 the
// list: +0 the count of entries, +4 its flags, +8 the entries, 96 bytes each: +0 a word (its bits give the bytes of
// the buffer to flush, rotl(word, 18) & 0x1F00), +64 the address of the decoder's context, +68 the buffer, +80 the
// context's index (16 bits).
//
// What it does, in order:
//   1. Flushes each entry's buffer from the data cache (dcbf: nothing on the host).
//   2. With the flag 0x20000: each entry's first 48 bytes (three vectors) copied to its decoder context (the
//      addresses' low four bits dropped, as lvx128 / stvx do), the count and the entries read again each entry.
//   3. Each entry's context kicked: 1 << (index & 31) written to the XMA register 0x7FEA1940 + 4 * (index >> 5)
//      (stwbrx: the value the runtime's store gets is that word byte-swapped), the count and the entries read again
//      each entry.
//   4. The flags 0x30000 cleared; returns r3 = 0.
//
// Builds differ in the registers they leave (none read by their callers: tools/callee_registers.py) and in what they
// keep on the stack (XAudioXmaSubmitStack): kNone; kFlushLocals (The Simpsons Game: the flush loop's entry, line,
// buffer and size at r1 - 12, - 16, - 8, - 4); kSpills (Test Drive Unlimited, Sonic the Hedgehog: r3 at r1 + 20, the
// last context's address at r1 - 16 when a context was copied).
//
// The register writes are the host's part: `registers.Store32(address, value)` with the address and the value the
// title's MMIO store gets.
//
// Declined (nothing written): memory that is not plain (the list, the entries, the contexts copied to, the stack
// slots), more than kXAudioXmaSubmitMaxEntries entries, a context copied over the list, the entries or the stack
// slots, an entry list or a stack slot over the list.
#pragma once

#include <cstdint>
#include <cstring>

#include "crt.h"
#include "xaudio_mix.h"

namespace any360::xdk {

enum class XAudioXmaSubmitStack : uint8_t { kNone, kFlushLocals, kSpills };

inline constexpr uint32_t kXAudioXmaSubmitEntry = 96;
inline constexpr uint32_t kXAudioXmaSubmitMaxEntries = 4096;
inline constexpr uint32_t kXAudioXmaSubmitCopy = 0x20000u, kXAudioXmaSubmitClear = 0x30000u;
inline constexpr uint32_t kXAudioXmaKickRegister = 0x7FEA1940u;

struct XAudioXmaSubmitLayout {
  static constexpr uint32_t kCount = 0, kFlags = 4, kEntries = 8;
};
struct XAudioXmaEntryLayout {
  static constexpr uint32_t kFlushWord = 0, kContext = 64, kBuffer = 68, kIndex = 80;
};

namespace detail {

inline uint16_t LoadBE16(const Memory& m, uint32_t at) {
  uint16_t v;
  std::memcpy(&v, m.Host(at), 2);
  return std::byteswap(v);
}

// The stack slots a build writes: [at, at + size) pairs, up to two.
inline uint32_t XAudioXmaStackSlots(XAudioXmaSubmitStack stack, uint32_t r1, Range (&slots)[2]) {
  switch (stack) {
    case XAudioXmaSubmitStack::kFlushLocals: slots[0] = {r1 - 16, 16}; return 1;
    case XAudioXmaSubmitStack::kSpills: slots[0] = {r1 + 20, 4}, slots[1] = {r1 - 16, 4}; return 2;
    default: return 0;
  }
}

}  // namespace detail

// The checks: true when the call is the native's (it then writes the list's flags, the contexts and the slots).
inline bool XAudioXmaSubmitAccepts(const Memory& m, uint32_t list, uint32_t r1, XAudioXmaSubmitStack stack) {
  using L = XAudioXmaSubmitLayout;
  using E = XAudioXmaEntryLayout;
  const Range header{list, 12};
  if (!detail::PlainRange(header)) return false;
  const uint32_t count = detail::LoadBE32(m, list + L::kCount);
  const uint32_t flags = detail::LoadBE32(m, list + L::kFlags);
  const uint32_t entries = detail::LoadBE32(m, list + L::kEntries);
  if (count > kXAudioXmaSubmitMaxEntries) return false;
  const Range table{entries & ~0xFu, count * kXAudioXmaSubmitEntry + 16};
  if (count && (!detail::PlainRange(table) || detail::Overlap(table, header))) return false;
  Range slots[2];
  const uint32_t n_slots = detail::XAudioXmaStackSlots(stack, r1, slots);
  for (uint32_t s = 0; s < n_slots; ++s) {
    if (!detail::PlainRange(slots[s]) || detail::Overlap(slots[s], header) ||
        (count && detail::Overlap(slots[s], table))) {
      return false;
    }
  }
  const bool copy = (flags & kXAudioXmaSubmitCopy) != 0 && count != 0;
  if (copy) {
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t e = entries + kXAudioXmaSubmitEntry * i;
      const Range to{detail::LoadBE32(m, e + E::kContext) & ~0xFu, 48};
      if (!detail::PlainRange(to) || detail::Overlap(to, header) || detail::Overlap(to, table)) return false;
      for (uint32_t s = 0; s < n_slots; ++s) {
        if (detail::Overlap(to, slots[s])) return false;
      }
    }
  }
  return true;
}

template <class Registers>
inline bool XAudioXmaSubmit(const Memory& m, uint32_t list, uint32_t r1, XAudioXmaSubmitStack stack,
                            Registers& registers) {
  using L = XAudioXmaSubmitLayout;
  using E = XAudioXmaEntryLayout;
  if (!XAudioXmaSubmitAccepts(m, list, r1, stack)) return false;
  const uint32_t count = detail::LoadBE32(m, list + L::kCount);
  const uint32_t entries = detail::LoadBE32(m, list + L::kEntries);
  const bool copy = (detail::LoadBE32(m, list + L::kFlags) & kXAudioXmaSubmitCopy) != 0 && count != 0;

  if (stack == XAudioXmaSubmitStack::kFlushLocals) {
    detail::StoreBE32(m, r1 - 12, 0);
    if (count) {
      const uint32_t last = entries + kXAudioXmaSubmitEntry * (count - 1);
      const uint32_t word = detail::LoadBE32(m, last + E::kFlushWord);
      const uint32_t size = ((word << 18) | (word >> 14)) & 0x1F00u;
      detail::StoreBE32(m, r1 - 16, (size + 127) & ~127u);
      detail::StoreBE32(m, r1 - 8, detail::LoadBE32(m, last + E::kBuffer));
      detail::StoreBE32(m, r1 - 4, size);
      detail::StoreBE32(m, r1 - 12, count);
    }
  } else if (stack == XAudioXmaSubmitStack::kSpills) {
    detail::StoreBE32(m, r1 + 20, list);
  }
  if (copy) {
    uint32_t context = 0;
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t e = entries + kXAudioXmaSubmitEntry * i;
      context = detail::LoadBE32(m, e + E::kContext);
      uint8_t bytes[48];
      std::memcpy(bytes, m.Host(e & ~0xFu), 48);
      std::memcpy(m.Host(context & ~0xFu), bytes, 48);
    }
    if (stack == XAudioXmaSubmitStack::kSpills) detail::StoreBE32(m, r1 - 16, context);
  }
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t index = detail::LoadBE16(m, entries + kXAudioXmaSubmitEntry * i + E::kIndex);
    registers.Store32(kXAudioXmaKickRegister + 4 * (index >> 5), std::byteswap(1u << (index & 31)));
  }
  detail::StoreBE32(m, list + L::kFlags, detail::LoadBE32(m, list + L::kFlags) & ~kXAudioXmaSubmitClear);
  return true;
}

}  // namespace any360::xdk
