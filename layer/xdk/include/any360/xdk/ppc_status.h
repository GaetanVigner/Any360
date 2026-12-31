// State of the translated code beside the context, and the lines it logs.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace any360::xdk::ppc_status {

// XER[25:31], the byte count of lswx / stswx, set by mtxer.
inline thread_local uint32_t t_xer_byte_count = 0;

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

}  // namespace any360::xdk::ppc_status
