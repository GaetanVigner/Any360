// Cross-build check (scratch): the C++ reverb against each title's recompiled reverb, with the title's image at 0x82000000.
#include <cstdio>
#include <fstream>
#include <functional>
#include "xdk_xaudio_i3dl2_state.h"
#include "refs/svr2009.h"
#include "refs/mirrorsedge.h"
#include "refs/gta4.h"
#include "refs/burnoutparadise.h"
#include "refs/crackdown.h"
#include "refs/simpsons.h"
#include "refs/tdu.h"
#include "refs/forza2.h"
#include "refs/sonic06.h"
#include "refs/burnoutupdate.h"
#include "any360/xdk/xaudio_i3dl2_reference.h"

using namespace xaudio_i3dl2_test;
namespace xdk = any360::xdk;
static void LoadImage(Side& s, const char* path, uint32_t at = 0x82000000) {
  std::ifstream f(path, std::ios::binary);
  std::vector<char> data((std::istreambuf_iterator<char>(f)), {});
  s.guest.Commit(at, uint32_t(data.size()));
  std::memcpy(s.At(at), data.data(), data.size());
}
static void Run(const char* title, const char* image, std::function<void(Side&, uint32_t)> model, uint32_t at = 0x82000000) {
  Side native, ref;
  LoadImage(native, image, at); LoadImage(ref, image, at);
  std::mt19937 rng(77);
  const uint32_t plain = _mm_getcsr() & ~xdk::kXAudioI3dl2FlushMask;
  int frames = 0, differ = 0;
  for (uint32_t mode = 0; mode < 3; ++mode) for (int s = 0; s < 6; ++s) {
    NewState(native, ref, rng, mode, 1.0f, s % 2);
    for (int f = 0; f < 6; ++f) {
      NewInputs(native, ref, rng);
      xdk::XAudioI3dl2Plan plan;
      if (!xdk::XAudioI3dl2Planned(native.m, kStack, kState, kPointers, kPointers + 0x40, plan)) { std::printf("declined\n"); return; }
      _mm_setcsr(plain); uint32_t csr = plain;
      xdk::XAudioI3dl2Reverb(native.m, kStack, kState, plan, csr);
      _mm_setcsr(plain);
      model(ref, kStack);
      _mm_setcsr(plain);
      ++frames;
      uint32_t first = 0;
      for (uint32_t at = kWorkBegin; at < kWorkEnd; at += 4) {
        if (at >= kStack - 0x5000 && at < kStack) continue;
        if (std::memcmp(native.At(at), ref.At(at), 4)) { first = at; break; }
      }
      if (first) { ++differ; if (differ <= 2) std::printf("  %s: frame differs first at state +%X\n", title, first - kState);
        std::memcpy(native.At(kWorkBegin), ref.At(kWorkBegin), kWorkEnd - kWorkBegin); }
    }
  }
  std::printf("%s: %d frames, %d different\n", title, frames, differ);
}
int main() {
  Run("burnoutupdate", "F:/BurnoutParadise/BurnoutParadiseRewrite/out/image/burnoutupdate_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_burnoutupdate; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_886A4538(c, s.m); _mm_setcsr(c.fpscr.csr); }, 0x88000000);
  Run("svr2009", "F:/WWE SmackDown vs. Raw 2009/SvR2009Rewrite/out/image/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_svr2009; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_8275DD78(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("mirrorsedge", "F:/Mirrorsedge/MirrorsEdgeRewrite/out/image/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_mirrorsedge; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_82826620(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("gta4", "F:/GTA4/GTA4Rewrite/out/image/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_gta4; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_8216EC60(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("burnoutparadise", "F:/BurnoutParadise/BurnoutParadiseRewrite/out/image/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_burnoutparadise; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_825D6298(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("crackdown", "F:/Crackdown/re/image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_crackdown; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_82A4DCF0(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("simpsons", "F:/The simpsons/re/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_simpsons; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_82C50660(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("tdu", "F:/TDU/TDURewrite/out/image/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_tdu; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_826B2260(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("forza2", "F:/Forza2/Forza2Rewrite/out/image/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_forza2; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_823EFE68(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("sonic06", "F:/Sonic/SonicTheHedgehogRewrite/out/image/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2_sonic06; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_82562E70(c, s.m); _mm_setcsr(c.fpscr.csr); });
  Run("fable2", "F:/Fable2/Fable2Rewrite/out/image/default_image.bin", [](Side& s, uint32_t r1) { namespace m = xdk::reference::xaudio_i3dl2; m::Ctx c; c.r1.u64 = r1; c.r3.u64 = kState; c.r4.u64 = kPointers; c.r5.u64 = kPointers + 0x40; m::sub_82CD6010(c, s.m); _mm_setcsr(c.fpscr.csr); });
  return 0;
}
