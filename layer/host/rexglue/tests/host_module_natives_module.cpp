// The stand-in guest DLL module of host_module_natives_tests: one binding of each kind, written as a title's module
// writes them (the executable's macros), on a D3D layout of the module's own. Built with module_forward.cpp and
// module_host.cpp by any360_bind_module_targets, as a title's modules are.
#include "host_module_natives.h"

#include "any360/host/d3d_cases.h"
#include "any360/host/d3d_draw.h"
#include "any360/host/guest_fibers.h"
#include "any360/host/module_imports.h"

namespace {
uint64_t g_original_calls = 0;

const bool g_layout_set = [] {
  any360::xdk::D3dLayout layout;
  layout.blend_control = 11848, layout.blend_flags = 11852;
  layout.target_blend[0] = 10552, layout.target_blend[1] = 10584, layout.target_blend[2] = 10588;
  layout.target_blend[3] = 10592;
  layout.blend_extent = 11856;
  any360::host::rexglue::xdk::SetD3dLayout(layout);
  return true;
}();
}  // namespace

// Each function's own code: counted, r3 left as it came.
#define OWN(address) \
  extern "C" void __imp__sub_##address(PPCContext& __restrict, uint8_t*) { ++g_original_calls; }
OWN(88000200) OWN(88000300) OWN(88000400) OWN(88000500) OWN(88000600) OWN(88000800) OWN(88000900)
OWN(88000A00) OWN(88000B00) OWN(88000C00) OWN(88000D00) OWN(88000E00) OWN(88000F00) OWN(88001000)
OWN(88001100)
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

// CrtMemset at 88000100 and D3dState<BlendEnable> at 88000400: host_module_natives_bench.cpp.
extern "C" void sub_88000100(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_88000400(PPCContext& __restrict ctx, uint8_t* base);
ANY360_MODULE_XDK_BIND(88000200, CrtCopyForward)
ANY360_XDK_BIND_WITH(88000300, XMemCpy, kTestByteStep)
ANY360_D3D_BIND(88000500, ResourceAddRefOrOriginal)
ANY360_XDK_BIND_XAUDIO_XMA_SUBMIT(88000600, kSpills)
ANY360_XDK_BIND(88000700, D3dGpuWaitStep)
ANY360_XDK_BIND(88000800, XapiSetLastError)
// Bound for the link: XAudio's other forms, the fibers', a draw and the resolve (most of module_host.inc).
ANY360_XDK_BIND_XAUDIO_MIX(88000900, 0x40000100, 0x40000200, kSplit)
ANY360_XDK_BIND_XAUDIO_I3DL2(88000A00, kB, kSplit)
ANY360_XDK_BIND_XAUDIO_I3DL2_PROCESS(88000B00, 0x40000100, 88000A00)
ANY360_XDK_BIND_XAUDIO_MIX_RAMP(88000C00, kB, kSplit)
ANY360_D3D_BIND(88000D00, DrawIndexedOrOriginal)
ANY360_D3D_BIND(88000E00, ResolveOrOriginal)
ANY360_XDK_BIND(88000F00, XapiDeleteFiber)
ANY360_XDK_BIND(88001000, XapiSwitchToFiber)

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
      &any360::host::rexglue::xdk::g_mode, [] { return uint32_t(any360::host::rexglue::xdk::g_mode); }};
  return &test;
}
