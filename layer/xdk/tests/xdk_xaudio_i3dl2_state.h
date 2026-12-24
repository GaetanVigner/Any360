// What xdk_xaudio_i3dl2_tests and xdk_xaudio_i3dl2_bench share: the guest memory (a sparse reservation of the 32-bit
// space, so that the constants the reverb's model reads from Fable II's image sit at their addresses), where the
// state, stack and channels go, and states made from scratch (no title's data).
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

#include "any360/xdk/xaudio_i3dl2.h"
#include "xdk_xaudio_reverb_state.h"

namespace xaudio_i3dl2_test {

namespace xdk = any360::xdk;
using xaudio_reverb_test::Constant;
using xaudio_reverb_test::kFlags;
using xaudio_reverb_test::kIntegers;
using xaudio_reverb_test::kInputs;
using xaudio_reverb_test::kOutputs;
using xaudio_reverb_test::kPointers;
using xaudio_reverb_test::kStack;
using xaudio_reverb_test::kState;
using xaudio_reverb_test::kTaps;
using xaudio_reverb_test::kWorkBegin;
using xaudio_reverb_test::kWorkEnd;
using xaudio_reverb_test::Put32;
using xaudio_reverb_test::PutF;
using xaudio_reverb_test::SparseGuest;

// The constants Fable II's build reads from its image (its addresses, its values).
constexpr Constant kConstants[] = {{0x82000A40, 10000.0f}, {0x82000C08, 1.0f},     {0x82000C0C, 0.0f},
                                   {0x82000C44, 2.0f},     {0x82013DF4, 0.0512f},  {0x8203BDD0, 8.0f},
                                   {0x8210072C, 0.0002f},  {0x832F0340, 1.0f},     {0x832F0344, 1.0f},
                                   {0x832F0348, 1.0f},     {0x832F034C, 1.0f}};

// The crossfading delays: state offset, line length.
struct Crossfade {
  uint32_t at, entries;
};
constexpr Crossfade kCrossfades[] = {{0x68, 16384}, {0x10088, 16384}, {0x4B190, 256}, {0x4B5B0, 256}};

struct Side {
  SparseGuest guest;
  xdk::Memory m;
  Side() {
    guest.Commit(kWorkBegin, kWorkEnd - kWorkBegin);
    for (const Constant& c : kConstants) guest.Commit(c.at, 4);
    m = guest.Memory();
    for (const Constant& c : kConstants) PutF(m, c.at, c.value);
  }
  uint8_t* At(uint32_t a) const { return m.Host(a); }
};

// Lays out a fresh state and the channels on both sides (the same bytes). `scale` multiplies its floats; `flags`
// draws the histories' flag bits. Positions are drawn where the plan takes them: whole frames from the line's start
// (as the title's are), or with `whole_frames` false also anywhere a frame's writes stay in the line (one frame only:
// the next may write past it), the crossfades' taps over their whole line (so that their reads
// wrap or not), their fades on either side of a frame's worth, and their targets sometimes where tap A is. With
// `late_far` the late lines' taps are each 0 or a frame or more back (the native's lines loaded and stored a frame at
// a time), else drawn from 0 to 2047 like the others.
inline void NewState(Side& a, Side& b, std::mt19937& rng, uint32_t mode, float scale = 1.0f, bool flags = false,
                     bool whole_frames = true, bool late_far = false) {
  std::uniform_real_distribution<float> coefficient(-0.9f, 0.9f), fade(0.0f, 0.1f);
  std::vector<uint8_t> state(xdk::kXAudioI3dl2StateSize, 0);
  for (uint32_t at = 0; at < state.size(); at += 4) {
    const uint32_t v = std::byteswap(std::bit_cast<uint32_t>(scale * coefficient(rng)));
    std::memcpy(&state[at], &v, 4);
  }
  const auto put = [&](uint32_t at, uint32_t v) {
    v = std::byteswap(v);
    std::memcpy(&state[at], &v, 4);
  };
  const auto get = [&](uint32_t at) {
    uint32_t v;
    std::memcpy(&v, &state[at], 4);
    return std::byteswap(v);
  };
  for (uint32_t at : kIntegers) put(at, 0);
  for (uint32_t at : kTaps) put(at, rng() % 2048);
  if (late_far) {
    for (const xdk::i3dl2::LateLine& l : xdk::i3dl2::kLateLines) {
      for (uint32_t at : l.taps_at) {
        if (at == 0) continue;
        const uint32_t back = rng() % 8 == 0 ? 0 : 256 + rng() % (l.entries - 256);
        put(at, back + (rng() % 3) * l.entries);
      }
    }
  }
  if (flags) {
    for (uint32_t at : kFlags) put(at, (get(at) & ~1u) | (rng() % 2));
  }
  for (const xdk::i3dl2::Position& p : xdk::i3dl2::kPositions) {
    const uint32_t last = p.entries - p.span;
    const bool anywhere = p.span == 1 || (!whole_frames && rng() % 2);
    put(p.at, rng() % 3 == 0 ? 0 : anywhere ? rng() % (last + 1) : (rng() % (last / 256 + 1)) * 256);
  }
  for (const Crossfade& c : kCrossfades) {
    const uint32_t tap_a = rng() % c.entries;
    put(c.at + 8, tap_a);
    put(c.at + 12, rng() % 3 == 0 ? tap_a : rng() % c.entries);
    put(c.at + 16, rng() % 3 == 0 ? tap_a : rng() % c.entries);
    put(c.at + 4, std::bit_cast<uint32_t>(rng() % 6 == 0 ? coefficient(rng) : fade(rng)));
    if (c.entries == 16384 && rng() % 3 == 0) put(c.at + 24, (rng() % 64) * 256);
  }
  put(100, mode);
  for (Side* s : {&a, &b}) {
    std::memcpy(s->At(kState), state.data(), state.size());
    Put32(s->m, kPointers + 0, kInputs);
    Put32(s->m, kPointers + 4, kInputs + 0x1000);
    for (uint32_t c = 0; c < 6; ++c) Put32(s->m, kPointers + 0x40 + 4 * c, kOutputs + 0x1000 * c);
  }
}

// The two input channels' samples and the 4 past each (the first stage's copy reads them); `scale` 0 gives silence.
inline void NewInputs(Side& a, Side& b, std::mt19937& rng, float scale = 1.0f) {
  std::uniform_real_distribution<float> sample(-1.0f, 1.0f);
  for (uint32_t c = 0; c < 2; ++c) {
    for (uint32_t i = 0; i < 260; ++i) {
      const uint32_t at = kInputs + 0x1000 * c + 4 * i;
      const float v = rng() % 64 ? scale * sample(rng) : 0.0f;
      PutF(a.m, at, v);
      PutF(b.m, at, v);
    }
  }
}

}  // namespace xaudio_i3dl2_test
