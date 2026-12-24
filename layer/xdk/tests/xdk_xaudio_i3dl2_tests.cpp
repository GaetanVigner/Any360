// XAudio's I3DL2 reverb written as C++ (any360/xdk/xaudio_i3dl2.h) against its model (any360/xdk/
// xaudio_i3dl2_reference.h, Fable II's recompiled sub_82CD6010 and its stages): one frame at a time on states made
// here (random samples and coefficients, positions and taps, fades on both sides of a frame), every byte of the
// state, the four outputs and the caller's word compared (the model's stack below r1 left out: the native keeps its
// work buffers on the host), and nothing else written, over sequences of frames in the three input modes, with and
// without the host's FMA unit, outputs laid over the inputs; reverbs dying out in silence (denormals), entered with
// the flush mode off and on; the crossfading delays' paths and the late lines' two ways (sample by sample in the
// guest's memory, a frame at a time) counted (each must run). Also: the model gives the same
// bits whatever its stack held (its work buffers are written before they are read), the double-rounded multiply-add's
// own case, and the plan's declines.
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "any360/xdk/xaudio_i3dl2.h"
#include "any360/xdk/xaudio_i3dl2_reference.h"
#include "xdk_test.h"
#include "xdk_xaudio_i3dl2_state.h"

namespace {

namespace xdk = any360::xdk;
namespace model = xdk::reference::xaudio_i3dl2;
using namespace xaudio_i3dl2_test;

constexpr uint32_t kStackBelow = 0x5000;  // the model's frame and its stages' (not compared)
uint64_t g_frames = 0;
// Paths of the crossfading delays: [line][0 fade runs out, 1 copy, 2 linear mix, 3 masked mix].
uint64_t g_paths[4][4] = {};
// Frames whose late lines ran sample by sample in the guest's memory [0], or a frame at a time [1].
uint64_t g_late[2] = {};

void CountPaths(const Side& side) {
  ++g_late[xdk::i3dl2::LateLinesInBlocks(xdk::i3dl2::Guest{side.At(kState)})];
  for (uint32_t c = 0; c < 4; ++c) {
    const xdk::i3dl2::Guest st{side.At(kState + kCrossfades[c].at)};
    const uint32_t entries = kCrossfades[c].entries;
    const uint32_t tap_a = st.W(8), tap_b = st.W(12), pos = st.W(24);
    const uint32_t left = uint32_t(xdk::i3dl2::Fctidz(double(st.F(4) * 10000.0f))) >> 1;
    int path = 3;
    if (left < 256) {
      path = 0;
    } else if (entries == 16384 && pos + 256 < entries && pos - tap_b + 256 < entries && pos - tap_a + 256 < entries &&
               int32_t(pos - tap_b) >= 0 && int32_t(pos - tap_a) >= 0) {
      path = tap_a == tap_b ? 1 : 2;
    }
    ++g_paths[c][path];
  }
}

void RunModel(Side& side, uint32_t r1) {
  model::Ctx ctx;
  ctx.r1.u64 = r1;
  ctx.r3.u64 = kState;
  ctx.r4.u64 = kPointers;
  ctx.r5.u64 = kPointers + 0x40;
  model::sub_82CD6010(ctx, side.m);
  _mm_setcsr(ctx.fpscr.csr);
}

bool SameOutsideStack(const Side& a, const Side& b, uint32_t r1, const char* what) {
  for (uint32_t at = kWorkBegin; at < kWorkEnd; at += 4) {
    if (at >= r1 - kStackBelow && at < r1) continue;
    if (std::memcmp(a.At(at), b.At(at), 4) != 0) {
      if (xdk_test::g_failures < 3) {
        uint32_t x, y;
        std::memcpy(&x, a.At(at), 4);
        std::memcpy(&y, b.At(at), 4);
        std::printf("  %s: first difference at %08X (state +%X): %08X / %08X\n", what, at, at - kState,
                    std::byteswap(x), std::byteswap(y));
      }
      return false;
    }
  }
  return true;
}

// One frame on both sides, each entered with the host's control word `entry` and the stack at `r1`.
bool Frame(Side& native, Side& reference, uint32_t entry, uint32_t r1, bool use_fma) {
  xdk::XAudioI3dl2Plan plan;
  CHECK(xdk::XAudioI3dl2Planned(native.m, r1, kState, kPointers, kPointers + 0x40, plan));
  CountPaths(native);
  const std::vector<uint8_t> before(native.At(kWorkBegin), native.At(kWorkEnd));
  _mm_setcsr(entry);
  uint32_t csr = entry;
  xdk::XAudioI3dl2Reverb(native.m, r1, kState, plan, csr, use_fma);
  const uint32_t host_csr = _mm_getcsr();
  _mm_setcsr(entry);
  for (uint32_t at = kWorkBegin; at < kWorkEnd; ++at) {
    bool planned = false;
    for (const xdk::Range& w : plan.writes) planned = planned || (at >= w.at && at < w.at + w.size);
    if (!planned && *native.At(at) != before[at - kWorkBegin]) {
      if (xdk_test::g_failures < 3) std::printf("  written outside its plan: %08X\n", at);
      CHECK(false);
      break;
    }
  }
  RunModel(reference, r1);
  const uint32_t model_csr = _mm_getcsr();
  _mm_setcsr(entry);
  ++g_frames;
  bool same = csr == model_csr && host_csr == model_csr;
  if (!same && xdk_test::g_failures < 3) std::printf("  csr %08X (host %08X) / %08X\n", csr, host_csr, model_csr);
  return SameOutsideStack(native, reference, r1, "native / model") && same;
}

// The model's stack writes below its r1 are not compared; a later sequence at another r1 compares some of those
// words, so each sequence starts with the two sides' stacks alike.
void SameStacks(Side& native, const Side& reference) {
  std::memcpy(native.At(kStack - 0x8000), reference.At(kStack - 0x8000), 0x9000);
}

// The native's multiply-add as FrameFma compiles it (the FMA unit's instruction).
__attribute__((target("avx2,fma,movbe"), noinline)) float FmaUnit(float a, float b, float c) {
  return xdk::i3dl2::Fma(a, b, c);
}

void FillStack(Side& side, std::mt19937& rng, uint32_t r1) {
  for (uint32_t at = r1 - kStackBelow; at < r1; at += 4) Put32(side.m, at, rng());
}

}  // namespace

int main() {
  Side native, reference;
  std::mt19937 rng(0x13D2);
  uint32_t sequences = 0;
  const uint32_t plain = _mm_getcsr() & ~xdk::kXAudioI3dl2FlushMask;
  const bool fma_paths[] = {false, true};
  // The double-rounded multiply-add: a * b + c rounded to double, then to float (16777216); once, 16777218.
  {
    const float a = 24929.0f, b = 673.0f, c = std::ldexp(1.0f, -30);
    CHECK(xdk::i3dl2::Fma(a, b, c) == 16777216.0f);
    if (xdk::i3dl2::kHostRunsFrameFma) CHECK(FmaUnit(a, b, c) == 16777216.0f);
    CHECK(std::fmaf(a, b, c) == 16777218.0f);
  }
  // The model reads no stack it has not written: two runs on the same state over different stack bytes.
  {
    Side x, y;
    for (uint32_t s = 0; s < 3; ++s) {
      NewState(x, y, rng, s);
      for (int f = 0; f < 3; ++f) {
        NewInputs(x, y, rng);
        FillStack(x, rng, kStack);
        FillStack(y, rng, kStack);
        RunModel(x, kStack);
        RunModel(y, kStack);
        _mm_setcsr(plain);
        CHECK(SameOutsideStack(x, y, kStack, "model / model, other stack bytes"));
      }
    }
  }
  for (const bool use_fma : fma_paths) {
    if (use_fma && !xdk::i3dl2::kHostRunsFrameFma) continue;
    for (uint32_t mode = 0; mode < 3; ++mode) {
      for (int s = 0; s < 8; ++s) {
        NewState(native, reference, rng, mode, 1.0f, s % 2 == 1, true, s / 2 % 2 == 1);
        SameStacks(native, reference);
        ++sequences;
        const uint32_t r1 = kStack - 16 * (rng() % 8);
        for (int f = 0; f < 10; ++f) {
          NewInputs(native, reference, rng);
          const bool same = Frame(native, reference, plain, r1, use_fma);
          CHECK(same);
          if (!same) {
            std::printf("  fma %d, mode %u, sequence %d, frame %d: native and model differ\n", use_fma, mode, s, f);
            break;
          }
        }
      }
    }
    // Outputs laid over the inputs: the first two in place, then the fourth over the first input and the fifth over
    // the first output.
    for (int s = 0; s < 6; ++s) {
      NewState(native, reference, rng, s % 3, 1.0f, true, true, s % 2 == 1);
      SameStacks(native, reference);
      for (Side* side : {&native, &reference}) {
        if (s < 3) {
          Put32(side->m, kPointers + 0x40, kInputs);
          Put32(side->m, kPointers + 0x44, kInputs + 0x1000);
        } else {
          Put32(side->m, kPointers + 0x4C, kInputs);
          Put32(side->m, kPointers + 0x50, kOutputs);
        }
      }
      ++sequences;
      for (int f = 0; f < 3; ++f) {
        NewInputs(native, reference, rng);
        const bool same = Frame(native, reference, plain, kStack, use_fma);
        CHECK(same);
        if (!same) {
          std::printf("  fma %d, outputs over inputs, case %d, frame %d: native and model differ\n", use_fma, s, f);
          break;
        }
      }
    }
    // Positions anywhere a frame's writes stay in their lines: one frame each.
    for (int s = 0; s < 24; ++s) {
      NewState(native, reference, rng, s % 3, 1.0f, true, false, s % 2 == 1);
      SameStacks(native, reference);
      ++sequences;
      NewInputs(native, reference, rng);
      const bool same = Frame(native, reference, plain, kStack, use_fma);
      CHECK(same);
      if (!same) std::printf("  fma %d, positions anywhere, case %d: native and model differ\n", use_fma, s);
    }
    // Dying out: tiny delay lines and coefficients, a few frames of tiny samples then silence, entered with the
    // flush mode off and on.
    for (const uint32_t entry : {plain, plain | xdk::kXAudioI3dl2FlushMask}) {
      for (int s = 0; s < 3; ++s) {
        NewState(native, reference, rng, s % 3, 1e-36f, true, true, s % 2 == 1);
        SameStacks(native, reference);
        ++sequences;
        for (int f = 0; f < 8; ++f) {
          NewInputs(native, reference, rng, f < 3 ? 1e-37f : 0.0f);
          const bool same = Frame(native, reference, entry, kStack, use_fma);
          CHECK(same);
          if (!same) {
            std::printf("  fma %d, dying out, entry %08X, sequence %d, frame %d: differ\n", use_fma, entry, s, f);
            break;
          }
        }
      }
    }
  }
  _mm_setcsr(plain);
  std::printf("  late lines: sample by sample %llu frames, a frame at a time %llu\n", (unsigned long long)g_late[0],
              (unsigned long long)g_late[1]);
  CHECK(g_late[0] > 0 && g_late[1] > 0);
  for (uint32_t c = 0; c < 4; ++c) {
    std::printf("  crossfade +%05X: fade runs out %llu, copy %llu, linear %llu, masked %llu\n", kCrossfades[c].at,
                (unsigned long long)g_paths[c][0], (unsigned long long)g_paths[c][1],
                (unsigned long long)g_paths[c][2], (unsigned long long)g_paths[c][3]);
    CHECK(g_paths[c][0] > 0 && g_paths[c][3] > 0);
    if (kCrossfades[c].entries == 16384) CHECK(g_paths[c][1] > 0 && g_paths[c][2] > 0);
  }
  // Declined: memory that is not plain, buffers not 16-byte aligned or over the state or the title's stack frame, a
  // state under the stack frame, positions from which a frame would write past their lines.
  {
    xdk::XAudioI3dl2Plan plan;
    NewState(native, reference, rng, 0);
    CHECK(xdk::XAudioI3dl2Planned(native.m, kStack, kState, kPointers, kPointers + 0x40, plan));
    CHECK(plan.outputs[2] == kOutputs + 0x3000 && plan.writes[0].at == kState);
    CHECK(!xdk::XAudioI3dl2Planned(native.m, kStack, 0x7EFF0000, kPointers, kPointers + 0x40, plan));
    Put32(native.m, kPointers + 0x4C, kOutputs + 0x3004);
    CHECK(!xdk::XAudioI3dl2Planned(native.m, kStack, kState, kPointers, kPointers + 0x40, plan));
    Put32(native.m, kPointers + 0x4C, kState + 0x100);
    CHECK(!xdk::XAudioI3dl2Planned(native.m, kStack, kState, kPointers, kPointers + 0x40, plan));
    Put32(native.m, kPointers + 0x4C, kStack - 0x400);
    CHECK(!xdk::XAudioI3dl2Planned(native.m, kStack, kState, kPointers, kPointers + 0x40, plan));
    Put32(native.m, kPointers + 0x4C, kOutputs + 0x3000);
    CHECK(!xdk::XAudioI3dl2Planned(native.m, kState + 0x1000, kState, kPointers, kPointers + 0x40, plan));
    Put32(native.m, kState + 0x4B5C8, 1);
    CHECK(!xdk::XAudioI3dl2Planned(native.m, kStack, kState, kPointers, kPointers + 0x40, plan));
    Put32(native.m, kState + 0x4B5C8, 0);
    Put32(native.m, kState + 0x29F14, 4096);
    CHECK(!xdk::XAudioI3dl2Planned(native.m, kStack, kState, kPointers, kPointers + 0x40, plan));
  }
  std::printf("xdk_xaudio_i3dl2_tests: %llu frames compared with the model (state, outputs, caller's word) in %u "
              "sequences\n",
              (unsigned long long)g_frames, sequences);
  return xdk_test::Finish("xdk_xaudio_i3dl2_tests");
}
