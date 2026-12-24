// End to end, one build a binary: XAudio's I3DL2 reverb as a title's own code does it (its frame function and its
// stages, its recompiled statements made into a model by tools/ppc_model.py at build time, run through the PowerPC
// ABI on the title's image: its constants where the title has them) against the native
// (any360/xdk/xaudio_i3dl2.h) with the title's build and vmaddfp (XDK_I3DL2_BUILD, XDK_I3DL2_MADD, as
// tools/xaudio_bindings.py finds them), on the states of xdk_xaudio_i3dl2_tests: sequences of frames in the three input
// modes, with and without the host's FMA unit (the split vmaddfp), both late-line ways, positions anywhere, reverbs
// dying out in silence entered with the flush mode off and on; every byte of the state, the four outputs and the
// caller's word compared (the model's stack below r1 left out), and the control word. The frames where build A's
// native (kA, split: the one before builds were told apart) differs are counted too.
//
//   xdk_xaudio_i3dl2_builds_tests_<title> <the title's image.bin> [bench [runs]]
// With `bench`: a frame timed on the native and on the title's code (xdk_xaudio_builds_bench.h) on a state made as
// xdk_xaudio_i3dl2_bench makes it, at most 1000 frames a run and 60 s in all.
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "any360/xdk/xaudio_i3dl2.h"
#include "xdk_test.h"
#include "xdk_xaudio_builds_bench.h"
#include "xdk_xaudio_i3dl2_state.h"

#include XDK_I3DL2_HEADER
#include "vmaddfp_form.h"  // XDK_I3DL2_MADD, read from the title's generated code

namespace {

namespace xdk = any360::xdk;
using namespace xaudio_i3dl2_test;

constexpr uint32_t kImageBase = 0x82000000u;
constexpr uint32_t kStackBelow = 0x5000;
constexpr xdk::XAudioI3dl2Build kBuild = xdk::XAudioI3dl2Build::XDK_I3DL2_BUILD;
constexpr xdk::VectorMultiplyAdd kMadd = xdk::VectorMultiplyAdd::XDK_I3DL2_MADD;

std::vector<uint8_t> g_image;
uint64_t g_frames = 0, g_before_differs = 0;
uint64_t g_late[2] = {};

struct TitleSide : Side {
  TitleSide() {
    guest.Commit(kImageBase, uint32_t(g_image.size()));
    std::memcpy(At(kImageBase), g_image.data(), g_image.size());
  }
};

void RunModel(Side& side, uint32_t r1) {
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = r1;
  ctx.r3.u64 = kState;
  ctx.r4.u64 = kPointers;
  ctx.r5.u64 = kPointers + 0x40;
  XDK_I3DL2_FUNCTION(ctx, side.m);
  _mm_setcsr(ctx.fpscr.csr);
}

bool SameOutsideStack(const Side& a, const Side& b, uint32_t r1, const char* what, bool show) {
  for (uint32_t at = kWorkBegin; at < kWorkEnd; at += 4) {
    if (at >= r1 - kStackBelow && at < r1) continue;
    if (std::memcmp(a.At(at), b.At(at), 4) != 0) {
      if (show && xdk_test::g_failures < 3) {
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

// One frame on the three sides (the native for the build, build A's native, the title's model), each entered with
// `entry` and the stack at `r1`; false when the build's native differs from the model. Build A's side is made the
// model's again after the frame.
bool Frame(Side& native, Side& before, Side& reference, uint32_t entry, uint32_t r1, bool use_fma) {
  xdk::XAudioI3dl2Plan plan, plan_a;
  CHECK(xdk::XAudioI3dl2Planned(native.m, r1, kState, kPointers, kPointers + 0x40, plan, kBuild, kMadd));
  CHECK(xdk::XAudioI3dl2Planned(before.m, r1, kState, kPointers, kPointers + 0x40, plan_a));
  ++g_late[xdk::i3dl2::LateLinesInBlocks(xdk::i3dl2::Guest{native.At(kState)})];
  _mm_setcsr(entry);
  uint32_t csr = entry;
  xdk::XAudioI3dl2Reverb(native.m, r1, kState, plan, csr, use_fma);
  const uint32_t host_csr = _mm_getcsr();
  _mm_setcsr(entry);
  uint32_t csr_a = entry;
  xdk::XAudioI3dl2Reverb(before.m, r1, kState, plan_a, csr_a, use_fma);
  _mm_setcsr(entry);
  RunModel(reference, r1);
  const uint32_t model_csr = _mm_getcsr();
  _mm_setcsr(entry);
  ++g_frames;
  if (!SameOutsideStack(before, reference, r1, "build A", false)) {
    ++g_before_differs;
    std::memcpy(before.At(kWorkBegin), reference.At(kWorkBegin), kWorkEnd - kWorkBegin);
  }
  const bool same = csr == model_csr && host_csr == model_csr;
  if (!same && xdk_test::g_failures < 3) std::printf("  csr %08X (host %08X) / %08X\n", csr, host_csr, model_csr);
  return SameOutsideStack(native, reference, r1, "native / model", true) && same;
}

void SameStacks(Side& native, Side& before, const Side& reference) {
  std::memcpy(native.At(kStack - 0x8000), reference.At(kStack - 0x8000), 0x9000);
  std::memcpy(before.At(kStack - 0x8000), reference.At(kStack - 0x8000), 0x9000);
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
    std::printf("xdk_xaudio_i3dl2_builds_tests (%s): this host has no AVX2, FMA and MOVBE: the native declines\n",
                XDK_I3DL2_TITLE);
    return 0;
  }
  TitleSide native, before, reference;
  if (argc > 2 && std::string(argv[2]) == "bench") {
    std::mt19937 rng(5);
    NewState(native, reference, rng, 0, 1.0f, true, true, true);
    NewInputs(native, reference, rng);
    const std::vector<uint8_t> start(native.At(kState), native.At(kState) + xdk::kXAudioI3dl2StateSize);
    const uint32_t plain = _mm_getcsr() & ~xdk::kXAudioI3dl2FlushMask;
    xdk::XAudioI3dl2Plan plan;
    if (!xdk::XAudioI3dl2Planned(native.m, kStack, kState, kPointers, kPointers + 0x40, plan, kBuild, kMadd)) return 1;
    const auto reset = [&](int) {
      std::memcpy(native.At(kState), start.data(), start.size());
      std::memcpy(reference.At(kState), start.data(), start.size());
      _mm_setcsr(plain);
    };
    const int runs = argc > 3 ? std::atoi(argv[3]) : 5;
    const int result = xaudio_builds_bench::Bench(
        "XAudio I3DL2 reverb", XDK_I3DL2_TITLE, runs, 1000, reset,
        [&](int) {
          uint32_t csr = plain;
          xdk::XAudioI3dl2Reverb(native.m, kStack, kState, plan, csr);
        },
        [&](int) { RunModel(reference, kStack); });
    _mm_setcsr(plain);
    return result;
  }
  std::mt19937 rng(0x13D2);
  const uint32_t plain = _mm_getcsr() & ~xdk::kXAudioI3dl2FlushMask;
  for (const bool use_fma : {false, true}) {
    if (use_fma && !xdk::i3dl2::kHostRunsFrameFma) continue;
    if (!use_fma && kMadd == xdk::VectorMultiplyAdd::kFused) continue;
    const auto sequence = [&](uint32_t mode, float scale, bool flags, bool whole, bool late_far, int frames,
                              uint32_t entry, float input_scale, const char* what) {
      NewState(native, reference, rng, mode, scale, flags, whole, late_far);
      std::memcpy(before.At(kWorkBegin), reference.At(kWorkBegin), kWorkEnd - kWorkBegin);
      SameStacks(native, before, reference);
      const uint32_t r1 = kStack - 16 * (rng() % 8);
      for (int f = 0; f < frames; ++f) {
        NewInputs(native, reference, rng, f < 3 || input_scale >= 1.0f ? input_scale : 0.0f);
        std::memcpy(before.At(kInputs), native.At(kInputs), 0x2000);
        const bool same = Frame(native, before, reference, entry, r1, use_fma);
        CHECK(same);
        if (!same) {
          std::printf("  fma %d, %s, mode %u, frame %d: native and model differ\n", use_fma, what, mode, f);
          return;
        }
      }
    };
    for (uint32_t mode = 0; mode < 3; ++mode) {
      for (int s = 0; s < 8; ++s) sequence(mode, 1.0f, s % 2 == 1, true, s / 2 % 2 == 1, 8, plain, 1.0f, "sequence");
    }
    for (int s = 0; s < 24; ++s) sequence(s % 3, 1.0f, true, false, s % 2 == 1, 1, plain, 1.0f, "positions anywhere");
    for (const uint32_t entry : {plain, plain | xdk::kXAudioI3dl2FlushMask}) {
      for (int s = 0; s < 3; ++s) sequence(s % 3, 1e-36f, true, true, s % 2 == 1, 6, entry, 1e-37f, "dying out");
    }
  }
  _mm_setcsr(plain);
  std::printf("  %s (build %d, vmaddfp %s): %llu frames against the title's code; build A's native differs in %llu; "
              "late lines sample by sample %llu, a frame at a time %llu\n",
              XDK_I3DL2_TITLE, int(kBuild), kMadd == xdk::VectorMultiplyAdd::kFused ? "fused" : "split",
              (unsigned long long)g_frames, (unsigned long long)g_before_differs, (unsigned long long)g_late[0],
              (unsigned long long)g_late[1]);
  CHECK(g_frames > 100 && g_late[0] > 0 && g_late[1] > 0);
  return xdk_test::Finish("xdk_xaudio_i3dl2_builds_tests_" XDK_I3DL2_TITLE);
}
