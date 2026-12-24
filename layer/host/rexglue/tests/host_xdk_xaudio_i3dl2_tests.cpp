// XAudio's I3DL2 reverb through its binding (any360/host/xdk_natives.h, XAudioI3dl2Reverb) on states made by
// xdk_xaudio_i3dl2_state.h, the title's own function a stand-in that runs the model (any360/xdk/
// xaudio_i3dl2_reference.h, Fable II's recompiled sub_82CD6010) on the same registers. Native mode: every byte the
// frame leaves outside its stack and the flush mode it leaves in the context, against the model's, entered with the
// flush mode off and on. Verify mode: 0 different for the same results (bytes and flush mode), 1 for a wrong byte,
// the title's own result standing.
// Run: host_xdk_xaudio_i3dl2_tests
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

#include <xmmintrin.h>

#include "any360/host/xdk_natives.h"
#include "any360/xdk/xaudio_i3dl2_reference.h"
#include "xdk_xaudio_i3dl2_state.h"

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
namespace model = ax::reference::xaudio_i3dl2;
using namespace xaudio_i3dl2_test;

constexpr uint32_t kStackBelow = 0x5000;
constexpr uint32_t kFlush = ax::kXAudioI3dl2FlushMask;
bool g_flip = false;
int g_original_calls = 0;

// The title's own function, standing in: the model on the call's registers and the handler's memory (one output
// byte wrong when g_flip).
void Original(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  model::Ctx m;
  m.r1.u64 = ctx.r1.u64;
  m.r3.u64 = ctx.r3.u64;
  m.r4.u64 = ctx.r4.u64;
  m.r5.u64 = ctx.r5.u64;
  m.fpscr.csr = ctx.fpscr.csr;
  _mm_setcsr(m.fpscr.csr);
  model::sub_82CD6010(m, g_memory);
  ctx.fpscr.csr = m.fpscr.csr;
  _mm_setcsr(ctx.fpscr.csr);
  if (g_flip) *g_memory.Host(kOutputs + 5) ^= 1;
}

PPCContext Entry(uint32_t csr) {
  PPCContext ctx{};
  ctx.r1.u64 = kStack;
  ctx.r3.u64 = kState;
  ctx.r4.u64 = kPointers;
  ctx.r5.u64 = kPointers + 0x40;
  ctx.fpscr.csr = csr;
  return ctx;
}

// The two sides' guest bytes the same, the stack below r1 left out.
bool SameOutsideStack(const Side& a, const Side& b) {
  const uint32_t low = kStack - kStackBelow;
  return std::memcmp(a.At(kWorkBegin), b.At(kWorkBegin), low - kWorkBegin) == 0 &&
         std::memcmp(a.At(kStack), b.At(kStack), kWorkEnd - kStack) == 0;
}

// The model's frame on `reference`, from `entry`: the flush mode it leaves.
uint32_t ModelFrame(Side& reference, const PPCContext& entry) {
  const ax::Memory saved = g_memory;
  g_memory = reference.m;
  PPCContext ctx = entry;
  const bool flip = g_flip;
  g_flip = false;
  Original(ctx, nullptr);
  g_flip = flip;
  --g_original_calls;
  g_memory = saved;
  return ctx.fpscr.csr;
}

void NativePath(uint32_t plain) {
  std::mt19937 rng(3);
  Side native, reference;
  int frames = 0;
  for (uint32_t mode = 0; mode < 3; ++mode) {
    for (int s = 0; s < 2; ++s) {
      NewState(native, reference, rng, mode);
      for (int f = 0; f < 4; ++f) {
        NewInputs(native, reference, rng);
        const PPCContext entry = Entry(plain | (f % 2 ? kFlush : 0u));
        const uint32_t model_csr = ModelFrame(reference, entry);
        g_memory = native.m;
        g_mode = Mode::kNative;
        PPCContext ctx = entry;
        _mm_setcsr(entry.fpscr.csr);
        g_original_calls = 0;
        XAudioI3dl2Reverb(ctx, nullptr, &Original);
        const uint32_t host_csr = _mm_getcsr();
        _mm_setcsr(plain);
        CHECK(g_original_calls == 0);
        CHECK(SameOutsideStack(native, reference));
        CHECK((ctx.fpscr.csr & kFlush) == (model_csr & kFlush));
        CHECK(ctx.fpscr.csr == model_csr && host_csr == model_csr);
        if ((ctx.fpscr.csr & kFlush) != (model_csr & kFlush) && g_failures < 4) {
          std::printf("  flush mode: native leaves %04X, the title's code %04X (entered %04X)\n",
                      ctx.fpscr.csr & kFlush, model_csr & kFlush, entry.fpscr.csr & kFlush);
        }
        ++frames;
      }
    }
  }
  std::printf("  native path: %d frames, the model's bytes and flush mode\n", frames);
}

void Verify(uint32_t plain) {
  std::mt19937 rng(5);
  Side native, reference;
  g_mode = Mode::kVerify;
  for (int flip = 0; flip < 2; ++flip) {
    for (const uint32_t flush : {0u, kFlush}) {
      NewState(native, reference, rng, 0);
      NewInputs(native, reference, rng);
      const PPCContext entry = Entry(plain | flush);
      const uint32_t model_csr = ModelFrame(reference, entry);
      if (flip) *reference.At(kOutputs + 5) ^= 1;
      g_memory = native.m;
      g_flip = flip;
      PPCContext ctx = entry;
      _mm_setcsr(entry.fpscr.csr);
      const Counters before = GetCounters();
      g_original_calls = 0;
      XAudioI3dl2Reverb(ctx, nullptr, &Original);
      const Counters after = GetCounters();
      g_flip = false;
      _mm_setcsr(plain);
      CHECK(g_original_calls >= 1);
      CHECK(after.verified == before.verified + 1);
      CHECK(after.different == before.different + uint64_t(flip));
      if (after.different != before.different + uint64_t(flip)) {
        std::printf("  verify, flip %d, entered flush %04X: %llu different\n", flip, flush,
                    static_cast<unsigned long long>(after.different - before.different));
      }
      // The title's own result stands.
      CHECK(SameOutsideStack(native, reference));
      CHECK(ctx.fpscr.csr == model_csr);
    }
  }
  g_mode = Mode::kNative;
}

}  // namespace

int main() {
  const uint32_t plain = _mm_getcsr() & ~kFlush;
  NativePath(plain);
  Verify(plain);
  std::printf("host_xdk_xaudio_i3dl2_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
