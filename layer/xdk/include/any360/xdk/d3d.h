// any360::xdk: the XDK's D3D runtime's waits for the GPU, made to sleep instead of spinning. The rule this follows:
// docs/NATIVE_FUNCTIONS.md.
#pragma once

#include <array>
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>

#include "crt.h"
#include "d3d_records.h"

namespace any360::xdk {

// The D3D runtime's upload of the shader constants a 64-bit mask marks as changed (named after what it does): r3
// the device, r4 the mask (bit 63 first), r5 the register index of the mask's first bit, r6 the constants (64 bytes,
// four vectors, a bit). For each run of set bits it writes into the command buffer a header
// ((words - 1) << 16 | index) and the run's constants, the header placed so that the constants start on 16 bytes
// (type-2 packets, 0x80000000, before it as needed); the buffer's write pointer (the last word written) and its end
// are the device's words at `cursor_offset` and `cursor_offset + 4` (48 in Crackdown's runtime, 40 in Test Drive
// Unlimited's). The constants are copied as they are, their source rounded down to 16 bytes as lvx128 does. A run
// with no room before the buffer's end goes to a function of the runtime that makes room: such a call, and a mask
// of 0 (the function would loop for ever: its callers never pass one), are declined, and so is memory that is not
// plain. Leaves r4 the write pointer and r5 the index after the last run.
namespace detail {

inline bool Disjoint(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size) {
  return uint64_t(a) + a_size <= b || uint64_t(b) + b_size <= a;
}

// A call planned without walking its runs. The write pointer only grows, so each run's room test is stricter than
// the one before: the last run's decides them all. The last run's start comes from the mask: its set bits, its runs
// (a run starts at a set bit whose next higher bit is clear) and the length of its lowest run.
struct UploadPlan {
  uint32_t cursor = 0, end = 0, final_cursor = 0, source_at = 0, source_size = 0;
  uint64_t index_after = 0;
};
struct MaskShape {
  uint32_t ones, runs, last_run, first, past_last;  // first: the first set bit's place (bit 63 = 0); past_last: after the last
};
inline MaskShape ShapeOf(uint64_t mask) {
  const uint32_t low = uint32_t(std::countr_zero(mask));
  return {uint32_t(std::popcount(mask)), uint32_t(std::popcount(mask & ~(mask >> 1))),
          uint32_t(std::countr_zero(~(mask >> low))), uint32_t(std::countl_zero(mask)), 64 - low};
}
// The device's pointer and end, and what any plan declines: a mask of 0, a pointer not on 4 bytes.
inline bool LoadCursor(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask, UploadPlan& plan) {
  if (!mask || !IsPlainMemory(device + cursor_offset, 8)) return false;
  plan.cursor = std::byteswap(Load32(memory.Host(device + cursor_offset)));
  plan.end = std::byteswap(Load32(memory.Host(device + cursor_offset + 4)));
  return (plan.cursor & 3) == 0;
}
// The buffer's words written, the source read and the device's two words: plain and apart.
inline bool Apart(const UploadPlan& plan, uint32_t device, uint32_t cursor_offset) {
  const uint32_t written_at = plan.cursor + 4, written = plan.final_cursor - plan.cursor;
  return IsPlainMemory(written_at, written) && IsPlainMemory(plan.source_at, plan.source_size) &&
         Disjoint(written_at, written, plan.source_at, plan.source_size) &&
         Disjoint(written_at, written, device + cursor_offset, 8);
}

// 64 bytes a bit: the first run's header placed so that its constants start on 16 bytes (pads from the pointer's
// alignment), every later one after 3 pads (a run ends 12 bytes past 16). A run's room test: the pointer plus
// (words + 3) * 4 below the end.
inline bool PlanD3dConstants(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask,
                             uint64_t index, uint32_t source, UploadPlan& plan) {
  if (!LoadCursor(memory, device, cursor_offset, mask, plan)) return false;
  const MaskShape s = ShapeOf(mask);
  const uint32_t misalign = plan.cursor & 15;
  const uint64_t first_pads = misalign == 4 ? 1 : misalign == 0 ? 2 : misalign == 12 ? 3 : 0;
  const uint64_t last_pads = s.runs == 1 ? first_pads : 3;
  const uint64_t final_cursor = uint64_t(plan.cursor) + 4 * first_pads + 4 + 64ull * s.ones + 16ull * (s.runs - 1);
  const uint64_t last_start = final_cursor - 64ull * s.last_run - 4 * last_pads - 4;
  if (final_cursor >= 0x100000000ull || last_start + 64ull * s.last_run + 12 >= plan.end) return false;
  plan.final_cursor = uint32_t(final_cursor);
  plan.index_after = index + 16ull * s.past_last;
  plan.source_at = (source & ~0xFu) + 64 * s.first;
  plan.source_size = 64 * (s.past_last - s.first);
  return Apart(plan, device, cursor_offset);
}

// 4 bytes a bit: a header and the run's words, no pads. A run's room test: the pointer plus the run's bytes (header
// not counted) below the end.
inline bool PlanD3dWords(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask, uint64_t index,
                         uint32_t source, UploadPlan& plan) {
  if (!LoadCursor(memory, device, cursor_offset, mask, plan)) return false;
  const MaskShape s = ShapeOf(mask);
  const uint64_t final_cursor = uint64_t(plan.cursor) + 4ull * (s.ones + s.runs);
  if (final_cursor >= 0x100000000ull || final_cursor - 4 >= plan.end) return false;  // the last run's start + its words
  plan.final_cursor = uint32_t(final_cursor);
  plan.index_after = index + s.past_last;
  plan.source_at = source + 4 * s.first;
  plan.source_size = 4 * (s.past_last - s.first);
  return Apart(plan, device, cursor_offset);
}

// The runs, from the first set bit: `visit(skip, run)` with the clear bits before each run and the run's length.
template <class Visit>
void ForEachRun(uint64_t mask, Visit&& visit) {
  uint64_t bits = mask;
  while (bits) {
    const uint32_t skip = uint32_t(std::countl_zero(bits));
    bits <<= skip;
    const uint32_t run = uint32_t(std::countl_zero(~bits));  // 64 when every bit left is set
    visit(skip, run);
    bits = run == 64 ? 0 : bits << run;
  }
}

}  // namespace detail

inline bool D3dDirtyConstantsAccepts(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask,
                                     uint64_t index, uint32_t source, Range& write) {
  detail::UploadPlan plan;
  if (!detail::PlanD3dConstants(memory, device, cursor_offset, mask, index, source, plan)) return false;
  write = {plan.cursor + 4, plan.final_cursor - plan.cursor};  // the buffer's words written; the device's pointer apart
  return true;
}

// r4 and r5 as the function leaves them in `cursor_register` and `index` (r5 coming in).
inline bool D3dDirtyConstants(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask,
                              uint64_t& index, uint32_t source, uint64_t& cursor_register) {
  detail::UploadPlan plan;
  // Planned first: a call is declined before anything is written.
  if (!detail::PlanD3dConstants(memory, device, cursor_offset, mask, index, source, plan)) return false;
  uint32_t cursor = plan.cursor, from = source & ~0xFu, at = uint32_t(index);
  detail::ForEachRun(mask, [&](uint32_t skip, uint32_t run) {
    from += skip * 64, at += skip * 16;
    const uint32_t misalign = cursor & 15;
    const uint32_t pads = misalign == 4 ? 1 : misalign == 0 ? 2 : misalign == 12 ? 3 : 0;
    uint8_t* to = memory.Host(cursor + 4);
    for (uint32_t p = 0; p < pads; ++p, to += 4) detail::Store32(to, 0x00000080u);  // 0x80000000
    detail::Store32(to, std::byteswap(((run * 16 - 1) << 16) | at));
    std::memcpy(to + 4, memory.Host(from), run * 64);
    cursor += 4 * pads + 4 + run * 64, from += run * 64, at += run * 16;
  });
  detail::Store32(memory.Host(device + cursor_offset), std::byteswap(plan.final_cursor));
  cursor_register = plan.final_cursor;
  index = plan.index_after;
  return true;
}

// The same upload for the constants of 4 bytes a bit (named after what it does; Crackdown's sub_826C5B00, Test Drive
// Unlimited's sub_8268DB50, Call of Duty: Black Ops' sub_824B20F0, the same steps; The Simpsons Game's sub_8245E8C8
// too, patched by hand in that port): r3 the device, r4 the mask, r5 the index of its first bit, r6 the words. For
// each run of set bits a header ((words - 1) << 16 | index) and the run's words, no pads; the room test is the
// function's own (the write pointer plus the run's bytes, header not counted, below the end). The same declines as
// above. Leaves r4 the write pointer and r5 the index after the last run.
inline bool D3dDirtyWordsAccepts(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask,
                                 uint64_t index, uint32_t source, Range& write) {
  detail::UploadPlan plan;
  if (!detail::PlanD3dWords(memory, device, cursor_offset, mask, index, source, plan)) return false;
  write = {plan.cursor + 4, plan.final_cursor - plan.cursor};
  return true;
}

inline bool D3dDirtyWords(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask, uint64_t& index,
                          uint32_t source, uint64_t& cursor_register) {
  detail::UploadPlan plan;
  if (!detail::PlanD3dWords(memory, device, cursor_offset, mask, index, source, plan)) return false;
  uint8_t* to = memory.Host(plan.cursor + 4);
  const uint8_t* from = memory.Host(source);
  uint32_t at = uint32_t(index);
  detail::ForEachRun(mask, [&](uint32_t skip, uint32_t run) {
    from += skip * 4, at += skip;
    detail::Store32(to, std::byteswap(((run - 1) << 16) | at));
    to += 4;
    if (run <= 4) {  // most runs: a few words, not worth a call to memcpy
      for (uint32_t w = 0; w < run; ++w) detail::Store32(to + 4 * w, detail::Load32(from + 4 * w));
    } else {
      std::memcpy(to, from, run * 4);
    }
    to += run * 4, from += run * 4, at += run;
  });
  detail::Store32(memory.Host(device + cursor_offset), std::byteswap(plan.final_cursor));
  cursor_register = plan.final_cursor;
  index = plan.index_after;
  return true;
}

// The same uploads written as Any360's register records (d3d_records.h) instead of type-0 packets: a record a run of
// set bits, its registers' values in the host's byte order (swapped from the title's big-endian constants), no pads.
// Declined (false, nothing written) where the PM4 upload is, and when the records would reach the buffer's end (a
// record a run is a word longer than its packet): the caller then writes the PM4 form.
namespace detail {
template <uint32_t kWordsABit>
inline bool UploadAsRecords(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask, uint64_t& index,
                            uint32_t source, uint64_t& cursor_register, const UploadPlan& plan) {
  const MaskShape s = ShapeOf(mask);
  const uint64_t bytes = 4ull * (2ull * s.runs + uint64_t(kWordsABit) * s.ones);
  const uint64_t final_cursor = uint64_t(plan.cursor) + bytes;
  if (final_cursor >= plan.end || !IsPlainMemory(plan.cursor + 4, uint32_t(bytes)) ||
      !Disjoint(plan.cursor + 4, uint32_t(bytes), plan.source_at, plan.source_size) ||
      !Disjoint(plan.cursor + 4, uint32_t(bytes), device + cursor_offset, 8))
    return false;
  uint8_t* to = memory.Host(plan.cursor + 4);
  const uint8_t* from = memory.Host(kWordsABit == 16 ? (source & ~0xFu) : source);
  uint32_t at = uint32_t(index);
  ForEachRun(mask, [&](uint32_t skip, uint32_t run) {
    from += skip * 4 * kWordsABit, at += skip * kWordsABit;
    const uint32_t words = run * kWordsABit;
    Store32(to, std::byteswap(record::Header(record::RegistersWords(words))));
    Store32(to + 4, record::KindWord(record::kRegisters, at));
    to += 8;
    for (uint32_t w = 0; w < words; ++w) Store32(to + 4 * w, std::byteswap(Load32(from + 4 * w)));
    to += 4 * words, from += 4 * words, at += words;
  });
  Store32(memory.Host(device + cursor_offset), std::byteswap(uint32_t(final_cursor)));
  cursor_register = final_cursor;
  index = plan.index_after;
  return true;
}
}  // namespace detail
inline bool D3dDirtyConstantsRecords(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask,
                                     uint64_t& index, uint32_t source, uint64_t& cursor_register) {
  detail::UploadPlan plan;
  if (!detail::PlanD3dConstants(memory, device, cursor_offset, mask, index, source, plan)) return false;
  return detail::UploadAsRecords<16>(memory, device, cursor_offset, mask, index, source, cursor_register, plan);
}
inline bool D3dDirtyWordsRecords(const Memory& memory, uint32_t device, uint32_t cursor_offset, uint64_t mask,
                                 uint64_t& index, uint32_t source, uint64_t& cursor_register) {
  detail::UploadPlan plan;
  if (!detail::PlanD3dWords(memory, device, cursor_offset, mask, index, source, plan)) return false;
  return detail::UploadAsRecords<1>(memory, device, cursor_offset, mask, index, source, cursor_register, plan);
}

// The D3D runtime's copy of a title's shader constants into the device (named after what it does; Crackdown's
// sub_826B2F68, Test Drive Unlimited's sub_8266B808, the same steps in another order): r3 the device, r4 the first
// constant register, r5 the constants (any alignment: lvlx and lvrx), r6 how many (16 bytes each), r7 the dirty bits
// to add. The vectors go to the device + (r4 + 112) * 16 (rounded down to 16 bytes, as stvx does), four at a time
// then one at a time; then the device's first doubleword gets r7 or-ed in. It saves r7 at r1 + 48 (the caller's
// parameter area). Declined: memory that is not plain, a source over the destination or the device's first
// doubleword. r3 is left as it came; the other volatile registers are the function's own.
// `vector_base` is where the registers start in the device (in 16-byte registers: 112 the vertex shader's, 368
// the pixel shader's in Crackdown's runtime), `dirty_offset` where their dirty bits are.
inline bool D3dSetShaderConstantsAccepts(uint64_t device, uint64_t first, uint32_t source, uint32_t count,
                                         uint32_t stack_pointer, Range& write, uint32_t vector_base = 112,
                                         uint32_t dirty_offset = 0) {
  const uint32_t dest = uint32_t(device + ((uint32_t(first + vector_base) << 4) & 0xFFFFFFF0u)) & ~0xFu;
  const uint64_t bytes = uint64_t(count) * 16;
  if (bytes >= 0x100000000ull) return false;
  write = {dest, uint32_t(bytes)};
  const uint32_t d = uint32_t(device + dirty_offset);
  return IsPlainMemory(dest, write.size) && IsPlainMemory(source, write.size) && IsPlainMemory(d, 8) &&
         IsPlainMemory(stack_pointer + 48, 8) && detail::Disjoint(dest, write.size, source, write.size) &&
         detail::Disjoint(dest, write.size, d, 8) && detail::Disjoint(dest, write.size, stack_pointer + 48, 8) &&
         detail::Disjoint(d, 8, stack_pointer + 48, 8);
}
namespace detail {
// The copy once checked: the dirty bits saved at `saved` (r1 + 48), the vectors copied, the dirty bits ORed in.
inline void ShaderConstants(uint8_t* to, const uint8_t* from, uint32_t bytes, uint8_t* saved, uint8_t* bits,
                            uint64_t dirty) {
  Store64(saved, ByteSwap64(dirty));
  std::memcpy(to, from, bytes);
  Store64(bits, ByteSwap64(ByteSwap64(Load64(bits)) | dirty));
}
}  // namespace detail
inline bool D3dSetShaderConstants(const Memory& memory, uint64_t device, uint64_t first, uint32_t source, uint32_t count,
                                  uint64_t dirty, uint32_t stack_pointer, uint32_t vector_base = 112,
                                  uint32_t dirty_offset = 0) {
  Range write;
  if (!D3dSetShaderConstantsAccepts(device, first, source, count, stack_pointer, write, vector_base, dirty_offset))
    return false;
  detail::ShaderConstants(memory.Host(write.at), memory.Host(source), write.size, memory.Host(stack_pointer + 48),
                          memory.Host(uint32_t(device + dirty_offset)), dirty);
  return true;
}

// Every wait of the D3D runtime for the GPU (the ring's read pointer passing a position: room in the ring, the end
// of a frame; a fence; a query's result) is a loop in the caller around one function, the wait's step: r3 is the
// wait's state, whose first word is the device, and it returns nonzero while the wait may go on (zero: the device
// is stopping, or the GPU has not moved for seconds and the step has handled the hang). The caller looks at the word
// it waits for between two steps. On the console the step pauses the hardware thread (db16cyc) before it reads the
// time; recompiled, the pause is nothing and the loop takes a whole processor for as long as the GPU needs.
//
// The step keeps its own code. When it says the wait goes on, the thread sleeps until the GPU's progress count moves
// (a count the GPU side moves after every write the guest can see: the read pointer written back, fences, memory
// writes, interrupts) or `longest` passes, so the step's own checks (the device stopping, the hang) still run.
//
// No wake is lost. The count a thread sleeps on is the one it read at the end of its previous step, before the
// caller looked at its word again: whatever the GPU wrote after that look has moved the count, and the sleep
// returns at once. The first step of a wait finds the count of an earlier wait the same way: it sleeps only if the
// GPU has written nothing since, which the caller's look came after.
struct D3dGpuWait {
  uint64_t seen = ~uint64_t{0};

  // Call after the step's own code returned nonzero. `gpu` has `uint64_t Progress()` and
  // `void WaitProgress(uint64_t seen, std::chrono::microseconds longest)`, which returns as soon as Progress() is not
  // `seen`. Returns whether the count had moved when the sleep ended (false: `longest` passed).
  template <class Gpu>
  bool Sleep(Gpu& gpu, std::chrono::microseconds longest) {
    gpu.WaitProgress(seen, longest);
    const uint64_t now = gpu.Progress();
    const bool moved = now != seen;
    seen = now;
    return moved;
  }
};

// D3DResource_AddRef and D3DResource_Release, the XDK's reference counting of D3D resources (Crackdown sub_826ACC90,
// sub_826ACD08). A resource: +0 its common word (bits 0-3 its type; bit 30 on a type-4 resource: it holds its
// parent), +4 its reference count, +24 the parent. The count changes atomically, as the runtime's lwarx/stwcx. loop
// does (other threads change it at the same time).
//  AddRef: count + 1; when it becomes 1 on a type-4 resource with bit 30, the parent referenced the same way.
//  Release: count - 1; when it becomes 0, the parent released first the same way (a type-4 resource with bit 30),
//  then `destroy(resource, depth)` (the runtime's sub_826AC6C8; depth 0 the resource asked for, 1 its parent...),
//  and 0 back.
// `count` is the runtime's r3 back: the 32-bit count + or - 1 in 64 bits (0 - 1 is -1, 0xFFFFFFFF + 1 is 2^32).
// Declined (false, nothing changed): a resource of the chain the call may reach not 4-byte aligned plain memory, or a
// chain longer than 8 (read before the first change; the runtime's code would follow it into any memory).
namespace detail {
// A big-endian guest word.
inline uint32_t ResourceWord(const Memory& m, uint32_t address) { return std::byteswap(Load32(m.Host(address))); }
inline bool ResourceChainPlain(const Memory& m, uint32_t resource) {
  for (int depth = 0; depth < 8; ++depth) {
    if ((resource & 3) || !IsPlainMemory(resource, 28)) return false;
    const uint32_t word = ResourceWord(m, resource);
    if ((word & 0xF) != 4 || !(word & 0x40000000u)) return true;
    resource = ResourceWord(m, resource + 24);
  }
  return false;
}
// The big-endian word at `address` + delta, atomically (the runtime's lwarx/stwcx. loop); the word before.
inline uint32_t AddToWord(const Memory& m, uint32_t address, uint32_t delta) {
  std::atomic_ref<uint32_t> word(*reinterpret_cast<uint32_t*>(m.Host(address)));
  uint32_t old = word.load(std::memory_order_relaxed);
  while (!word.compare_exchange_weak(old, std::byteswap(std::byteswap(old) + delta), std::memory_order_acq_rel)) {
  }
  return std::byteswap(old);
}
// The reference count (+4) + delta; the 32-bit count before.
inline uint32_t AddToCount(const Memory& m, uint32_t resource, uint32_t delta) { return AddToWord(m, resource + 4, delta); }
inline bool HoldsParent(const Memory& m, uint32_t resource) {
  const uint32_t word = ResourceWord(m, resource);
  return (word & 0xF) == 4 && (word & 0x40000000u);
}
}  // namespace detail

inline bool D3dResourceAddRef(const Memory& m, uint32_t resource, uint64_t& count) {
  if (!detail::ResourceChainPlain(m, resource)) return false;
  count = uint64_t(detail::AddToCount(m, resource, 1)) + 1;
  for (uint32_t r = resource, now = uint32_t(count); now == 1 && detail::HoldsParent(m, r);) {
    r = detail::ResourceWord(m, r + 24);
    now = detail::AddToCount(m, r, 1) + 1;
  }
  return true;
}

namespace detail {
template <class Destroy>
inline uint64_t ReleaseOne(const Memory& m, uint32_t resource, Destroy& destroy, uint32_t depth) {
  const uint64_t now = uint64_t(AddToCount(m, resource, 0xFFFFFFFFu)) - 1;
  if (uint32_t(now) != 0) return now;
  if (HoldsParent(m, resource)) ReleaseOne(m, ResourceWord(m, resource + 24), destroy, depth + 1);
  destroy(resource, depth);
  return 0;
}
}  // namespace detail

template <class Destroy>
inline bool D3dResourceRelease(const Memory& m, uint32_t resource, Destroy&& destroy, uint64_t& count) {
  if (!detail::ResourceChainPlain(m, resource)) return false;
  count = detail::ReleaseOne(m, resource, destroy, 0);
  return true;
}

// The resource unlock (Crackdown sub_826ACB80; The Simpsons Game sub_82441470, Test Drive Unlimited sub_82678F30,
// SmackDown vs. Raw 2009 sub_82252378), the end of every resource's UnlockCpu. The lock count is bits 8-11 of the
// resource's first word, 256 a lock, lowered atomically (other threads lock and unlock at the same time). On the last
// unlock (the field was 1) the locked 128-byte lines are reset to none (0xFFFF0000; a range is first line << 16 | one
// past the last): the head's at +20, then, when the call has a mip tail (r5 not 0), the tail's at +24. The runtime
// writes their range back for the GPU (dcbf over it, sync), which recompiled code drops: nothing here, as
// D3dFlushCpuRange. Declined (false, nothing changed): the resource not 4-byte aligned plain memory.
inline bool D3dResourceUnlock(const Memory& m, uint32_t resource, bool tail) {
  if ((resource & 3) || !IsPlainMemory(resource, 28)) [[unlikely]] return false;
  if ((detail::AddToWord(m, resource, 0xFFFFFF00u) & 0xF00) != 0x100) return true;
  constexpr uint32_t kNone = std::byteswap(0xFFFF0000u);
  for (uint8_t* lines = m.Host(resource + 20), *end = lines + (tail ? 8 : 4); lines != end; lines += 4) {
    if (detail::Load32(lines) != kNone) detail::Store32(lines, kNone);
  }
  return true;
}

// D3DVertexBuffer_Unlock (The Simpsons Game sub_824419A0, Test Drive Unlimited sub_82679470, SmackDown vs. Raw 2009
// sub_82252818): the resource unlock with no mip tail (r5 0); its base address (+24) only reaches the write-back.
inline bool D3dVertexBufferUnlock(const Memory& m, uint32_t buffer) { return D3dResourceUnlock(m, buffer, false); }

// D3DResource_GetType (Crackdown sub_826ACDB0): the resource's type, the low 4 bits of its first word, refined for
// textures and surfaces. A texture (3) by its dimension, bits 9-10 of its word at +48: 0 a line texture (20), 2 a
// volume texture (17), 3 a cube texture (18), 1 a 2D texture (3), or an array texture (19) when its word at +32 has
// bit 10. A surface (4) that holds a parent (bit 30, the parent at +24) whose dimension bits are 2: a volume (16).
// Declined (false, the runtime's code runs): the resource's first 52 bytes or its parent's word not plain memory.
inline bool D3dResourceType(const Memory& m, uint32_t resource, uint32_t& type) {
  if (!IsPlainMemory(resource, 52)) [[unlikely]] return false;
  const uint32_t word = detail::ResourceWord(m, resource);
  uint32_t t = word & 0xF;
  if (t == 3) {
    // The dimension's type, 2D (1) left to the array bit: 20, 2D, 17, 18.
    constexpr uint32_t kByDimension = 20u | 0u << 8 | 17u << 16 | 18u << 24;
    const uint32_t dimension = (detail::ResourceWord(m, resource + 48) >> 9) & 3;
    t = dimension == 1 ? (detail::ResourceWord(m, resource + 32) & 0x400 ? 19 : 3) : (kByDimension >> (8 * dimension)) & 0xFF;
  } else if (t == 4 && (word & 0x40000000u)) {
    const uint32_t parent = detail::ResourceWord(m, resource + 24);
    if (!IsPlainMemory(parent + 48, 4)) [[unlikely]] return false;
    if ((detail::ResourceWord(m, parent + 48) & 0x600) == 0x400) t = 16;
  }
  type = t;
  return true;
}

// The block of a GPU texture format, in texels (Crackdown sub_826ACFE8; r3 the format's number, 0-63): 4x4 for the
// block-compressed formats (18-20, 49, 51-53, 58-61), 4x1 (39, 44), 2x1 (11, 12, 40), 1x1 for the others and for any
// number past 63. The runtime writes the width to *r4, then the height to *r5.
namespace detail {
// Width in the low 4 bits, height in the high ones.
inline constexpr std::array<uint8_t, 64> kFormatBlocks = [] {
  std::array<uint8_t, 64> t{};
  for (uint8_t& b : t) b = 0x11;
  for (uint32_t f : {18u, 19u, 20u, 49u, 51u, 52u, 53u, 58u, 59u, 60u, 61u}) t[f] = 0x44;
  t[39] = t[44] = 0x14;
  t[11] = t[12] = t[40] = 0x12;
  return t;
}();
}  // namespace detail
inline void D3dFormatBlock(uint32_t format, uint32_t& width, uint32_t& height) {
  const uint8_t b = format < 64 ? detail::kFormatBlocks[format] : 0x11;
  width = b & 0xF, height = b >> 4;
}

// A texture's size in texels, from its fetch constant (Crackdown sub_826AD598; r3 the texture, its words at +36, +40
// and +48): its dimension (+48 bits 9-10) says which fields of +36 hold the sizes less one. 1D (0): the width in bits
// 0-23, height and depth 1. 3D (2): width bits 0-10, height bits 11-21, depth bits 22-31. 2D and cube (1, 3): width
// bits 0-12, height bits 13-25, depth 1. Each size has 1 added, or 3 when +40 has bit 31. Written to *r4, *r5, *r6 in
// that order, the word at +36 read again after each write (the runtime's order: a size written over it is read back).
// Declined (false): the texture's words or an output word not plain memory.
inline bool D3dTextureDimensions(const Memory& m, uint32_t texture, uint32_t width_at, uint32_t height_at,
                                 uint32_t depth_at) {
  const auto word = [&](uint32_t at) { return detail::ResourceWord(m, at); };
  const auto put = [&](uint32_t at, uint32_t v) { detail::Store32(m.Host(at), std::byteswap(v)); };
  // Every address below 0x7EFFFF00 (the common case; each is at most their OR): all plain and below the physical
  // view, so straight off the base.
  if ((texture | width_at | height_at | depth_at) >= 0x7EFFFF00u) [[unlikely]] {
    if (!IsPlainMemory(texture + 36, 16) || !IsPlainMemory(width_at, 4) || !IsPlainMemory(height_at, 4) ||
        !IsPlainMemory(depth_at, 4))
      return false;
  } else if (width_at - (texture + 33) >= 7 && height_at - (texture + 33) >= 7) [[likely]] {
    // No size written over the word at +36 before it is read again: read once.
    uint8_t* const base = m.base;
    const auto get = [&](uint32_t at) { return std::byteswap(detail::Load32(base + at)); };
    const auto set = [&](uint32_t at, uint32_t v) { detail::Store32(base + at, std::byteswap(v)); };
    const uint32_t sizes = get(texture + 36), extra = (get(texture + 40) >> 31) * 2 + 1;
    const uint32_t dimension = (get(texture + 48) >> 9) & 3;
    uint32_t width, height, depth = 1;
    if (dimension == 0) {
      width = (sizes & 0xFFFFFF) + extra, height = 1;
    } else if (dimension == 2) {
      width = (sizes & 0x7FF) + extra, height = ((sizes >> 11) & 0x7FF) + extra, depth = (sizes >> 22) + extra;
    } else {
      width = (sizes & 0x1FFF) + extra, height = ((sizes >> 13) & 0x1FFF) + extra;
    }
    set(width_at, width), set(height_at, height), set(depth_at, depth);
    return true;
  }
  const uint32_t extra = (word(texture + 40) >> 31) * 2 + 1;
  switch ((word(texture + 48) >> 9) & 3) {
    case 0:
      put(width_at, (word(texture + 36) & 0xFFFFFF) + extra);
      put(height_at, 1), put(depth_at, 1);
      break;
    case 2:
      put(width_at, (word(texture + 36) & 0x7FF) + extra);
      put(height_at, ((word(texture + 36) >> 11) & 0x7FF) + extra);
      put(depth_at, (word(texture + 36) >> 22) + extra);
      break;
    default:
      put(width_at, (word(texture + 36) & 0x1FFF) + extra);
      put(height_at, ((word(texture + 36) >> 13) & 0x1FFF) + extra);
      put(depth_at, 1);
      break;
  }
  return true;
}

// The bytes of a texture level (Crackdown sub_826AD108): r3, r4, r5 its width, height and depth in texels (in and
// out: aligned up), r6 the bits per texel (`bits`), r7 the GPU format, r8 the
// dimension (`kind`: 0, 1, 2 a volume), r9 `fixed_pitch`. The format's block (D3dFormatBlock) gives the units: the
// width aligned to `pitch` blocks (32; without fixed_pitch, 256 bytes of blocks when that is more than 32 blocks), the
// height to 1 block (kind 0) or 32, the depth to 4 for a volume. Then the size: (width x bits / 8) x height bytes,
// rounded up to 4 KB, x depth (a signed 64-bit product, as the runtime's mullw leaves it in r3); a volume's whole
// size rounded up instead (32 bits). Each value read, aligned and written back in
// turn (width, height, depth), the width and height read again after (the runtime's order, its pointers may meet).
// Declined (false): an output word not plain memory, or a block of 0 bytes without fixed_pitch (the runtime traps on
// its division by 0).
namespace detail {
// The bytes once the outputs are plain and, without fixed_pitch, the block's bytes not 0.
inline uint64_t TextureLevelBytes(const Memory& m, uint32_t width_at, uint32_t height_at, uint32_t depth_at,
                                  uint32_t bits, uint32_t block_w, uint32_t block_h, uint32_t kind, uint32_t fixed_pitch) {
  uint32_t pitch = 32;
  if (!fixed_pitch) {
    if (const uint32_t fit = 256 / ((block_w * block_h * bits) >> 3); fit >= 32) pitch = fit;
  }
  const auto get = [&](uint32_t at) { return ResourceWord(m, at); };
  const auto align = [&](uint32_t at, uint32_t unit) {
    const uint32_t v = (get(at) + unit - 1) & ~(unit - 1);
    Store32(m.Host(at), std::byteswap(v));
    return v;
  };
  align(width_at, block_w * pitch);
  align(height_at, block_h * (kind ? 32 : 1));
  const uint32_t depth = align(depth_at, kind == 2 ? 4 : 1);
  const uint32_t slice = ((get(width_at) * bits) >> 3) * get(height_at);
  // The volume's size in 32 bits; the others' a signed 64-bit product (the runtime's mullw into r3).
  return kind == 2 ? uint64_t((depth * slice + 4095) & ~4095u)
                   : uint64_t(int64_t(int32_t((slice + 4095) & ~4095u)) * int64_t(int32_t(depth)));
}
}  // namespace detail
inline bool D3dTextureLevelBytes(const Memory& m, uint32_t width_at, uint32_t height_at, uint32_t depth_at,
                                 uint32_t bits, uint32_t format, uint32_t kind, uint32_t fixed_pitch, uint64_t& bytes) {
  if (!IsPlainMemory(width_at, 4) || !IsPlainMemory(height_at, 4) || !IsPlainMemory(depth_at, 4)) [[unlikely]]
    return false;
  uint32_t block_w, block_h;
  D3dFormatBlock(format, block_w, block_h);
  if (!fixed_pitch && !((block_w * block_h * bits) >> 3)) [[unlikely]] return false;
  bytes = detail::TextureLevelBytes(m, width_at, height_at, depth_at, bits, block_w, block_h, kind, fixed_pitch);
  return true;
}

// The D3D runtime's append to a recording buffer (named after what it does; Crackdown sub_826B3F30, Mirror's Edge
// sub_82806CE8, the same instructions): r3 the buffer {+0 its data, +4 the bytes used, +8 its capacity (0: counting
// only), +12 the most bytes used, +16 an error}, r4 the source (0: nothing to copy), r5 the bytes. When used + bytes
// fits the capacity and there is a source, the bytes are copied to data + used by the CRT's memcpy (r3 left at that
// destination); past a non-zero capacity the error becomes 0x80004005 and nothing is copied. Either way the bytes used
// grow by r5 (32 bits) and the most used follows. Declined: a buffer, source or destination not in plain memory, a
// source and destination that overlap, a buffer that overlaps either.
inline bool D3dBufferAppend(const Memory& m, uint32_t buffer, uint32_t source, uint32_t bytes, uint32_t& r3) {
  if (!IsPlainMemory(buffer, 20)) return false;
  uint8_t* b = m.Host(buffer);
  const auto at = [&](uint32_t offset) { return std::byteswap(detail::Load32(b + offset)); };
  const uint32_t used = at(4), capacity = at(8), after = used + bytes;
  r3 = buffer;
  if (after <= capacity) {
    if (source) {
      const uint32_t destination = at(0) + used;
      if (!IsPlainMemory(destination, bytes) || !IsPlainMemory(source, bytes) ||
          !detail::Disjoint(destination, bytes, source, bytes) || !detail::Disjoint(destination, bytes, buffer, 20) ||
          !detail::Disjoint(source, bytes, buffer, 20)) {
        return false;
      }
      std::memcpy(m.Host(destination), m.Host(source), bytes);
      r3 = destination;
    }
  } else if (capacity) {
    detail::Store32(b + 16, std::byteswap(0x80004005u));
  }
  detail::Store32(b + 4, std::byteswap(after));
  if (after > at(12)) detail::Store32(b + 12, std::byteswap(after));
  return true;
}

}  // namespace any360::xdk
