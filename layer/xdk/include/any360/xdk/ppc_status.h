// State of the translated code beside the context, and the lines it logs.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace any360::xdk::ppc_status {

// XER[25:31], the byte count of lswx / stswx, set by mtxer.
inline thread_local uint32_t t_xer_byte_count = 0;

// VRSAVE (SPR 256), the vector unit's register that software alone reads and writes; kVrsaveUnset until mtvrsave.
inline constexpr uint64_t kVrsaveUnset = uint64_t(1) << 32;
inline thread_local uint64_t t_vrsave = kVrsaveUnset;

// A line on stderr the first time each happens.
inline void NoteOnce(std::atomic<bool>& noted, const char* what, uint32_t value) {
  if (!noted.load(std::memory_order_relaxed) && !noted.exchange(true, std::memory_order_relaxed))
    std::fprintf(stderr, "any360::cpu: %s: 0x%08X\n", what, value);
}
inline void NoteUnalignedMultiple(uint32_t address) {
  static std::atomic<bool> noted;
  NoteOnce(noted, "lmw / stmw at an address not a multiple of 4, console behaviour unknown, access made", address);
}
inline void NoteEmptyStringLoad() {
  static std::atomic<bool> noted;
  NoteOnce(noted, "lswx with a byte count of 0, rD undefined on the console, kept", 0);
}
inline void NoteJavaMode(uint32_t vscr) {
  static std::atomic<bool> noted;
  NoteOnce(noted, "mtvscr clearing VSCR[NJ], not applied: vector denormals stay flushed", vscr);
}

// The FPSCR bits the FPSCR's moves keep: all but FEX and VX (made when read), RN (the host's) and the reserved bit 20.
// No arithmetic instruction reads or sets them. VSCR as mtvscr last wrote it, NJ set at first.
inline constexpr uint32_t kFpscrKept = 0x9FFFF7FCu;
inline constexpr uint32_t kFpscrExceptions = 0x1FF80700u;  // OX, UX, ZX, XX and the VX causes: setting one sets FX
inline thread_local uint32_t t_fpscr = 0;
inline thread_local uint32_t t_vscr = 0x10000u;

// The FPSCR the console reads with rounding mode rn.
inline uint32_t ReadFpscr(uint32_t rn) {
  const uint32_t kept = t_fpscr;
  const uint32_t vx = (kept & 0x01F80700u) != 0;
  const uint32_t causes = (vx << 4) | ((kept >> 25) & 0xFu);  // VX, OX, UX, ZX, XX over VE, OE, UE, ZE, XE
  const uint32_t fex = (causes & (kept >> 3) & 0x1Fu) != 0;
  return kept | (fex << 30) | (vx << 29) | rn;
}

// The bits of mask from value, the others kept (rn where mask leaves it). The result's low two bits are the new RN.
inline uint32_t WriteFpscr(uint32_t rn, uint32_t value, uint32_t mask) {
  const uint32_t full = ((t_fpscr | rn) & ~mask) | (value & mask);
  t_fpscr = full & kFpscrKept;
  if (full & 0xFCu) {
    static std::atomic<bool> noted;
    NoteOnce(noted, "FPSCR exception enables / NI set, kept and not applied: no trap, IEEE mode", full);
  }
  return full;
}

// mtfsb1: one bit set, FX with it when it is an exception bit that was clear.
inline uint32_t SetFpscrBit(uint32_t rn, uint32_t bit) {
  const uint32_t fx = (bit & kFpscrExceptions & ~t_fpscr) ? 0x80000000u : 0u;
  return WriteFpscr(rn, bit | fx, bit | fx);
}

// mcrfs: field crfS, its exception bits cleared (FEX and VX are not ones).
inline uint32_t MoveFpscrField(uint32_t rn, uint32_t field) {
  const uint32_t shift = 28 - 4 * field;
  const uint32_t read = (ReadFpscr(rn) >> shift) & 0xFu;
  t_fpscr &= ~((0xFu << shift) & (0x80000000u | kFpscrExceptions));
  return read;
}

inline void WriteVscr(uint32_t vscr) {
  t_vscr = vscr;
  if (!(vscr & 0x10000u)) NoteJavaMode(vscr);
}

inline uint64_t ReadVrsave() {
  if (t_vrsave != kVrsaveUnset) return t_vrsave;
  static std::atomic<bool> noted;
  NoteOnce(noted, "mfvrsave before any mtvrsave, the console's value unknown, 0 read", 0);
  return 0;
}

}  // namespace any360::xdk::ppc_status
