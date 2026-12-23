// The two sides of a library function bound to a native one, run by the verify and bench modes
// (--any360_xdk_verify, --any360_xdk_bench): what both sides write, the replacement on a copy of the registers, the
// first register the two sides leave different. Internal to the binding (xdk_natives.cpp); tested by
// host_xdk_sides_tests.
#pragma once

#include "any360/host/xdk_natives.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace any360::host::rexglue::xdk {

struct Sides {
  uint32_t f;
  std::vector<any360::xdk::Range> writes;
  uint32_t work;  // for the timings by size
  std::function<void(PPCContext&)> native;
  // The replacement as the native mode runs it, called as the function's own code is called (the bench times it in
  // place of `native` when set): `build` the binding's parameter.
  void (*direct)(PPCContext&, uint8_t*, GuestFunction, const void*) = nullptr;
  const void* build = nullptr;
  std::function<const char*(const PPCContext&, const PPCContext&)> differs;
  std::string call;  // the call's arguments, for a difference logged
};

// Verify: both sides on the call's registers and memory, compared; the function's own result stands. Bench: both
// timed in alternating order, the side that ran last stands; a replacement ten times slower than the function's own
// code runs once more on the call's entry registers, and the standing side's bytes are put back after it.
void RunSides(Mode mode, const Sides& s, PPCContext& ctx, uint8_t* base, GuestFunction original);
// XAudio's I3DL2 process with the lock's kernel imports given (the binding's: kXAudioImports). Verify: the lock held
// around both sides; the native's side up to the reverb's frame, the title's side whole, its call of the frame seen
// by the frame's binding (I3dl2HandoffEnter / Leave): what each hands to the frame compared, the frame run once.
void RunI3dl2ProcessSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock, GuestFunction reverb,
                         const XAudioMixImports& imports);
// In a reverb frame's binding, on entry: non-null when a verified I3DL2 process called it (what it was handed is kept,
// once); Leave with the registers the frame leaves.
struct I3dl2Handoff;
I3dl2Handoff* I3dl2HandoffEnter(const PPCContext& ctx);
void I3dl2HandoffLeave(I3dl2Handoff* handoff, const PPCContext& ctx);
// The bench's totals of function `f` over every size: the calls timed and the ticks of each side.
void BenchTotals(uint32_t f, uint64_t& calls, uint64_t& original_ticks, uint64_t& native_ticks);

}  // namespace any360::host::rexglue::xdk
