// Where a frame of XAudio's I3DL2 reverb (any360/xdk/xaudio_i3dl2.h, build A, the vmaddfp split) spends its time:
// the frame's stages run as XAudioI3dl2Reverb runs them, on the state of xdk_xaudio_i3dl2_bench, with the time stamp
// counter read between stages; per stage the median over the frames of a run, in nanoseconds (the counter's rate
// measured against the steady clock), and the frame's total. At most 2000 frames a run and 60 s in all.
// Run: xdk_xaudio_i3dl2_stages_bench [runs]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include <x86intrin.h>

#include "xdk_xaudio_i3dl2_state.h"

#include "any360/xdk/xaudio_i3dl2.h"

namespace {

namespace xdk = any360::xdk;
namespace i3 = any360::xdk::i3dl2;
using namespace xaudio_i3dl2_test;

constexpr int kStages = 16;
constexpr const char* kNames[kStages] = {
    "inputs and crossfades a, b", "low-passes a+b", "taps 512 a",      "all-pass 128 a", "taps 2048 a",
    "all-pass 256+512 a",         "taps 1024 a",    "channel b rest",  "early mix",      "late reverb",
    "tail all-passes",            "tail crossfades", "output mix",     "flush switch",   "(unused)",
    "frame"};

template <i3::Form kForm>
__attribute__((target("avx2,fma,movbe"), noinline)) void Frame(const xdk::Memory& memory, uint32_t r1, uint32_t r3,
                                                               const xdk::XAudioI3dl2Plan& plan, uint64_t* t) {
  const i3::Guest s{memory.Host(r3)};
  i3::Channel a, b;
  float input[260], e1[256], e2[256];
  int n = 0;
  const auto mark = [&] { t[n++] = __rdtsc(); };
  const auto load_input = [&](uint32_t at) {
    for (uint32_t i = 0; i < 260; ++i) input[i] = i3::Guest{memory.Host(at)}.F(4 * i);
  };
  mark();
  load_input(plan.inputs[0]);
  i3::CrossfadeDelay<16384, true, kForm.delay>(s + 0x68, input, a.delayed);
  load_input(plan.inputs[1]);
  i3::CrossfadeDelay<16384, true, kForm.delay>(s + 0x10088, input, b.delayed);
  mark();
  i3::LowPass2Pair<kForm.low_pass_by_8>(s + 0x200A8, a.delayed, a.low, s + 0x200C8, b.delayed, b.low);
  mark();
  i3::TapDelay3<512, kForm.tap_a_first>(s + 0x200F0, a.low, a.early_a, a.early_b);
  mark();
  i3::AllPass128(s + 0x2091C, a.early_a);
  mark();
  i3::TapDelay3<2048, kForm.tap_a_first>(s + 0x20B34, a.early_a, a.mid_a, a.mid_b);
  mark();
  i3::AllPass<256>(s + 0x22B60, a.mid_a, a.mid_a);
  i3::AllPass<512>(s + 0x22F78, a.mid_a, a.diffused);
  mark();
  i3::TapDelay2<1024>(s + 0x23790, a.diffused, a.late_a, a.late_b);
  mark();
  i3::TapDelay3<512, kForm.tap_a_first>(s + 0x247B8, b.low, b.early_a, b.early_b);
  i3::AllPass128(s + 0x24FE4, b.early_a);
  i3::TapDelay3<2048, kForm.tap_a_first>(s + 0x251FC, b.early_a, b.mid_a, b.mid_b);
  i3::AllPass<256>(s + 0x27228, b.mid_a, b.mid_a);
  i3::AllPass<512>(s + 0x27640, b.mid_a, b.diffused);
  i3::TapDelay2<1024>(s + 0x27E58, b.diffused, b.late_a, b.late_b);
  mark();
  i3::EarlyMix(s, a, b, e1, e2);
  mark();
  if (i3::LateLinesInBlocks(s)) {
    i3::LateReverbBlocks<kForm>(s, e1, e2, a.mid_b, b.mid_b, a.late_a, b.late_a, a.late_b, b.late_b);
  } else {
    i3::LateReverb<false, kForm>(s, e1, e2, a.mid_b, b.mid_b, a.late_a, b.late_a, a.late_b, b.late_b);
  }
  mark();
  i3::AllPass<512>(s + 0x49130, a.late_a, a.late_a);
  i3::AllPass<512>(s + 0x49948, a.late_a, a.late_a);
  i3::AllPass<512>(s + 0x4A160, b.late_a, b.late_a);
  i3::AllPass<512>(s + 0x4A978, b.late_a, b.late_a);
  mark();
  i3::CrossfadeDelay<256, false, kForm.tail>(s + 0x4B190, a.late_b, a.tail);
  i3::CrossfadeDelay<256, false, kForm.tail>(s + 0x4B5B0, b.late_b, b.tail);
  mark();
  _mm_setcsr(_mm_getcsr() | xdk::kXAudioI3dl2FlushMask);
  i3::OutputMix<false>(memory, s, plan.inputs[0], plan.inputs[1], plan.outputs, a.late_a, b.late_a, a.tail, b.tail);
  mark();
  _mm_setcsr(_mm_getcsr() & ~xdk::kXAudioI3dl2FlushMask);
  mark();
  mark();
  i3::Guest{memory.Host(r1 + 20)}.SetW(0, r3);
}

double TicksPerNs() {
  const auto t0 = std::chrono::steady_clock::now();
  const uint64_t c0 = __rdtsc();
  while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(200)) {
  }
  const uint64_t c1 = __rdtsc();
  return double(c1 - c0) / std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

int main(int argc, char** argv) {
  const int runs = std::clamp(argc > 1 ? std::atoi(argv[1]) : 3, 1, 20);
  constexpr int kFrames = 2000;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
  Side side;
  std::mt19937 rng(5);
  NewState(side, side, rng, 0, 1.0f, true, true, true);
  NewInputs(side, side, rng);
  const std::vector<uint8_t> start(side.At(kState), side.At(kState) + xdk::kXAudioI3dl2StateSize);
  xdk::XAudioI3dl2Plan plan;
  if (!xdk::XAudioI3dl2Planned(side.m, kStack, kState, kPointers, kPointers + 0x40, plan)) {
    std::printf("xdk_xaudio_i3dl2_stages_bench: the plan declined the bench's state\n");
    return 1;
  }
  const double per_ns = TicksPerNs();
  const uint32_t plain = _mm_getcsr() & ~xdk::kXAudioI3dl2FlushMask;
  std::printf("ns a frame, the median over %d frames (build A, vmaddfp split, late lines in blocks %d)\n", kFrames,
              int(i3::LateLinesInBlocks(i3::Guest{side.At(kState)})));
  for (int r = 0; r < runs && std::chrono::steady_clock::now() < deadline; ++r) {
    std::memcpy(side.At(kState), start.data(), start.size());
    std::vector<std::vector<double>> ns(kStages, std::vector<double>(kFrames));
    for (int f = 0; f < kFrames; ++f) {
      uint64_t t[kStages + 1];
      _mm_setcsr(plain);
      Frame<i3::kFormA>(side.m, kStack, kState, plan, t);
      for (int k = 0; k + 1 < kStages; ++k) ns[k][f] = double(t[k + 1] - t[k]) / per_ns;
      ns[kStages - 1][f] = double(t[kStages - 1] - t[0]) / per_ns;
    }
    std::printf("run %d:\n", r + 1);
    for (int k = 0; k < kStages; ++k) {
      std::sort(ns[k].begin(), ns[k].end());
      std::printf("  %-28s %9.1f\n", kNames[k], ns[k][kFrames / 2]);
    }
  }
  _mm_setcsr(plain);
  return 0;
}
