// XAudio's process of an I3DL2 reverb effect for one frame (named after what it does; its name is not in the titles):
// Fable II sub_82CD7788, SmackDown vs. Raw 2009 sub_8275F548, Crackdown sub_82A4F410, Forza Motorsport 2
// sub_823F1588, The Simpsons Game sub_82C51D90, Test Drive Unlimited sub_826B39C0, Sonic the Hedgehog sub_82564590,
// Mirror's Edge sub_82825B98, GTA IV sub_8216E1B0. r3 the effect, r4 and r5 the frame's input and output; it returns
// what the reverb's frame returns.
//
// What it does, in order:
//   1. Takes XAudio's lock (XAudioMixLock, xaudio_mix.h: the build's lock global).
//   2. Applies the changes the effect has pending: the wet level (+188 set: its float at +184 given to the reverb's
//      state), the I3DL2 parameters (+189 set: the parameters at +52), else a reset (+190 set: +136). Then clears the
//      three bytes.
//   3. Gives the lock back (XAudioMixUnlock).
//   4. Runs the reverb's frame (XAudioI3dl2Reverb, xaudio_i3dl2.h, the build's address) on the reverb's state, at the
//      effect plus the virtual base offset its first word points to (+4), with r4, r5 and 256 samples in r6, r1 at the
//      function's frame (kXAudioI3dl2ProcessFrame below r1).
//
// The native does steps 1, 3 and 4 and the clear of step 2 when nothing is pending; a change pending is the title's own
// code (its parameter steps compute the reverb's coefficients): declined before the lock when the bytes are set, and,
// when another thread set one while the lock was being taken, the lock given back and the call declined (the title's
// code then takes it again). The kernel calls and the reverb are the host's part: a `Kernel` as XAudioMix's and a
// `reverb(state)` called with the state's address. Its stack frame is its own: nothing of it is written.
//
// Declined (nothing written, no lock taken): a change pending, memory that is not plain (the effect's 192 bytes, the
// word its first word points to, the lock), the lock over the effect.
#pragma once

#include <cstdint>

#include "crt.h"
#include "xaudio_mix.h"

namespace any360::xdk {

inline constexpr uint32_t kXAudioI3dl2ProcessFrame = 144;
inline constexpr uint32_t kXAudioI3dl2ProcessSamples = 256;

struct XAudioI3dl2ProcessLayout {
  static constexpr uint32_t kWet = 184, kWetPending = 188, kParametersPending = 189, kResetPending = 190;
  static constexpr uint32_t kSize = 192;
};

namespace detail {

inline bool XAudioI3dl2Pending(const Memory& m, uint32_t effect) {
  using L = XAudioI3dl2ProcessLayout;
  return *m.Host(effect + L::kWetPending) || *m.Host(effect + L::kParametersPending) ||
         *m.Host(effect + L::kResetPending);
}

}  // namespace detail

// Steps 1-3 when nothing is pending: true with the state's address in `state`, the caller then runs the reverb.
template <class Kernel>
inline bool XAudioI3dl2ProcessLocked(const Memory& m, uint32_t effect, uint32_t lock, uint32_t pcr, Kernel& kernel,
                                     uint32_t& state) {
  using L = XAudioI3dl2ProcessLayout;
  const Range object{effect, L::kSize}, words{lock, XAudioMixLockLayout::kSize};
  if (!detail::PlainRange(object) || !detail::PlainRange(words) || detail::Overlap(object, words)) return false;
  const uint32_t table = detail::LoadBE32(m, effect);
  if (!IsPlainMemory(table + 4, 4)) return false;
  if (detail::XAudioI3dl2Pending(m, effect)) return false;
  XAudioMixLock(m, lock, pcr, kernel);
  if (detail::XAudioI3dl2Pending(m, effect)) {
    XAudioMixUnlock(m, lock, pcr, kernel);
    return false;
  }
  XAudioMixUnlock(m, lock, pcr, kernel);
  state = effect + detail::LoadBE32(m, detail::LoadBE32(m, effect) + 4);
  return true;
}

// The whole call: `reverb(state)` runs the frame.
template <class Kernel, class Reverb>
inline bool XAudioI3dl2Process(const Memory& m, uint32_t effect, uint32_t lock, uint32_t pcr, Kernel& kernel,
                               Reverb&& reverb) {
  uint32_t state = 0;
  if (!XAudioI3dl2ProcessLocked(m, effect, lock, pcr, kernel, state)) return false;
  reverb(state);
  return true;
}

}  // namespace any360::xdk
