// End to end, one build a binary: XAudio's process of an I3DL2 effect as a title's own code does it (the function, the
// reverb's frame and stages it calls and its parameter steps, its recompiled statements made into a model by
// tools/ppc_model.py at build time, run through the PowerPC ABI on the title's image) against the native
// (any360/xdk/xaudio_effect.h: XAudio's lock, then the reverb's native frame of the title's build, xaudio_i3dl2.h), on the
// states of xdk_xaudio_i3dl2_tests: sequences of frames in the three input modes, entered with the flush mode off and
// on, the lock free, held by the calling thread or by another; every byte but the model's stack below r1, the lock's
// words, the kernel calls (in order, with their arguments) and the flush mode compared. A change pending (each of the
// three bytes) is declined by the native with nothing written and no kernel call.
//
//   xdk_xaudio_effect_builds_tests_<title> <the title's image.bin> [bench [runs]]
// With `bench`: a frame timed on the native and on the title's code (xdk_xaudio_builds_bench.h), then the function
// alone (the reverb's frame an empty external call in the title's model, not called by the native).
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "any360/xdk/xaudio_effect.h"
#include "any360/xdk/xaudio_i3dl2.h"
#include "xdk_test.h"
#include "xdk_xaudio_builds_bench.h"
#include "xdk_xaudio_i3dl2_state.h"

namespace xaudio_effect_test {

namespace xdk = any360::xdk;
constexpr uint32_t kPcr = 0x1F2000, kIrql = 0x18;

// The lock's kernel calls, logged.
struct Kernel {
  const xdk::Memory* m = nullptr;
  std::string log;
  bool keep = true;  // the log written (the bench keeps none: no allocation)
  uint32_t RaiseIrqlToDpcLevel() {
    const uint32_t old = *m->Host(kPcr + kIrql);
    *m->Host(kPcr + kIrql) = 2;
    if (keep) log += "R" + std::to_string(old);
    return old;
  }
  void AcquireSpinLockAtRaisedIrql(uint32_t lock) {
    xdk::detail::StoreBE32(*m, lock, kPcr);
    if (keep) log += "A" + std::to_string(lock);
  }
  void ReleaseSpinLockFromRaisedIrql(uint32_t lock) {
    xdk::detail::StoreBE32(*m, lock, 0);
    if (keep) log += "U" + std::to_string(lock);
  }
  void LowerIrql(uint32_t irql) {
    *m->Host(kPcr + kIrql) = uint8_t(irql);
    if (keep) log += "L" + std::to_string(irql);
  }
};
Kernel* g_kernel = nullptr;
uint64_t g_external = 0;
inline void Import(any360::xdk::ppc_model::Ctx& ctx, uint32_t ordinal) {
  switch (ordinal) {
    case 77: g_kernel->AcquireSpinLockAtRaisedIrql(ctx.r3.u32); break;
    case 133: ctx.r3.u64 = g_kernel->RaiseIrqlToDpcLevel(); break;
    case 137: g_kernel->ReleaseSpinLockFromRaisedIrql(ctx.r3.u32); break;
    case 179: g_kernel->LowerIrql(ctx.r3.u32); break;
    default: std::abort();
  }
}

}  // namespace xaudio_effect_test

#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) xaudio_effect_test::Import(ctx, ordinal)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) (++xaudio_effect_test::g_external)
#include XDK_EFFECT_HEADER
#include "vmaddfp_form.h"  // XDK_EFFECT_MADD, read from the title's generated code
#include XDK_EFFECT_ALONE_HEADER

namespace {

using namespace xaudio_effect_test;
using namespace xaudio_i3dl2_test;

constexpr uint32_t kImageBase = 0x82000000u;
constexpr uint32_t kStackBelow = 0x5000;
constexpr uint32_t kEffect = 0x1F0000, kTable = 0x1F1000;
constexpr uint32_t kLock = XDK_EFFECT_LOCK;
constexpr xdk::XAudioI3dl2Build kBuild = xdk::XAudioI3dl2Build::XDK_EFFECT_REVERB_BUILD;
constexpr xdk::VectorMultiplyAdd kMadd = xdk::VectorMultiplyAdd::XDK_EFFECT_MADD;

std::vector<uint8_t> g_image;

struct TitleSide : Side {
  TitleSide() {
    guest.Commit(kImageBase, uint32_t(g_image.size()));
    std::memcpy(At(kImageBase), g_image.data(), g_image.size());
    guest.Commit(kLock, 16);
  }
};

// The effect's words: its table (the reverb's state at the effect plus the table's word +4), the wet level, nothing
// pending; the lock free, held by this thread (`held`), or by another (its count and owner).
void Lay(TitleSide& s, std::mt19937& rng, uint32_t lock_mode, uint32_t held) {
  xdk::detail::StoreBE32(s.m, kEffect, kTable);
  xdk::detail::StoreBE32(s.m, kTable + 4, kState - kEffect);
  xdk::detail::StoreBE32(s.m, kEffect + 184, std::bit_cast<uint32_t>(0.5f));
  *s.At(kEffect + 188) = 0, *s.At(kEffect + 189) = 0, *s.At(kEffect + 190) = 0;
  *s.At(kPcr + kIrql) = 0;
  const uint32_t words[4] = {lock_mode == 2 ? 0x1F3000u : lock_mode == 1 ? kPcr : 0u,
                             lock_mode == 0 ? 0u : held, lock_mode == 1 ? kPcr : lock_mode == 2 ? 0x1F3000u : 0u,
                             lock_mode == 1 ? 0x01000000u : 0u};
  for (int i = 0; i < 4; ++i) xdk::detail::StoreBE32(s.m, kLock + 4 * i, words[i]);
  (void)rng;
}

struct Out {
  uint32_t csr = 0;
  std::string log;
};

Out Model(TitleSide& s, uint32_t r1, uint32_t entry, bool alone = false, bool keep = true) {
  Kernel k;
  k.m = &s.m;
  k.keep = keep;
  g_kernel = &k;
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = r1;
  ctx.r3.u64 = kEffect;
  ctx.r4.u64 = kPointers;
  ctx.r5.u64 = kPointers + 0x40;
  ctx.r13.u64 = kPcr;
  ctx.fpscr.csr = entry;
  _mm_setcsr(entry);
  if (alone) {
    XDK_EFFECT_ALONE_FUNCTION(ctx, s.m);
  } else {
    XDK_EFFECT_FUNCTION(ctx, s.m);
  }
  Out o;
  o.csr = _mm_getcsr();
  o.log = k.log;
  return o;
}

// The native: false when it declined.
bool Native(TitleSide& s, uint32_t r1, uint32_t entry, Out& o) {
  Kernel k;
  k.m = &s.m;
  _mm_setcsr(entry);
  uint32_t csr = entry;
  bool planned = true;
  const bool done = xdk::XAudioI3dl2Process(s.m, kEffect, kLock, kPcr, k, [&](uint32_t state) {
    const uint32_t frame = r1 - xdk::kXAudioI3dl2ProcessFrame;
    xdk::XAudioI3dl2Plan plan;
    planned = xdk::XAudioI3dl2Planned(s.m, frame, state, kPointers, kPointers + 0x40, plan, kBuild, kMadd);
    if (planned) xdk::XAudioI3dl2Reverb(s.m, frame, state, plan, csr);
  });
  CHECK(planned);
  o.csr = _mm_getcsr();
  o.log = k.log;
  return done;
}

bool Same(const TitleSide& a, const TitleSide& b, uint32_t r1, const Out& x, const Out& y, bool show) {
  for (uint32_t at = kWorkBegin; at < kWorkEnd; at += 4) {
    if (at >= r1 - kStackBelow && at < r1) continue;
    if (std::memcmp(a.At(at), b.At(at), 4) != 0) {
      if (show && xdk_test::g_failures < 3) {
        std::printf("  first difference at %08X: %08X / %08X\n", at, xdk::detail::LoadBE32(a.m, at),
                    xdk::detail::LoadBE32(b.m, at));
      }
      return false;
    }
  }
  const bool lock = std::memcmp(a.At(kLock), b.At(kLock), 16) == 0;
  const bool flush = ((x.csr ^ y.csr) & xdk::kXAudioI3dl2FlushMask) == 0;
  if (show && !(lock && flush && x.log == y.log) && xdk_test::g_failures < 3) {
    std::printf("  lock %s, csr %08X / %08X, kernel %s / %s\n", lock ? "same" : "differs", x.csr, y.csr,
                x.log.c_str(), y.log.c_str());
  }
  return lock && flush && x.log == y.log;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: %s <the title's image.bin>\n", argv[0]);
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  g_image.assign(std::istreambuf_iterator<char>(in), {});
  if (g_image.size() < 0x10000 || g_image.size() > 0x8000000) {
    std::printf("%s: not an image (%zu bytes)\n", argv[1], g_image.size());
    return 2;
  }
  if (kMadd == xdk::VectorMultiplyAdd::kFused && !xdk::i3dl2::kHostRunsFrameFma) {
    std::printf("xdk_xaudio_effect_builds_tests (%s): this host has no AVX2, FMA and MOVBE: the reverb declines\n",
                XDK_EFFECT_TITLE);
    return 0;
  }
  TitleSide native, reference;
  const uint32_t plain = _mm_getcsr() & ~xdk::kXAudioI3dl2FlushMask;
  if (argc > 2 && std::string(argv[2]) == "bench") {
    std::mt19937 rng(5);
    NewState(native, reference, rng, 0, 1.0f, true, true, true);
    NewInputs(native, reference, rng);
    Lay(native, rng, 0, 0);
    Lay(reference, rng, 0, 0);
    const std::vector<uint8_t> start(native.At(kState), native.At(kState) + xdk::kXAudioI3dl2StateSize);
    xdk::XAudioI3dl2Plan plan;
    const uint32_t frame = kStack - xdk::kXAudioI3dl2ProcessFrame;
    if (!xdk::XAudioI3dl2Planned(native.m, frame, kState, kPointers, kPointers + 0x40, plan, kBuild, kMadd)) return 1;
    const auto reset = [&](int) {
      std::memcpy(native.At(kState), start.data(), start.size());
      std::memcpy(reference.At(kState), start.data(), start.size());
      _mm_setcsr(plain);
    };
    Kernel k;
    k.m = &native.m;
    k.keep = false;
    const int runs = argc > 3 ? std::atoi(argv[3]) : 5;
    int result = xaudio_builds_bench::Bench(
        "XAudio I3DL2 process", XDK_EFFECT_TITLE, runs, 1000, reset,
        [&](int) {
          xdk::XAudioI3dl2Process(native.m, kEffect, kLock, kPcr, k, [&](uint32_t state) {
            uint32_t csr = plain;
            xdk::XAudioI3dl2Reverb(native.m, frame, state, plan, csr);
          });
        },
        [&](int) { Model(reference, kStack, plain, false, false); });
    result |= xaudio_builds_bench::Bench(
        "XAudio I3DL2 process alone", XDK_EFFECT_TITLE, runs, 4000, [&](int) {},
        [&](int) {
          xdk::XAudioI3dl2Process(native.m, kEffect, kLock, kPcr, k, [&](uint32_t) {});
        },
        [&](int) { Model(reference, kStack, plain, true, false); }, 32);
    _mm_setcsr(plain);
    return result;
  }
  std::mt19937 rng(0xEFF);
  uint64_t frames = 0, declined = 0, external_before = g_external;
  uint64_t by_lock[3] = {};
  for (const uint32_t entry : {plain, plain | xdk::kXAudioI3dl2FlushMask}) {
    for (uint32_t mode = 0; mode < 3; ++mode) {
      for (int s = 0; s < 6; ++s) {
        NewState(native, reference, rng, mode, 1.0f, s % 2 == 1, true, s / 2 % 2 == 1);
        std::memcpy(native.At(kStack - 0x8000), reference.At(kStack - 0x8000), 0x9000);
        const uint32_t r1 = kStack - 16 * (rng() % 8);
        for (int f = 0; f < 6; ++f) {
          NewInputs(native, reference, rng);
          const uint32_t lock_mode = uint32_t(rng() % 3), held = 1 + uint32_t(rng() % 3);
          Lay(native, rng, lock_mode, held);
          Lay(reference, rng, lock_mode, held);
          if (rng() % 4 == 0) {
            const uint32_t pending = 188 + uint32_t(rng() % 3);
            *native.At(kEffect + pending) = 1;
            const std::vector<uint8_t> before(native.At(kWorkBegin), native.At(kWorkEnd));
            const std::vector<uint8_t> lock(native.At(kLock), native.At(kLock + 16));
            Out o;
            CHECK(!Native(native, r1, entry, o));
            CHECK(o.log.empty());
            CHECK(std::memcmp(before.data(), native.At(kWorkBegin), before.size()) == 0);
            CHECK(std::memcmp(lock.data(), native.At(kLock), 16) == 0);
            *native.At(kEffect + pending) = 0;
            ++declined;
          }
          Out n;
          const bool done = Native(native, r1, entry, n);
          CHECK(done);
          const Out o = Model(reference, r1, entry);
          _mm_setcsr(plain);
          ++frames;
          ++by_lock[lock_mode];
          const bool same = done && Same(reference, native, r1, o, n, true);
          CHECK(same);
          if (!same) {
            std::printf("  entry %08X, mode %u, sequence %d, frame %d, lock %u: native and model differ\n", entry,
                        mode, s, f, lock_mode);
            return xdk_test::Finish("xdk_xaudio_effect_builds_tests_" XDK_EFFECT_TITLE);
          }
        }
      }
    }
  }
  CHECK(g_external == external_before);
  _mm_setcsr(plain);
  std::printf("  %s (reverb build %d, vmaddfp %s): %llu frames against the title's code (lock free %llu, held by the "
              "thread %llu, by another %llu); %llu changes pending declined\n",
              XDK_EFFECT_TITLE, int(kBuild), kMadd == xdk::VectorMultiplyAdd::kFused ? "fused" : "split",
              (unsigned long long)frames, (unsigned long long)by_lock[0], (unsigned long long)by_lock[1],
              (unsigned long long)by_lock[2], (unsigned long long)declined);
  CHECK(frames > 150 && declined > 10);
  return xdk_test::Finish("xdk_xaudio_effect_builds_tests_" XDK_EFFECT_TITLE);
}
