// The stand-in guest DLL module of host_module_natives_tests: one binding of each kind, written as a title's module
// writes them (the executable's macros), on a D3D layout of the module's own. Built with module_forward.cpp and
// module_host.cpp by any360_bind_module_targets, as a title's modules are.
#include "host_module_natives.h"

#include <rex/chrono/clock.h>

#include <bit>
#include <cstring>

#include "any360/host/d3d_cases.h"
#include "any360/host/d3d_draw.h"
#include "any360/host/guest_fibers.h"
#include "any360/host/module_imports.h"

extern "C" void __imp__KeQueryPerformanceFrequency(PPCContext& __restrict ctx, uint8_t* base);

namespace {
uint64_t g_original_calls = 0;

const bool g_layout_set = [] {
  any360::xdk::D3dLayout layout;
  layout.variant = any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantBits;
  layout.blend_control = 11848, layout.blend_flags = 11852;
  layout.target_blend[0] = 10552, layout.target_blend[1] = 10584, layout.target_blend[2] = 10588;
  layout.target_blend[3] = 10592;
  layout.blend_extent = 11856;
  any360::host::rexglue::xdk::TakeD3dLayout(layout);
  return true;
}();
}  // namespace

// Each function's own code: counted, r3 left as it came.
#define OWN(address) \
  extern "C" void __imp__sub_##address(PPCContext& __restrict, uint8_t*) { ++g_original_calls; }
OWN(88000200) OWN(88000300) OWN(88000400) OWN(88000500) OWN(88000600) OWN(88000800) OWN(88000900)
OWN(88000A00) OWN(88000B00) OWN(88000C00) OWN(88000D00) OWN(88000E00) OWN(88000F00) OWN(88001000)
OWN(88001100) OWN(88001400)
// memset's: the fill, but 0xAA for 0xAB (a difference for the verify mode to find).
extern "C" void __imp__sub_88000100(PPCContext& __restrict ctx, uint8_t* base) {
  ++g_original_calls;
  const uint8_t fill = ctx.r4.u8 == 0xAB ? 0xAA : ctx.r4.u8;
  for (uint32_t i = 0; i < ctx.r5.u32; ++i) base[ctx.r3.u32 + i] = fill;
}
extern "C" void __imp__sub_88000700(PPCContext& __restrict ctx, uint8_t*) {
  ++g_original_calls;
  ctx.r3.u64 = 1;
}
namespace {
void OldLayout() {
  any360::xdk::D3dLayout layout = any360::host::rexglue::xdk::g_d3d_layout;
  layout.variant = 0;
  any360::host::rexglue::xdk::TakeD3dLayout(layout);
}
}  // namespace

// CrtMemset at 88000100 and D3dState<BlendEnable> at 88000400: host_module_natives_bench.cpp.
extern "C" void sub_88000100(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_88000400(PPCContext& __restrict ctx, uint8_t* base);
ANY360_MODULE_XDK_BIND(88000200, CrtCopyForward)
ANY360_XDK_BIND_WITH(88000300, XMemCpy, kTestByteStep)
ANY360_D3D_BIND(88000500, ResourceAddRefOrOriginal)
ANY360_XDK_BIND_XAUDIO_XMA_SUBMIT(88000600, kSpills)
ANY360_XDK_BIND(88000700, D3dGpuWaitStep)
ANY360_XDK_BIND(88000800, XapiSetLastError)
ANY360_XDK_BIND_ZLIB_INFLATE_FAST_123(88001400, 0x40000100, 0x40000200, 0x40000300)
// Bound for the link: XAudio's other forms, the fibers', a draw and the resolve (most of module_host.inc).
ANY360_XDK_BIND_XAUDIO_MIX(88000900, 0x40000100, 0x40000200, kSplit)
ANY360_XDK_BIND_XAUDIO_I3DL2(88000A00, kB, kSplit)
ANY360_XDK_BIND_XAUDIO_I3DL2_PROCESS(88000B00, 0x40000100, 88000A00)
ANY360_XDK_BIND_XAUDIO_MIX_RAMP(88000C00, kB, kSplit)
ANY360_D3D_BIND(88000D00, DrawIndexedOrOriginal)
ANY360_D3D_BIND(88000E00, ResolveOrOriginal)
ANY360_XDK_BIND(88000F00, XapiDeleteFiber)
ANY360_XDK_BIND(88001000, XapiSwitchToFiber)

// An I3DL2 process at 88001200 and its reverb's frame at 88001300, both bound here; the process's verify with
// stand-in kernel imports (the IRQL at the processor region's +0x18, the spinlock word holding its owner's region).
namespace {
uint64_t g_reverb_runs = 0;
bool g_process_wrong = false;
uint32_t Load32(uint8_t* base, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, base + at, 4);
  return std::byteswap(v);
}
void Store32(uint8_t* base, uint32_t at, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(base + at, &v, 4);
}
void Raise(PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = base[ctx.r13.u32 + 0x18];
  base[ctx.r13.u32 + 0x18] = 2;
}
void Acquire(PPCContext& ctx, uint8_t* base) { Store32(base, ctx.r3.u32, ctx.r13.u32); }
void Release(PPCContext& ctx, uint8_t* base) { Store32(base, ctx.r3.u32, 0); }
void Lower(PPCContext& ctx, uint8_t* base) { base[ctx.r13.u32 + 0x18] = uint8_t(ctx.r3.u32); }
constexpr any360::host::rexglue::xdk::XAudioMixImports kProcessImports{&Raise, &Acquire, &Release, &Lower};
}  // namespace

// The frame's own code: its state moved on, a result in r3.
extern "C" void __imp__sub_88001300(PPCContext& __restrict ctx, uint8_t* base) {
  ++g_reverb_runs;
  Store32(base, ctx.r3.u32 + 0x20, Load32(base, ctx.r3.u32 + 0x20) + 1);
  ctx.r3.u64 = kTestReverbResult;
}
ANY360_XDK_BIND_XAUDIO_I3DL2(88001300, kA, kSplit)
// The process's own code: the lock, the pending bytes cleared, the frame on the state with 256 samples.
extern "C" void __imp__sub_88001200(PPCContext& __restrict ctx, uint8_t* base) {
  const uint32_t effect = ctx.r3.u32, r1 = ctx.r1.u32;
  any360::xdk::Memory m;
  m.base = base;
  any360::host::rexglue::xdk::XAudioMixKernel kernel{&ctx, base, &kProcessImports};
  any360::xdk::XAudioMixLock(m, kTestLock, ctx.r13.u32, kernel);
  base[effect + 188] = 0, base[effect + 189] = 0, base[effect + 190] = 0;
  any360::xdk::XAudioMixUnlock(m, kTestLock, ctx.r13.u32, kernel);
  ctx.r1.u64 = r1 - any360::xdk::kXAudioI3dl2ProcessFrame;
  ctx.r3.u64 = effect + Load32(base, Load32(base, effect) + 4) + (g_process_wrong ? 16 : 0);
  ctx.r6.u64 = any360::xdk::kXAudioI3dl2ProcessSamples;
  sub_88001300(ctx, base);
  ctx.r1.u64 = r1;
}
extern "C" void sub_88001200(PPCContext& __restrict ctx, uint8_t* base) {
  any360::host::rexglue::xdk::RunI3dl2ProcessWithImportsSlow(ctx, base, &__imp__sub_88001200, kTestLock, &sub_88001300,
                                                             kProcessImports);
}

// The file tools/d3d_textures.py writes for a module: the native and its self-test case.
static const ::any360::host::rexglue::xdk::D3dTextureBuild kD3dTextureBuild = {
    &sub_88000100, &sub_88000100, nullptr, nullptr, &sub_88000100, 0x88001100u, 224u, 0x40000300u, 0u, 0u, 0u, 0u, 0u,
    {0u, 0u}, {0u, 0u}, 0x24800000u, 0xB1800000u, 0u};
ANY360_XDK_BIND_WITH(88001100, D3dCreateTexture, &kD3dTextureBuild)
ANY360_D3D_TEXTURE_CASE(create_texture, "D3D CreateTexture", __imp__sub_88001100, kD3dTextureBuild);

extern "C" ANY360_MODULE_IMPORTS_EXPORT const ModuleNativesTest* test_module_natives() {
  static const ModuleNativesTest test = {
      &sub_88000100, &sub_88000200, &sub_88000300, &sub_88000400, &sub_88000500, &sub_88000600, &sub_88000700,
      &sub_88000800, &sub_88000F00, &g_original_calls, &any360::host::rexglue::xdk::g_d3d_layout,
      &any360::host::rexglue::xdk::g_mode, [] { return uint32_t(any360::host::rexglue::xdk::g_mode); },
      &sub_88001200, &g_reverb_runs, &g_process_wrong, &OldLayout,
      [] { return rex::chrono::Clock::QueryGuestTickCount(); }, [] {
        PPCContext ctx{};
        __imp__KeQueryPerformanceFrequency(ctx, nullptr);
        return ctx.r3.u32;
      }, &sub_88001400};
  return &test;
}
