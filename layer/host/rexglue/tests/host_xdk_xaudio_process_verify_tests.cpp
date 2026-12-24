// XAudio's I3DL2 process through its verify path (any360/host/xdk_natives.h, RunI3dl2ProcessWithImportsSlow) on a guest arena, the
// lock's kernel calls made through stand-ins for the title's imports (the IRQL at the processor region's +0x18, the
// spinlock word holding its owner's region). The reverb's frame is the real binding (XAudioI3dl2Reverb), here on
// inputs it declines, so that its own code runs: a stand-in that moves the reverb's state on (a counter word) and
// returns a result in r3. The title's process is a stand-in that does what the native does (any360/xdk/
// xaudio_effect.h): the lock, the pending bytes, the reverb's frame on the state with 256 samples.
//
// Verify mode: 0 different when the title's code hands the frame what the native hands it; 1 when it hands another
// state, input or sample count, returns another r3 than the frame's, leaves the lock taken or writes the effect; in every case the reverb's frame runs once
// (its state moved on once), the call returns the frame's r3 and the lock is free afterwards (but where the title's
// code leaves it taken). A change pending, or a frame not bound: the title's code alone, nothing counted.
// Run: host_xdk_xaudio_process_verify_tests
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include <xmmintrin.h>

#include "../src/xdk_sides.h"
#include "any360/host/xdk_natives.h"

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
constexpr uint32_t kEffect = kArena + 0x1000, kTable = kArena + 0x100, kStateOffset = 0x400;
constexpr uint32_t kState = kEffect + kStateOffset, kCounter = kState + 0x20;
constexpr uint32_t kPointers = kArena + 0x200, kPcr = kArena + 0x2000, kLock = kArena + 0x3000;
constexpr uint32_t kStack = kArena + 0x30000, kIrql = 0x18, kResult = 0x5EB0;
std::vector<uint8_t> g_arena(kSize);
int g_imports = 0, g_original_calls = 0, g_reverb_runs = 0;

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

// The reverb's frame's own code, standing in: its state moved on, a result in r3.
void ReverbOwn(PPCContext& ctx, uint8_t*) {
  ++g_reverb_runs;
  Put32(ctx.r3.u32 + 0x20, Get32(ctx.r3.u32 + 0x20) + 1);
  ctx.r3.u64 = kResult;
}
// The reverb's frame as a title binds it (ANY360_XDK_BIND_XAUDIO_I3DL2).
void ReverbBound(PPCContext& ctx, uint8_t* base) {
  XAudioI3dl2Reverb(ctx, base, &ReverbOwn, ax::XAudioI3dl2Build::kA, ax::VectorMultiplyAdd::kSplit);
}

// How the title's stand-in departs from the native.
enum class Wrong { kNone, kState, kSamples, kInput, kResult, kLockTaken, kEffectByte, kUnbound };
Wrong g_wrong = Wrong::kNone;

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

// The title's own process, standing in.
void Original(PPCContext& ctx, uint8_t* base) {
  ++g_original_calls;
  const uint32_t effect = ctx.r3.u32, r1 = ctx.r1.u32;
  using L = ax::XAudioI3dl2ProcessLayout;
  ModelKernel kernel{ctx.r13.u32};
  ax::XAudioMixLock(g_memory, kLock, ctx.r13.u32, kernel);
  *At(effect + L::kWetPending) = 0, *At(effect + L::kParametersPending) = 0, *At(effect + L::kResetPending) = 0;
  if (g_wrong == Wrong::kEffectByte) *At(effect + 40) ^= 1;
  if (g_wrong != Wrong::kLockTaken) ax::XAudioMixUnlock(g_memory, kLock, ctx.r13.u32, kernel);
  ctx.r1.u64 = r1 - ax::kXAudioI3dl2ProcessFrame;
  ctx.r3.u64 = effect + Get32(Get32(effect) + 4) + (g_wrong == Wrong::kState ? 16 : 0);
  ctx.r6.u64 = g_wrong == Wrong::kSamples ? 128 : ax::kXAudioI3dl2ProcessSamples;
  if (g_wrong == Wrong::kInput) ctx.r4.u64 += 4;
  if (g_wrong == Wrong::kUnbound) {
    ReverbOwn(ctx, base);
  } else {
    ReverbBound(ctx, base);
  }
  ctx.r1.u64 = r1;
  if (g_wrong == Wrong::kResult) ctx.r3.u64 ^= 1;
}

void Layout() {
  for (size_t i = 0; i < g_arena.size(); ++i) g_arena[i] = uint8_t(i * 7 + 3);
  Put32(kEffect, kTable);
  Put32(kTable + 4, kStateOffset);
  using L = ax::XAudioI3dl2ProcessLayout;
  *At(kEffect + L::kWetPending) = 0, *At(kEffect + L::kParametersPending) = 0, *At(kEffect + L::kResetPending) = 0;
  Put32(kState + 100, 0);
  Put32(kCounter, 0);
  // The frame's inputs not 16-byte aligned: the reverb's binding declines them and runs its own code.
  Put32(kPointers, kArena + 0x8004), Put32(kPointers + 4, kArena + 0x9004);
  for (uint32_t i = 0; i < 5; ++i) Put32(kPointers + 0x40 + 4 * i, kArena + 0xA000 + 0x1000 * i);
  Put32(kLock, 0), Put32(kLock + 4, 0), Put32(kLock + 8, 0), Put32(kLock + 12, 0);
  Put32(kPcr, 0);
  *At(kPcr + kIrql) = 0;
}

PPCContext Entry() {
  PPCContext ctx{};
  ctx.r1.u64 = kStack;
  ctx.r3.u64 = kEffect;
  ctx.r4.u64 = kPointers;
  ctx.r5.u64 = kPointers + 0x40;
  ctx.r13.u64 = kPcr;
  ctx.fpscr.csr = _mm_getcsr();
  return ctx;
}

void Verify() {
  g_mode = Mode::kVerify;
  int calls = 0;
  for (const Wrong wrong :
       {Wrong::kNone, Wrong::kState, Wrong::kSamples, Wrong::kInput, Wrong::kResult, Wrong::kLockTaken,
        Wrong::kEffectByte, Wrong::kUnbound}) {
    for (int pending = 0; pending < 2; ++pending) {
      Layout();
      if (pending) *At(kEffect + ax::XAudioI3dl2ProcessLayout::kParametersPending) = 1;
      const uint32_t state = kState + (wrong == Wrong::kState ? 16 : 0), counter = Get32(state + 0x20);
      g_wrong = wrong;
      g_original_calls = 0, g_reverb_runs = 0;
      PPCContext ctx = Entry();
      const Counters before = GetCounters();
      RunI3dl2ProcessWithImportsSlow(ctx, nullptr, &Original, kLock, &ReverbBound, kImports);
      const Counters after = GetCounters();
      const bool compared = !pending && wrong != Wrong::kUnbound;
      const uint64_t different = compared && wrong != Wrong::kNone ? 1 : 0;
      CHECK(after.verified == before.verified + (compared ? 1 : 0));
      CHECK(after.different == before.different + different);
      if (after.verified != before.verified + (compared ? 1 : 0) || after.different != before.different + different) {
        std::printf("  verify, wrong %d, pending %d: %llu verified, %llu different\n", int(wrong), pending,
                    static_cast<unsigned long long>(after.verified - before.verified),
                    static_cast<unsigned long long>(after.different - before.different));
      }
      CHECK(g_original_calls == 1);
      CHECK(g_reverb_runs == 1);
      CHECK(Get32(state + 0x20) == counter + 1);
      CHECK(ctx.r3.u64 == (wrong == Wrong::kResult ? kResult ^ 1 : kResult));
      CHECK(ctx.r1.u64 == kStack);
      if (wrong == Wrong::kLockTaken) {
        CHECK(Get32(kLock + 4) == 1);
      } else {
        CHECK(Get32(kLock) == 0 && Get32(kLock + 4) == 0 && Get32(kLock + 8) == 0 && *At(kPcr + kIrql) == 0);
      }
      ++calls;
    }
  }
  g_wrong = Wrong::kNone;
  g_mode = Mode::kNative;
  std::printf("  verify: %d calls\n", calls);
}

}  // namespace

int main() {
  g_memory.base = g_arena.data() - kArena;
  g_memory.physical_offset = 0;
  Verify();
  std::printf("host_xdk_xaudio_process_verify_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
