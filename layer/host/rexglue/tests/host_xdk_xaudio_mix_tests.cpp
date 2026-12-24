// XAudio's mix through its binding (any360/host/xdk_natives.h): XAudioMixNative and the slow path's verify and bench
// modes on a guest arena, the lock's kernel calls made through stand-ins for the title's imports (the IRQL at the
// processor region's +0x18, the spinlock word holding its owner's region), the title's own function a stand-in that
// runs the model (any360/xdk/xaudio_mix_reference.h). Every byte of the arena, r1, r3 and the flush mode against the
// model; a declined call leaves the arena and the registers as they were and calls nothing; verify mode reports 0
// different for the same results and 1 for a wrong one; the lock free afterwards.
// Run: host_xdk_xaudio_mix_tests
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include <xmmintrin.h>

#include "any360/host/xdk_natives.h"
#include "any360/xdk/xaudio_mix_reference.h"

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

using namespace any360::host::rexglue::xdk;
namespace ax = any360::xdk;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x40000u;
constexpr uint32_t kMix = kArena, kMatrix = kArena + 0x100, kSource = kArena + 0x1000, kDestination = kArena + 0x1100;
constexpr uint32_t kPcr = kArena + 0x2000, kLock = kArena + 0x3000, kFillStep = kArena + 0x3100, kStack = kArena + 0x8000;
constexpr uint32_t kSourceSamples = kArena + 0x10000, kDestinationSamples = kArena + 0x20000, kIrql = 0x18;
std::vector<uint8_t> g_arena(kSize);
int g_imports = 0, g_original_calls = 0;
bool g_flip = false;

uint8_t* At(uint32_t address) { return g_arena.data() + (address - kArena); }
void Put32(uint32_t address, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(At(address), &v, 4);
}
uint32_t Get32(uint32_t address) {
  uint32_t v;
  std::memcpy(&v, At(address), 4);
  return std::byteswap(v);
}

// The title's kernel imports, as any360::sys makes them.
void Raise(PPCContext& ctx, uint8_t*) {
  ++g_imports;
  ctx.r3.u64 = *At(ctx.r13.u32 + kIrql);
  *At(ctx.r13.u32 + kIrql) = 2;
}
void Acquire(PPCContext& ctx, uint8_t*) {
  ++g_imports;
  Put32(ctx.r3.u32, ctx.r13.u32);
}
void Release(PPCContext& ctx, uint8_t*) {
  ++g_imports;
  Put32(ctx.r3.u32, 0);
}
void Lower(PPCContext& ctx, uint8_t*) {
  ++g_imports;
  *At(ctx.r13.u32 + kIrql) = uint8_t(ctx.r3.u32);
}
constexpr XAudioMixImports kImports{&Raise, &Acquire, &Release, &Lower};

// The model's kernel: the same words, no count.
struct ModelKernel {
  uint32_t pcr;
  uint32_t RaiseIrqlToDpcLevel() {
    const uint32_t old = *At(pcr + kIrql);
    *At(pcr + kIrql) = 2;
    return old;
  }
  void AcquireSpinLockAtRaisedIrql(uint32_t lock) { Put32(lock, pcr); }
  void ReleaseSpinLockFromRaisedIrql(uint32_t lock) { Put32(lock, 0); }
  void LowerIrql(uint32_t irql) { *At(pcr + kIrql) = uint8_t(irql); }
};

// The title's own function, standing in: the model on the call's registers (one byte of the destination wrong when
// g_flip).
void Original(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  ModelKernel kernel{ctx.r13.u32};
  uint32_t csr = ctx.fpscr.csr;
  _mm_setcsr(csr);
  ctx.r3.u64 = ax::reference::XAudioMix(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, kLock, ctx.r13.u32, kernel, csr);
  ctx.fpscr.csr = csr;
  if (g_flip) *At(kDestinationSamples + 5) ^= 1;
}

float Gain(std::mt19937_64& rng) { return float(int(rng() % 2001) - 1000) / 1000.0f; }

void Layout(std::mt19937_64& rng, uint32_t mode, uint32_t entries) {
  for (uint8_t& b : g_arena) b = uint8_t(rng());
  for (uint32_t i = 0; i < 8 * 256; ++i) {
    Put32(kSourceSamples + 4 * i, std::bit_cast<uint32_t>(Gain(rng)));
    Put32(kDestinationSamples + 4 * i, std::bit_cast<uint32_t>(Gain(rng)));
  }
  *At(kMix + 16) = uint8_t(entries);
  Put32(kMix + 20, kMatrix);
  *At(kMix + 25) = 2;
  *At(kMix + 26) = uint8_t(mode);
  for (uint32_t i = 0; i < entries; ++i) {
    *At(kMatrix + 12 * i) = uint8_t(rng() % 3);
    *At(kMatrix + 12 * i + 1) = uint8_t(rng() % 5);
    Put32(kMatrix + 12 * i + 4, std::bit_cast<uint32_t>(Gain(rng)));
    Put32(kMatrix + 12 * i + 8, std::bit_cast<uint32_t>(Gain(rng)));
  }
  for (const uint32_t voice : {kSource, kDestination}) {
    *At(voice + 13) = 8;
    Put32(voice + 16, 48000);
    *At(voice + 21) = voice == kSource ? 2 : 4;
    Put32(voice + 24, 48000);
    Put32(voice + 28, voice == kSource ? kSourceSamples : kDestinationSamples);
  }
  Put32(kLock, 0), Put32(kLock + 4, 0), Put32(kLock + 8, 0), Put32(kLock + 12, 0);
  Put32(kPcr, 0);
  *At(kPcr + kIrql) = 0;
  Put32(kFillStep, 16);
}

PPCContext Entry(std::mt19937_64& rng) {
  PPCContext ctx{};
  for (uint64_t* r : {&ctx.r6.u64, &ctx.r7.u64, &ctx.r8.u64, &ctx.r31.u64}) *r = rng();
  ctx.r1.u64 = kStack;
  ctx.r3.u64 = kMix;
  ctx.r4.u64 = kSource + 8;
  ctx.r5.u64 = kDestination + 8;
  ctx.r13.u64 = kPcr;
  ctx.fpscr.csr = 0x1F80 | (rng() % 2 ? 0x8040u : 0u);
  return ctx;
}

// The model's result from the arena as it is: the bytes, r3 and the control word; the arena put back.
struct Expected {
  std::vector<uint8_t> arena;
  uint32_t r3, csr;
};
Expected Model(const PPCContext& entry) {
  const std::vector<uint8_t> before = g_arena;
  PPCContext ctx = entry;
  const bool flip = g_flip;
  g_flip = false;
  Original(ctx, nullptr);
  g_flip = flip;
  --g_original_calls;
  Expected e{g_arena, ctx.r3.u32, ctx.fpscr.csr};
  g_arena = before;
  return e;
}

void NativePath() {
  std::mt19937_64 rng(5);
  int taken = 0;
  for (int i = 0; i < 200; ++i) {
    Layout(rng, i % 3 == 0 ? 2 : 0, 1 + uint32_t(i % 6));
    const PPCContext entry = Entry(rng);
    const Expected e = Model(entry);
    PPCContext ctx = entry;
    g_imports = 0;
    _mm_setcsr(entry.fpscr.csr);
    const bool done = XAudioMixNative(ctx, nullptr, kLock, kFillStep, kImports);
    CHECK(done);
    taken += done;
    CHECK(g_arena == e.arena);
    CHECK(ctx.r3.u32 == e.r3);
    CHECK(ctx.r1.u64 == entry.r1.u64);
    CHECK(ctx.r13.u64 == entry.r13.u64);
    CHECK(ctx.fpscr.csr == e.csr);
    CHECK(g_imports == 4);
    CHECK(Get32(kLock) == 0 && Get32(kLock + 4) == 0 && *At(kPcr + kIrql) == 0);
  }
  std::printf("  native path: %d calls, the model's bytes, r3 and flush mode\n", taken);
}

void Declined() {
  std::mt19937_64 rng(7);
  Layout(rng, 0, 3);
  PPCContext entry = Entry(rng);
  entry.r4.u64 = 0;
  const std::vector<uint8_t> before = g_arena;
  PPCContext ctx = entry;
  g_imports = 0;
  CHECK(!XAudioMixNative(ctx, nullptr, kLock, kFillStep, kImports));
  CHECK(g_arena == before);
  CHECK(g_imports == 0);
  CHECK(std::memcmp(&ctx, &entry, sizeof ctx) == 0);
  // A clear without XMemSet's step of 16: declined too, the title's own code runs.
  Layout(rng, 2, 3);
  *At(kMatrix) = 7;  // a source channel past the source's: a clear in mode 2
  Put32(kFillStep, 1);
  entry = Entry(rng);
  ctx = entry;
  g_imports = 0;
  CHECK(!XAudioMixNative(ctx, nullptr, kLock, kFillStep, kImports));
  CHECK(g_imports == 0);
  CHECK(ctx.r3.u64 == entry.r3.u64 && ctx.r4.u64 == entry.r4.u64 && ctx.r5.u64 == entry.r5.u64);
}

void VerifyAndBench() {
  std::mt19937_64 rng(11);
  for (const Mode mode : {Mode::kVerify, Mode::kBench}) {
    g_mode = mode;
    for (int flip = 0; flip < 2; ++flip) {
      if (mode == Mode::kBench && flip) continue;
      Layout(rng, 0, 4);
      const PPCContext entry = Entry(rng);
      const Expected e = Model(entry);
      g_flip = flip;
      PPCContext ctx = entry;
      _mm_setcsr(entry.fpscr.csr);
      const Counters before = GetCounters();
      g_original_calls = 0;
      RunXAudioMixSlow(ctx, nullptr, &Original, kLock, kFillStep, kImports);
      const Counters after = GetCounters();
      g_flip = false;
      CHECK(g_original_calls >= 1);
      CHECK(ctx.r3.u32 == e.r3);
      CHECK(ctx.r1.u64 == entry.r1.u64);
      // The lock given back, the IRQL as it was.
      CHECK(Get32(kLock) == 0 && Get32(kLock + 4) == 0 && Get32(kLock + 8) == 0 && *At(kPcr + kIrql) == 0);
      if (mode == Mode::kVerify) {
        CHECK(after.verified == before.verified + 1);
        CHECK(after.different == before.different + uint64_t(flip));
        // The title's own result stands.
        std::vector<uint8_t> expected = e.arena;
        if (flip) expected[kDestinationSamples + 5 - kArena] ^= 1;
        CHECK(g_arena == expected);
      } else {
        CHECK(g_arena == e.arena);
      }
    }
  }
  g_mode = Mode::kNative;
}

}  // namespace

int main() {
  g_memory.base = g_arena.data() - kArena;
  g_memory.physical_offset = 0;
  g_mode = Mode::kNative;
  if (!ax::detail::HostHasFma()) {
    std::printf("host_xdk_xaudio_mix_tests: this host has no FMA3: the native declines every call\n");
    return 0;
  }
  NativePath();
  Declined();
  VerifyAndBench();
  std::printf("host_xdk_xaudio_mix_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
