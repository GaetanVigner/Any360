// What xdk_xaudio_mix_tests, xdk_xaudio_mix_original_tests and xdk_xaudio_mix_bench share: where a call's
// structures go in the guest space (a sparse reservation, xdk_xaudio_reverb_state.h), a kernel doing the lock's four
// calls as any360::sys does them (any360/sys/threading.h: the IRQL at the processor region's +0x18, a spinlock word
// holding its owner's region), and calls drawn at random (the same bytes on every side).
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "xdk_xaudio_reverb_state.h"

#include "any360/xdk/xaudio_mix.h"

namespace xaudio_mix_test {

namespace xdk = any360::xdk;
using xaudio_reverb_test::SparseGuest;

constexpr uint32_t kWork = 0x100000, kWorkEnd = 0x140000;
constexpr uint32_t kMix = 0x100000, kMatrix = 0x100100, kSourceVoice = 0x101000, kDestinationVoice = 0x101100;
constexpr uint32_t kPcr = 0x102000, kOwnLock = 0x103000, kStack = 0x108000;
constexpr uint32_t kSourceSamples = 0x110000, kDestinationSamples = 0x120000;
constexpr uint32_t kIrql = 0x18;
// Crackdown's build: its lock, the constants its code loads (0, 1, 2, 3, 4, 1/256) and XMemSet's and XMemCpy's step
// globals (16, 1): where the title's own code finds them.
constexpr uint32_t kTitleLock = 0x82D2AF58;
struct Constant {
  uint32_t at, bits;
};
constexpr Constant kTitleConstants[] = {{0x82000B9C, 0x40800000u}, {0x8200DEB8, 0x3B800000u}, {0x82000BB8, 0x40400000u},
                                        {0x82000A8C, 0x40000000u}, {0x82000A90, 0x3F800000u}, {0x82000A94, 0x00000000u},
                                        {0x82B84FE8, 16},          {0x82B84FE4, 1}};

inline void Put32(const xdk::Memory& m, uint32_t at, uint32_t v) { xdk::detail::StoreBE32(m, at, v); }
inline uint32_t Get32(const xdk::Memory& m, uint32_t at) { return xdk::detail::LoadBE32(m, at); }

struct Side {
  SparseGuest guest;
  xdk::Memory m;
  Side() {
    guest.Commit(kWork, kWorkEnd - kWork);
    guest.Commit(kTitleLock, 16);
    for (const Constant& c : kTitleConstants) guest.Commit(c.at, 4);
    m = guest.Memory();
    for (const Constant& c : kTitleConstants) Put32(m, c.at, c.bits);
  }
};

// The lock's kernel calls as any360::sys makes them, with a log of the calls.
struct Kernel {
  const xdk::Memory* m = nullptr;
  uint32_t pcr = kPcr;
  std::string log;
  bool blocked = false;  // a spinlock taken while another holds it (a test would wait forever)
  uint32_t RaiseIrqlToDpcLevel() {
    const uint32_t old = *m->Host(pcr + kIrql);
    *m->Host(pcr + kIrql) = 2;
    log += "R" + std::to_string(old);
    return old;
  }
  void AcquireSpinLockAtRaisedIrql(uint32_t lock) {
    if (Get32(*m, lock) != 0) blocked = true;
    Put32(*m, lock, pcr);
    log += "A";
  }
  void ReleaseSpinLockFromRaisedIrql(uint32_t lock) {
    Put32(*m, lock, 0);
    log += "U";
  }
  void LowerIrql(uint32_t irql) {
    *m->Host(pcr + kIrql) = uint8_t(irql);
    log += "L" + std::to_string(irql);
  }
};

// A call drawn: what goes in memory and the registers.
struct Call {
  uint32_t r3 = kMix, r4 = kSourceVoice + 8, r5 = kDestinationVoice + 8, lock = kOwnLock;
  uint32_t csr = 0x1F80;
};

inline uint32_t SampleBits(std::mt19937_64& rng, bool special) {
  if (special) {
    switch (rng() % 10) {
      case 0: return 0x00000001u;
      case 1: return 0x807FFFFFu;
      case 2: return 0x80000000u;
      case 3: return 0x7F800000u;
      case 4: return 0x7FC00001u;
      case 5: return 0x7F800001u;  // a signalling NaN
      case 6: return 0x00800000u;
      case 7: return uint32_t(rng()) & 0x807FFFFFu;
      default: return uint32_t(rng());
    }
  }
  return std::bit_cast<uint32_t>(float(int32_t(uint32_t(rng()))) / 2147483648.0f);
}

// Lays out one call on every side. `kind`: 0 a matrix, 1 no matrix, 2 the same voice twice (no matrix).
inline Call NewCall(std::vector<Side*> sides, std::mt19937_64& rng, uint32_t lock, int kind, uint32_t mode,
                    bool specials) {
  Call c;
  c.lock = lock;
  if (kind == 2) c.r4 = c.r5;
  const uint32_t source_channels = rng() % 7, destination_channels = rng() % 9;
  const uint32_t entries = kind == 0 ? 1 + rng() % 16 : 0;
  std::vector<uint8_t> work(kWorkEnd - kWork);
  for (size_t i = 0; i < work.size(); i += 4) {
    const uint32_t v = std::byteswap(SampleBits(rng, specials && rng() % 8 == 0));
    std::memcpy(&work[i], &v, 4);
  }
  const auto put = [&](uint32_t at, uint32_t v) {
    v = std::byteswap(v);
    std::memcpy(&work[at - kWork], &v, 4);
  };
  const auto put8 = [&](uint32_t at, uint8_t v) { work[at - kWork] = v; };
  put8(kMix + 16, uint8_t(entries));
  put(kMix + 20, kMatrix);
  put8(kMix + 25, uint8_t(rng() % 9));
  put8(kMix + 26, uint8_t(mode));
  for (uint32_t i = 0; i < entries; ++i) {
    const uint32_t e = kMatrix + 12 * i;
    put8(e, uint8_t(rng() % 8));
    put8(e + 1, uint8_t(rng() % 10));
    // The gains: small ramps, equal ones, and now and then ones whose difference is a denormal.
    const uint32_t now = SampleBits(rng, specials && rng() % 4 == 0);
    uint32_t wanted = rng() % 4 == 0 ? now : SampleBits(rng, specials && rng() % 4 == 0);
    if (rng() % 8 == 0) wanted = now + 1;
    put(e + 4, now);
    put(e + 8, wanted);
  }
  for (uint32_t voice : {kSourceVoice, kDestinationVoice}) {
    const bool source = voice == kSourceVoice;
    put8(voice + 13, uint8_t(1 + rng() % 8));
    put(voice + 16, rng() % 16 == 0 ? 0 : (rng() % 2 ? 48000 : 24000));
    put8(voice + 21, uint8_t(source ? source_channels : destination_channels));
    put(voice + 24, rng() % 16 == 0 ? 0 : (rng() % 2 ? 48000 : 44100));
    put(voice + 28, source ? kSourceSamples : kDestinationSamples);
  }
  put(kPcr, 0);
  put8(kPcr + kIrql, uint8_t(rng() % 2));
  c.csr = 0x1F80 | (rng() % 2 ? 0x8040u : 0u) | (rng() % 16 == 0 ? uint32_t(rng() % 4) << 13 : 0u);
  // The lock: free, or already this thread's (a count, its owner, the IRQL to go back to).
  const bool held = rng() % 4 == 0;
  const uint32_t count = held ? 1 + uint32_t(rng() % 3) : 0;
  for (Side* s : sides) {
    std::memcpy(s->m.Host(kWork), work.data(), work.size());
    Put32(s->m, lock, held ? kPcr : 0);
    Put32(s->m, lock + 4, count);
    Put32(s->m, lock + 8, held ? kPcr : 0);
    Put32(s->m, lock + 12, held ? 0x01000000u : 0);
  }
  return c;
}

// The bytes a call may leave changed apart from its stack frame: the work region but the frame, the lock.
inline bool SameMemory(const Side& a, const Side& b, uint32_t lock, uint32_t* where = nullptr) {
  const auto differ = [&](uint32_t from, uint32_t to) {
    for (uint32_t at = from; at < to; ++at) {
      if (*a.m.Host(at) != *b.m.Host(at)) {
        if (where) *where = at;
        return true;
      }
    }
    return false;
  };
  return !differ(kWork, kStack - 0x1000) && !differ(kStack, kWorkEnd) && !differ(lock, lock + 16);
}

}  // namespace xaudio_mix_test
