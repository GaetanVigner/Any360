#ifndef LATE_FAR
#define LATE_FAR true
#endif
#include <chrono>
#include <cstdio>
#include <algorithm>
#include <vector>
#include "xdk_xaudio_i3dl2_state.h"
using namespace xaudio_i3dl2_test;
namespace i = any360::xdk::i3dl2;
using any360::xdk::Memory;

template <class F> __attribute__((target("avx2,fma,movbe"))) double Time(F&& f) {
  std::vector<double> ns;
  for (int k = 0; k < 3000; ++k) {
    auto a = std::chrono::steady_clock::now();
    f();
    ns.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count());
  }
  std::sort(ns.begin(), ns.end());
  return ns[ns.size() / 2];
}

__attribute__((target("avx2,fma,movbe"))) int Run() {
  Side side;
  std::mt19937 rng(5);
  NewState(side, side, rng, 0, 1.0f, true, true, LATE_FAR);
  NewInputs(side, side, rng);
  any360::xdk::XAudioI3dl2Plan plan;
  if (!any360::xdk::XAudioI3dl2Planned(side.m, kStack, kState, kPointers, kPointers + 0x40, plan)) return 1;
  const Memory& memory = side.m;
  const i::Guest s{memory.Host(kState)};
  static i::Channel a, b;
  static float input[260], e1[256], e2[256];
  for (int k = 0; k < 260; ++k) input[k] = i::Guest{memory.Host(plan.inputs[0])}.F(4 * k);
  std::printf("frame       %8.0f\n", Time([&] { i::FrameFma(memory, kStack, kState, plan); }));
  std::printf("load input  %8.0f\n", Time([&] { for (uint32_t k = 0; k < 260; ++k) input[k] = i::Guest{memory.Host(plan.inputs[0])}.F(4 * k); }));
  std::printf("crossfade   %8.0f\n", Time([&] { i::CrossfadeDelay<16384, true>(s + 0x68, input, a.delayed); }));
  std::printf("lowpass2    %8.0f\n", Time([&] { i::LowPass2(s + 0x200A8, a.delayed, a.low); }));
  std::printf("tap3 512    %8.0f\n", Time([&] { i::TapDelay3<512>(s + 0x200F0, a.low, a.early_a, a.early_b); }));
  std::printf("ap128       %8.0f\n", Time([&] { i::AllPass128(s + 0x2091C, a.early_a); }));
  std::printf("tap3 2048   %8.0f\n", Time([&] { i::TapDelay3<2048>(s + 0x20B34, a.early_a, a.mid_a, a.mid_b); }));
  std::printf("ap256       %8.0f\n", Time([&] { i::AllPass<256>(s + 0x22B60, a.mid_a, a.mid_a); }));
  std::printf("ap512       %8.0f\n", Time([&] { i::AllPass<512>(s + 0x22F78, a.mid_a, a.diffused); }));
  std::printf("tap2 1024   %8.0f\n", Time([&] { i::TapDelay2<1024>(s + 0x23790, a.diffused, a.late_a, a.late_b); }));
  std::printf("early mix   %8.0f\n", Time([&] { i::EarlyMix(s, a, b, e1, e2); }));
  std::printf("late %d     %8.0f\n", int(i::LateLinesInBlocks(s)), Time([&] { i::LateReverb<LATE_FAR>(s, e1, e2, a.mid_b, b.mid_b, a.late_a, b.late_a, a.late_b, b.late_b); }));
  std::printf("ap512 tail  %8.0f\n", Time([&] { i::AllPass<512>(s + 0x49130, a.late_a, a.late_a); }));
  std::printf("xfade 256   %8.0f\n", Time([&] { i::CrossfadeDelay<256, false>(s + 0x4B190, a.late_b, a.tail); }));
  std::printf("output mix  %8.0f\n", Time([&] { i::OutputMix(memory, s, plan.inputs[0], plan.inputs[1], plan.outputs, a.late_a, b.late_a, a.tail, b.tail); }));
  return 0;
}
int main() { return Run(); }
