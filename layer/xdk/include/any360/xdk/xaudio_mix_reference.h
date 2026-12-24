// XAudio's mix of one voice into another (xaudio_mix.h) as its PowerPC code does it, step by step and one element at
// a time: the model the unit tests compare the native with. The host's control word switched where the title's code
// switches the guest's flush mode (scalar loads and stores: off; vector instructions: on). Written for clarity, not
// speed. x86-64 with clang or GCC (the fused multiply-add is the host instruction the titles' recompiled vmaddfp uses).
#pragma once

#include <bit>
#include <cstdint>
#include <immintrin.h>

#include "xaudio_mix.h"
#include "xaudio_reference.h"

namespace any360::xdk::reference {

#ifdef ANY360_XDK_XAUDIO_X64
namespace detail_xaudio_mix {

using detail_xaudio::Vector;

inline uint32_t Word(const Memory& m, uint32_t at) {  // lwz
  const uint8_t* p = m.Host(at);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
inline void PutWord(const Memory& m, uint32_t at, uint32_t v) {  // stw
  uint8_t* p = m.Host(at);
  for (int b = 0; b < 4; ++b) p[b] = uint8_t(v >> (24 - 8 * b));
}
inline void FlushOff(uint32_t& csr) {
  csr &= ~0x8040u;
  _mm_setcsr(csr);
}
inline void FlushOn(uint32_t& csr) {
  csr |= 0x8040u;
  _mm_setcsr(csr);
}
// lfs then stfs: the single as a double and back (a signalling NaN comes back quiet).
__attribute__((target("avx"))) inline uint32_t ThroughDouble(uint32_t bits) {
  float f = std::bit_cast<float>(bits);
  double d;
  __asm__ volatile("vcvtss2sd %1, %1, %0" : "=x"(d) : "x"(f));
  __asm__ volatile("vcvtsd2ss %1, %1, %0" : "=x"(f) : "x"(d));
  return std::bit_cast<uint32_t>(f);
}
__attribute__((target("avx"))) inline uint32_t MulElement(uint32_t a, uint32_t b) {
  float x = std::bit_cast<float>(a);
  const float y = std::bit_cast<float>(b);
  __asm__ volatile("vmulss %2, %1, %0" : "=x"(x) : "x"(x), "x"(y));
  return std::bit_cast<uint32_t>(x);
}
__attribute__((target("avx"))) inline uint32_t SubElement(uint32_t a, uint32_t b) {
  float x = std::bit_cast<float>(a);
  const float y = std::bit_cast<float>(b);
  __asm__ volatile("vsubss %2, %1, %0" : "=x"(x) : "x"(x), "x"(y));
  return std::bit_cast<uint32_t>(x);
}
inline void Splat(Vector& v, uint32_t bits) {
  for (uint32_t& e : v) e = bits;
}

// sub_82A4B6A0's work on 256 samples: the gains g, g + s, g + 2s, g + 3s (s the step a vector) advanced by 4s a group
// of four vectors; destination = source x gain + destination, fused.
inline void MixRamp(const Memory& m, uint32_t destination, uint32_t source, const Vector& g0, const Vector& step) {
  using namespace detail_xaudio;
  Vector two, three, step4, g[4];
  Vaddfp(two, step, step);
  Copy(g[0], g0);
  Vaddfp(g[1], g0, step);
  Vaddfp(three, two, step);
  Vaddfp(step4, two, two);
  Vaddfp(g[2], g0, two);
  Vaddfp(g[3], g0, three);
  for (uint32_t group = 0; group < kXAudioMixBlock; group += 64) {
    for (uint32_t k = 0; k < 4; ++k) {
      Vector d, s;
      Load(m, destination + group + 16 * k, d);
      Load(m, source + group + 16 * k, s);
      Vmaddfp(d, s, g[k], d);
      Store(m, destination + group + 16 * k, d);
    }
    for (Vector& gk : g) Vaddfp(gk, gk, step4);
  }
}
// The overwriting loop: destination = source x gain (not fused), the gain advanced by the step a vector.
inline void Overwrite(const Memory& m, uint32_t destination, uint32_t source, const Vector& g0, const Vector& step) {
  using namespace detail_xaudio;
  Vector g;
  Copy(g, g0);
  for (uint32_t k = 0; k < kXAudioMixBlock; k += 16) {
    Vector s;
    Load(m, source + k, s);
    for (int i = 0; i < 4; ++i) s[i] = MulElement(s[i], g[i]);
    Store(m, destination + k, s);
    Vaddfp(g, g, step);
  }
}
// The first gains: step x {0, 1, 2, 3} + now (vmaddfp).
inline void FirstGains(Vector& g0, uint32_t step, uint32_t now) {
  Vector s, k = {0x00000000u, 0x3F800000u, 0x40000000u, 0x40400000u}, n;
  Splat(s, step);
  Splat(n, now);
  detail_xaudio::Vmaddfp(g0, s, k, n);
}

}  // namespace detail_xaudio_mix

// The whole function: r3 the mix, r4 and r5 the voices, `lock` the build's lock, `pcr` r13; `csr` the host's control
// word as the call finds it and leaves it (flush off: the function saves and restores f26-f31 through the ABI's
// helpers, whose lfd and stfd turn it off). Returns r3. Takes the calls its plan accepts (XAudioMixPlanned).
template <class Kernel>
inline uint32_t XAudioMix(const Memory& m, uint32_t r3, uint32_t r4, uint32_t r5, uint32_t lock, uint32_t pcr,
                          Kernel& kernel, uint32_t& csr) {
  using namespace detail_xaudio_mix;
  using V = XAudioMixVoiceLayout;
  using X = XAudioMixLayout;
  using E = XAudioMixEntryLayout;
  using L = XAudioMixLockLayout;
  FlushOff(csr);  // __savefpr_26's stfd
  // The two buffers' descriptions (sub_82A4FB20): channels (+21) and samples (+28) of the voices' objects.
  const uint32_t source_voice = r4 - 8, destination_voice = r5 - 8;
  const uint8_t source_channels = *m.Host(source_voice + V::kChannels);
  const uint32_t source_samples = Word(m, source_voice + V::kSamples);
  uint8_t destination_channels = *m.Host(destination_voice + V::kChannels);
  const uint32_t destination_samples = Word(m, destination_voice + V::kSamples);
  if (*m.Host(r3 + X::kMode) == 1) {
    // sub_82A4FCC0 with flag 1: the frames a block holds at a rate are 256 / (48000 / rate), 16 bits.
    destination_channels = *m.Host(r3 + X::kFormatChannels);
    const uint32_t frames = (256u / (48000u / Word(m, destination_voice + V::kRate))) & 0xFFFF;
    const uint32_t capacity = ((256u / (48000u / Word(m, destination_voice + V::kCapacityRate))) & 0xFFFF) *
                              *m.Host(destination_voice + V::kCapacityChannels);
    if (frames * destination_channels > capacity) return kXAudioMixFormatError;
    *m.Host(destination_voice + V::kChannels) = destination_channels;
  }
  // The lock.
  const uint32_t irql = kernel.RaiseIrqlToDpcLevel();
  uint32_t count = Word(m, lock + L::kCount);
  if (count == 0 || Word(m, lock + L::kOwner) != pcr) {
    kernel.AcquireSpinLockAtRaisedIrql(lock);
    PutWord(m, lock + L::kOwner, pcr);
    *m.Host(lock + L::kIrql) = uint8_t(irql);
    count = Word(m, lock + L::kCount);
  }
  PutWord(m, lock + L::kCount, count + 1);
  const auto block = [](uint32_t samples, uint32_t channel) { return samples + (channel << 10); };
  if (*m.Host(r3 + X::kEntries) != 0) {
    FlushOff(csr);  // lfs of the constants
    for (uint32_t i = 0; i < *m.Host(r3 + X::kEntries); ++i) {
      const uint32_t e = Word(m, r3 + X::kMatrix) + kXAudioMixEntry * i;
      FlushOff(csr);  // lfs f13: the gain wanted
      const uint8_t from = *m.Host(e + E::kSource), to = *m.Host(e + E::kDestination);
      if (to >= destination_channels) continue;
      const uint8_t mode = *m.Host(r3 + X::kMode);
      if (from >= source_channels) {
        if (mode != 0) std::memset(m.Host(block(destination_samples, to)), 0, kXAudioMixBlock);
        continue;
      }
      const uint32_t wanted = ThroughDouble(Word(m, e + E::kGainWanted));
      const uint32_t now = ThroughDouble(Word(m, e + E::kGainNow));
      const uint32_t step = MulElement(SubElement(wanted, now), std::bit_cast<uint32_t>(1.0f / 256.0f));
      const uint32_t step4 = MulElement(step, std::bit_cast<uint32_t>(4.0f));
      FlushOn(csr);  // vmaddfp
      Vector g0, s4;
      FirstGains(g0, step, now);
      Splat(s4, step4);
      if (mode == 0) {
        MixRamp(m, block(destination_samples, to), block(source_samples, from), g0, s4);
      } else {
        Overwrite(m, block(destination_samples, to), block(source_samples, from), g0, s4);
      }
      FlushOff(csr);  // stfs f13
      PutWord(m, e + E::kGainNow, wanted);
    }
  } else if (r4 != r5 && destination_channels != 0) {
    FlushOff(csr);  // lfs of the constants
    for (uint32_t c = 0; c < destination_channels; ++c) {
      const uint8_t mode = *m.Host(r3 + X::kMode);
      if (c < source_channels) {
        if (mode == 0) {
          FlushOff(csr);  // stfs of the constants
          FlushOn(csr);   // vmaddfp
          Vector g0, s4;
          FirstGains(g0, 0x00000000u, 0x3F800000u);
          Splat(s4, 0x00000000u);
          MixRamp(m, block(destination_samples, c), block(source_samples, c), g0, s4);
        } else {
          std::memmove(m.Host(block(destination_samples, c)), m.Host(block(source_samples, c)), kXAudioMixBlock);
        }
      } else if (mode != 0) {
        std::memset(m.Host(block(destination_samples, c)), 0, kXAudioMixBlock);
      } else {
        break;
      }
    }
  }
  // The lock given back.
  count = Word(m, lock + L::kCount);
  if (count != 0 && Word(m, lock + L::kOwner) == pcr) {
    PutWord(m, lock + L::kCount, count - 1);
    if (count - 1 == 0) {
      const uint8_t old = *m.Host(lock + L::kIrql);
      *m.Host(lock + L::kIrql) = 0;
      PutWord(m, lock + L::kOwner, 0);
      kernel.ReleaseSpinLockFromRaisedIrql(lock);
      kernel.LowerIrql(old);
    }
  }
  FlushOff(csr);  // __restfpr_26's lfd
  return 0;
}
#endif

}  // namespace any360::xdk::reference
