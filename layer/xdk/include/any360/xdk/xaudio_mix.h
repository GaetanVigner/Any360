// XAudio's mix of one voice's output into another voice's buffer (named after what it does; its name is not in the
// titles): Crackdown sub_82A4B7C8, The Simpsons Game sub_82C3DC08, Test Drive Unlimited sub_826B5240, Forza
// Motorsport 2 sub_823F29A8, Sonic the Hedgehog sub_82565760, the same steps in the five builds. r3 the mix, r4 and r5 the source and destination voices (each a pointer 8 bytes into the
// voice's object); it returns r3 = 0, or the error of the destination's format step.
//
// What it does, in order:
//   1. Reads both voices' buffers (channels, samples). In mode 1 (the mix's byte +26) the destination is given the
//      mix's channel count (+25) first, by XAudio's format step with its flag 1: the frames a block holds at the
//      destination's rate times the new channels must fit its capacity (frames at the capacity's rate times its
//      capacity's channels), else it returns 0x8007000E and does nothing more; otherwise it stores the count (+21).
//   2. Takes XAudio's lock, a build's global: the IRQL raised to DPC level, the kernel spinlock at +0 taken unless
//      this thread (r13) already owns it (+8), a count at +4, the IRQL to go back to at +12.
//   3. With a matrix (the mix's +16 entries at +20, 12 bytes each: source channel, destination channel, the gain now
//      and the gain wanted): for each entry whose destination channel exists, the source channel's 256 samples into
//      the destination channel's, the gain ramping from the gain now to the gain wanted, step = (wanted - now) / 256
//      a sample; mode 0 adds (XAudio's mix with a volume ramp, xaudio.h), any other mode overwrites
//      (destination = source x gain); the gain now is then set to the gain wanted. An entry whose source channel does
//      not exist clears the destination channel in a mode other than 0, else is passed over.
//      Without a matrix (and two different voices): channel c of the destination gets the source's channel c (gain 1
//      added in mode 0, copied otherwise); past the source's channels, cleared (mode other than 0), else it stops.
//   4. Gives the lock back as it took it.
//
// Its arithmetic, as the title's code does it: the ramp's step in single precision with the floating-point unit's
// flush mode off ((wanted - now) x 1/256, then x 4 for a vector), the vectors (the first gains
// step x {0, 1, 2, 3} + now, the mix itself) with the vector unit's flush mode on, each vmaddfp fused or, where the
// build's recompiled code splits it into a multiply then an add (Forza Motorsport 2, Sonic the Hedgehog, Test Drive
// Unlimited, The Simpsons Game), split (`madd`, VectorMultiplyAdd::kSplit), the gain wanted stored
// back as the scalar unit does (a signalling NaN comes back quiet). The constants 0, 1, 2, 3, 4 and 1/256 are the
// same in the five builds' images.
//
// The lock is the host's part (any360/host/xdk_natives.h calls the title's kernel imports): XAudioMix takes it
// through a `Kernel` with RaiseIrqlToDpcLevel(), AcquireSpinLockAtRaisedIrql(lock),
// ReleaseSpinLockFromRaisedIrql(lock) and LowerIrql(irql), as the function calls them.
//
// Declined (nothing written, no lock taken): a null voice, a host without FMA3, samples that do not start on 16 bytes
// (the function's vector loads and stores drop an address's low four bits), memory that is not plain, a format
// step that would divide by zero (the title's code traps), memory the mix writes that it also reads afterwards
// (destination samples over the source's when it mixes them, the matrix, the mix, the voices or the lock; the matrix
// over the source),
// and a clear when the build's XMemSet does not step by 16 (`fill_step_16`). The matrix and the mode are read again
// under the lock, as the function does: if another thread changed them to something declined, the lock is given back
// and the call declined (the title's code then runs it from the start, the format step again, the same store).
// Its stack frame is its own: nothing of it is written.
#pragma once

#include <cstdint>
#include <cstring>

#include "crt.h"
#include "host_simd.h"
#include "xapi.h"
#include "xaudio.h"

namespace any360::xdk {

inline constexpr uint32_t kXAudioMixBlock = 1024;  // a channel's buffer: 256 floats
inline constexpr uint32_t kXAudioMixEntry = 12;
inline constexpr uint32_t kXAudioMixFormatError = 0x8007000Eu;
inline constexpr uint32_t kXAudioMixFrame = 288;  // the function's stack frame below r1 (what the kernel calls see)

// The guest structures, at their offsets (big-endian).
struct XAudioMixVoiceLayout {             // at the voice's pointer - 8
  static constexpr uint32_t kCapacityChannels = 13, kCapacityRate = 16, kChannels = 21, kRate = 24, kSamples = 28;
};
struct XAudioMixLayout {                  // the mix (r3)
  static constexpr uint32_t kEntries = 16, kMatrix = 20, kFormatChannels = 25, kMode = 26;
};
struct XAudioMixEntryLayout {             // one matrix entry
  static constexpr uint32_t kSource = 0, kDestination = 1, kGainNow = 4, kGainWanted = 8;
};
struct XAudioMixLockLayout {              // the build's lock
  static constexpr uint32_t kSpinLock = 0, kCount = 4, kOwner = 8, kIrql = 12, kSize = 16;
};

// What one call reads and writes, read before the lock.
struct XAudioMixPlan {
  uint32_t mix = 0, source = 0, destination = 0, lock = 0;  // r3, r4 and r5 as given; the build's lock
  uint32_t source_voice = 0, destination_voice = 0;         // the objects (pointer - 8)
  uint8_t mode = 0, entries = 0;
  uint32_t matrix = 0;
  uint8_t source_channels = 0, destination_channels = 0;    // the destination's after the format step
  uint32_t source_samples = 0, destination_samples = 0;
  bool format = false;                                      // mode 1: the destination's channels stored
  uint32_t error = 0;                                       // the format step's error: returned, nothing else done
  bool fill_step_16 = false;
  VectorMultiplyAdd madd = VectorMultiplyAdd::kFused;      // the build's recompiled vmaddfp
  // What it may write: the destination's samples, the matrix, the destination's channel count, the lock.
  Range writes[4] = {};
};

namespace detail {

inline uint32_t LoadBE32(const Memory& m, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, m.Host(at), 4);
  return std::byteswap(v);
}
inline void StoreBE32(const Memory& m, uint32_t at, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(m.Host(at), &v, 4);
}
inline bool Overlap(Range a, Range b) {
  return a.size && b.size && uint64_t(a.at) < uint64_t(b.at) + b.size && uint64_t(b.at) < uint64_t(a.at) + a.size;
}
inline bool PlainRange(Range r) { return IsPlainMemory(r.at, r.size); }

// The format step's frames a block (256 samples at 48 kHz) holds at `rate`: 256 / (48000 / rate), 16 bits; false
// where the title's code traps (a zero divisor).
inline bool XAudioMixFrames(uint32_t rate, uint32_t& frames) {
  if (rate == 0) return false;
  const uint32_t per = 48000u / rate;
  if (per == 0) return false;
  frames = (256u / per) & 0xFFFFu;
  return true;
}

// The matrix and mode found under the lock: accepted when everything they make the call read and write is plain and
// apart (the planned ranges' rules).
inline bool XAudioMixMatrixAccepted(const XAudioMixPlan& p, uint8_t mode, uint8_t entries, uint32_t matrix) {
  if (mode != 0 && !p.fill_step_16) return false;
  const Range table{matrix, uint32_t(entries) * kXAudioMixEntry};
  const Range source{p.source_samples, uint32_t(p.source_channels) * kXAudioMixBlock};
  const Range dest = p.writes[0], lock = p.writes[3];
  if ((entries || p.source != p.destination) && Overlap(dest, source)) return false;
  return (!entries || PlainRange(table)) && !Overlap(table, dest) && !Overlap(table, source) &&
         !Overlap(table, lock) && !Overlap(table, {p.mix + XAudioMixLayout::kEntries, 11}) &&
         !Overlap(table, {p.destination_voice + XAudioMixVoiceLayout::kChannels, 1});
}

}  // namespace detail

// Step 1 and every check: false declines the call (nothing written).
inline bool XAudioMixPlanned(const Memory& memory, uint32_t r3, uint32_t r4, uint32_t r5, uint32_t lock,
                             bool fill_step_16, XAudioMixPlan& out,
                             VectorMultiplyAdd madd = VectorMultiplyAdd::kFused) {
  using V = XAudioMixVoiceLayout;
  using X = XAudioMixLayout;
#ifdef ANY360_XDK_XAUDIO_X64
  if (!detail::HostHasFma()) return false;
#else
  return false;
#endif
  if (r4 == 0 || r5 == 0) return false;
  const Memory m = memory;
  XAudioMixPlan p;
  p.mix = r3, p.source = r4, p.destination = r5, p.lock = lock, p.fill_step_16 = fill_step_16, p.madd = madd;
  p.source_voice = r4 - 8, p.destination_voice = r5 - 8;
  const Range mix{r3 + X::kEntries, 11}, source_buffer{p.source_voice + 20, 12},
      dest_voice{p.destination_voice + V::kCapacityChannels, 19}, lock_range{lock, XAudioMixLockLayout::kSize};
  if (!detail::PlainRange(mix) || !detail::PlainRange(source_buffer) || !detail::PlainRange(dest_voice) ||
      !detail::PlainRange(lock_range)) {
    return false;
  }
  p.mode = *m.Host(r3 + X::kMode);
  p.entries = *m.Host(r3 + X::kEntries);
  p.matrix = detail::LoadBE32(m, r3 + X::kMatrix);
  p.source_channels = *m.Host(p.source_voice + V::kChannels);
  p.source_samples = detail::LoadBE32(m, p.source_voice + V::kSamples);
  p.destination_channels = *m.Host(p.destination_voice + V::kChannels);
  p.destination_samples = detail::LoadBE32(m, p.destination_voice + V::kSamples);
  if (p.mode == 1) {
    const uint8_t channels = *m.Host(r3 + X::kFormatChannels);
    const uint32_t rate = detail::LoadBE32(m, p.destination_voice + V::kRate);
    const uint32_t capacity_rate = detail::LoadBE32(m, p.destination_voice + V::kCapacityRate);
    uint32_t frames, capacity_frames;
    if (!detail::XAudioMixFrames(rate, frames) || !detail::XAudioMixFrames(capacity_rate, capacity_frames)) {
      return false;
    }
    if (frames * channels > capacity_frames * *m.Host(p.destination_voice + V::kCapacityChannels)) {
      p.error = kXAudioMixFormatError;
      out = p;
      return true;
    }
    p.format = true;
    p.destination_channels = channels;
  }
  const Range source{p.source_samples, uint32_t(p.source_channels) * kXAudioMixBlock};
  const Range dest{p.destination_samples, uint32_t(p.destination_channels) * kXAudioMixBlock};
  const Range channel_count{p.destination_voice + V::kChannels, 1};
  if (((p.source_samples | p.destination_samples) & 15) != 0 || !detail::PlainRange(source) ||
      !detail::PlainRange(dest) || detail::Overlap(dest, mix) || detail::Overlap(dest, lock_range) ||
      detail::Overlap(dest, source_buffer) ||
      detail::Overlap(dest, dest_voice) || detail::Overlap(lock_range, source) || detail::Overlap(lock_range, mix) ||
      detail::Overlap(lock_range, source_buffer) || detail::Overlap(lock_range, dest_voice) ||
      (p.format && (detail::Overlap(channel_count, source) || detail::Overlap(channel_count, mix)))) {
    return false;
  }
  p.writes[0] = dest;
  p.writes[1] = {p.matrix, uint32_t(p.entries) * kXAudioMixEntry};
  p.writes[2] = channel_count;
  p.writes[3] = lock_range;
  if (!detail::XAudioMixMatrixAccepted(p, p.mode, p.entries, p.matrix)) return false;
  out = p;
  return true;
}

// Step 2 and step 4, the lock's own words as the function keeps them; `pcr` is r13.
template <class Kernel>
inline void XAudioMixLock(const Memory& m, uint32_t lock, uint32_t pcr, Kernel& kernel) {
  using L = XAudioMixLockLayout;
  const uint32_t irql = kernel.RaiseIrqlToDpcLevel();
  uint32_t count = detail::LoadBE32(m, lock + L::kCount);
  if (count == 0 || detail::LoadBE32(m, lock + L::kOwner) != pcr) {
    kernel.AcquireSpinLockAtRaisedIrql(lock + L::kSpinLock);
    detail::StoreBE32(m, lock + L::kOwner, pcr);
    *m.Host(lock + L::kIrql) = uint8_t(irql);
    count = detail::LoadBE32(m, lock + L::kCount);
  }
  detail::StoreBE32(m, lock + L::kCount, count + 1);
}
template <class Kernel>
inline void XAudioMixUnlock(const Memory& m, uint32_t lock, uint32_t pcr, Kernel& kernel) {
  using L = XAudioMixLockLayout;
  const uint32_t count = detail::LoadBE32(m, lock + L::kCount);
  if (count == 0 || detail::LoadBE32(m, lock + L::kOwner) != pcr) return;
  detail::StoreBE32(m, lock + L::kCount, count - 1);
  if (count - 1 != 0) return;
  const uint8_t irql = *m.Host(lock + L::kIrql);
  *m.Host(lock + L::kIrql) = 0;
  detail::StoreBE32(m, lock + L::kOwner, 0);
  kernel.ReleaseSpinLockFromRaisedIrql(lock + L::kSpinLock);
  kernel.LowerIrql(irql);
}

#ifdef ANY360_XDK_XAUDIO_X64
namespace detail {

inline constexpr uint32_t kFlushMode = 0x8040;  // FTZ and DAZ: the guest's flush mode on the host

// The control word set where the code stands (the operations around it are ordered against it).
inline void SetCsr(uint32_t csr) { __asm__ volatile("vldmxcsr %0" : : "m"(csr) : "memory"); }

// The scalar steps of the ramp, each rounded to single precision, operands in the title's order.
__attribute__((target("avx"))) inline float ScalarSub(float a, float b) {
  __asm__ volatile("vsubss %2, %1, %0" : "=x"(a) : "x"(a), "x"(b));
  return a;
}
__attribute__((target("avx"))) inline float ScalarMul(float a, float b) {
  __asm__ volatile("vmulss %2, %1, %0" : "=x"(a) : "x"(a), "x"(b));
  return a;
}

// A float as the scalar unit stores what it loaded: the same bits, a signalling NaN made quiet.
inline uint32_t ScalarStored(uint32_t bits) {
  return (bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) ? bits | 0x00400000u : bits;
}

// A channel's ramp: its first gain and its step a sample and a vector (the steps made with the flush mode off).
struct XAudioMixRamp {
  float now, step, step4;
};

template <bool kSplit>
__attribute__((target("avx,fma"))) inline __m128 XAudioMixFirstGains(const XAudioMixRamp& r, __m128& step4) {
  __m128 step = _mm_set1_ps(r.step), now = _mm_set1_ps(r.now);
  step4 = _mm_set1_ps(r.step4);
  __asm__ volatile("" : "+x"(step), "+x"(now), "+x"(step4));
  return MultiplyAdd<kSplit>(step, _mm_setr_ps(0.0f, 1.0f, 2.0f, 3.0f), now);
}

// One block mixed in: destination = source x gain + destination (mode 0), or overwritten with source x gain.
template <bool kSplit>
__attribute__((target("avx2,fma"), always_inline)) inline void XAudioMixBlockAvx2(uint8_t* d, const uint8_t* s, const XAudioMixRamp& r,
                                                                  bool add) {
  const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  __m128 step4;
  const __m128 g0 = XAudioMixFirstGains<kSplit>(r, step4);
  if (add) {
    const MixRampGains gains = MixRampStart(g0, step4);
    __m256 g01 = Join(gains.g[0], gains.g[1]), g23 = Join(gains.g[2], gains.g[3]);
    MixRampLoopAvx2<kSplit>(d, s, kXAudioMixBlock / kMixRampGroup, g01, g23, Join(gains.step4, gains.step4),
                    _mm256_broadcastsi128_si256(swap));
    return;
  }
  __m128 g = g0;
  for (uint32_t k = 0; k < kXAudioMixBlock; k += 16) {
    StoreGuestVector(d + k, Multiply(LoadGuestVector(s + k, swap), g), swap);
    g = Add(g, step4);
  }
}
template <bool kSplit>
__attribute__((target("avx,fma"), always_inline)) inline void XAudioMixBlock(uint8_t* d, const uint8_t* s, const XAudioMixRamp& r,
                                                             bool add) {
  const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  __m128 step4;
  const __m128 g0 = XAudioMixFirstGains<kSplit>(r, step4);
  if (add) {
    MixRampGains gains = MixRampStart(g0, step4);
    MixRampLoop<kSplit>(d, s, kXAudioMixBlock / kMixRampGroup, gains, swap);
    return;
  }
  __m128 g = g0;
  for (uint32_t k = 0; k < kXAudioMixBlock; k += 16) {
    StoreGuestVector(d + k, Multiply(LoadGuestVector(s + k, swap), g), swap);
    g = Add(g, step4);
  }
}

// The work under the lock, one body for each vector width (`Channel` mixes one block in).
template <class Channel>
__attribute__((always_inline)) inline void XAudioMixWork(const Memory& m, const XAudioMixPlan& p, uint8_t mode,
                                                        uint8_t entries, uint32_t matrix, uint32_t& csr,
                                                        Channel channel) {
  using E = XAudioMixEntryLayout;
  const uint32_t entry_csr = csr, off = csr & ~kFlushMode, on = csr | kFlushMode;
  const auto block = [&](uint32_t samples, uint32_t channel) { return m.Host(samples + (channel << 10)); };
  uint32_t current = entry_csr;
  const auto set = [&](uint32_t word) {
    if (word != current) SetCsr(word);
    current = word;
  };
  if (entries) {
    // The steps first, the scalar unit's flush mode off; then the blocks, the vector unit's on.
    float steps[256][2];
    set(off);
    for (uint32_t i = 0; i < entries; ++i) {
      const uint32_t e = matrix + kXAudioMixEntry * i;
      const float now = std::bit_cast<float>(ScalarStored(LoadBE32(m, e + E::kGainNow)));
      const float wanted = std::bit_cast<float>(ScalarStored(LoadBE32(m, e + E::kGainWanted)));
      steps[i][0] = ScalarMul(ScalarSub(wanted, now), 1.0f / 256.0f);
      steps[i][1] = ScalarMul(steps[i][0], 4.0f);
    }
    for (uint32_t i = 0; i < entries; ++i) {
      const uint32_t e = matrix + kXAudioMixEntry * i;
      const uint8_t from = *m.Host(e + E::kSource), to = *m.Host(e + E::kDestination);
      if (to >= p.destination_channels) continue;
      if (from >= p.source_channels) {
        if (mode != 0) XMemSet(m, p.destination_samples + (uint32_t(to) << 10), 0, kXAudioMixBlock, true);
        continue;
      }
      const uint32_t now_bits = ScalarStored(LoadBE32(m, e + E::kGainNow));
      const uint32_t wanted = ScalarStored(LoadBE32(m, e + E::kGainWanted));
      set(on);
      channel(block(p.destination_samples, to), block(p.source_samples, from),
              XAudioMixRamp{std::bit_cast<float>(now_bits), steps[i][0], steps[i][1]}, mode == 0);
      StoreBE32(m, e + E::kGainNow, wanted);
    }
  } else if (p.source != p.destination && p.destination_channels != 0) {
    for (uint32_t c = 0; c < p.destination_channels; ++c) {
      if (c < p.source_channels) {
        if (mode == 0) {
          set(on);
          channel(block(p.destination_samples, c), block(p.source_samples, c), XAudioMixRamp{1.0f, 0.0f, 0.0f}, true);
        } else {
          XMemCpy(m, p.destination_samples + (c << 10), p.source_samples + (c << 10), kXAudioMixBlock, true);
        }
      } else if (mode != 0) {
        XMemSet(m, p.destination_samples + (c << 10), 0, kXAudioMixBlock, true);
      } else {
        break;
      }
    }
  }
  csr = off;
  set(csr);
}

template <bool kSplit>
struct XAudioMixChannelAvx2 {
  __attribute__((target("avx2,fma"))) void operator()(uint8_t* d, const uint8_t* s, const XAudioMixRamp& r,
                                                      bool add) const {
    XAudioMixBlockAvx2<kSplit>(d, s, r, add);
  }
};
template <bool kSplit>
struct XAudioMixChannelAvx {
  __attribute__((target("avx,fma"))) void operator()(uint8_t* d, const uint8_t* s, const XAudioMixRamp& r,
                                                     bool add) const {
    XAudioMixBlock<kSplit>(d, s, r, add);
  }
};
template <bool kSplit>
__attribute__((target("avx2,fma"))) inline void XAudioMixWorkAvx2(const Memory& m, const XAudioMixPlan& p,
                                                                 uint8_t mode, uint8_t entries, uint32_t matrix,
                                                                 uint32_t& csr) {
  XAudioMixWork(m, p, mode, entries, matrix, csr, XAudioMixChannelAvx2<kSplit>{});
}
template <bool kSplit>
__attribute__((target("avx,fma"))) inline void XAudioMixWorkAvx(const Memory& m, const XAudioMixPlan& p, uint8_t mode,
                                                                uint8_t entries, uint32_t matrix, uint32_t& csr) {
  XAudioMixWork(m, p, mode, entries, matrix, csr, XAudioMixChannelAvx<kSplit>{});
}

}  // namespace detail

// Step 3 under the lock: false declines (nothing written; the caller gives the lock back). `csr` the host's control
// word as the caller keeps it (the host's own word on entry); it comes back as the function leaves it (flush off, as
// its register restore leaves it), and the host's word is written only where it changes.
inline bool XAudioMixLocked(const Memory& m, const XAudioMixPlan& p, uint32_t& csr, HostSimd simd = HostSimd::kAuto) {
  using X = XAudioMixLayout;
  const uint8_t mode = *m.Host(p.mix + X::kMode), entries = *m.Host(p.mix + X::kEntries);
  const uint32_t matrix = detail::LoadBE32(m, p.mix + X::kMatrix);
  if ((mode != p.mode || entries != p.entries || matrix != p.matrix) &&
      !detail::XAudioMixMatrixAccepted(p, mode, entries, matrix)) {
    return false;
  }
  const bool split = p.madd == VectorMultiplyAdd::kSplit;
  if (UseAvx2(simd) && HostSimdSupport().fma) {
    split ? detail::XAudioMixWorkAvx2<true>(m, p, mode, entries, matrix, csr)
          : detail::XAudioMixWorkAvx2<false>(m, p, mode, entries, matrix, csr);
  } else {
    split ? detail::XAudioMixWorkAvx<true>(m, p, mode, entries, matrix, csr)
          : detail::XAudioMixWorkAvx<false>(m, p, mode, entries, matrix, csr);
  }
  return true;
}
#else
inline bool XAudioMixLocked(const Memory&, const XAudioMixPlan&, uint32_t&, HostSimd = HostSimd::kAuto) {
  return false;
}
#endif

// The whole call from its plan: false declines (the lock given back if it was taken; nothing else written). `r3`
// the value it returns.
template <class Kernel>
inline bool XAudioMix(const Memory& m, const XAudioMixPlan& p, uint32_t pcr, Kernel& kernel, uint32_t& csr,
                      uint32_t& r3, HostSimd simd = HostSimd::kAuto) {
  if (p.error) {
#ifdef ANY360_XDK_XAUDIO_X64
    csr &= ~detail::kFlushMode;
    detail::SetCsr(csr);
#endif
    r3 = p.error;
    return true;
  }
  if (p.format) *m.Host(p.destination_voice + XAudioMixVoiceLayout::kChannels) = p.destination_channels;
  XAudioMixLock(m, p.lock, pcr, kernel);
  const bool done = XAudioMixLocked(m, p, csr, simd);
  XAudioMixUnlock(m, p.lock, pcr, kernel);
  r3 = 0;
  return done;
}

}  // namespace any360::xdk
