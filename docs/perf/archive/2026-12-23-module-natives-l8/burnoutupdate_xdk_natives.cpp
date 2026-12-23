#include "any360/host/d3d_draw.h"
#include "any360/host/module_imports.h"
#include "d3d_layout.h"

#define KIND(name) D3dState<::any360::host::rexglue::xdk::d3d_state::name>
#define FIELD(name) D3dState<::any360::host::rexglue::xdk::d3d_state::Field<::any360::xdk::d3d_fields::name>>
#define GUEST(address) extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base);
GUEST(8868FBC8) GUEST(8868DE48) GUEST(88690360) GUEST(88690510) GUEST(88690390) GUEST(88688FE8) GUEST(88686058)

[[maybe_unused]] static const bool kModuleD3d = [] {
  namespace xdk = ::any360::host::rexglue::xdk;
  xdk::SetD3dLayout(burnoutparadise_d3d::kLayout);
  auto& rt = ::any360::host::rexglue::d3d_draw::g_runtime;
  rt.make_room = &sub_8868FBC8;
  rt.destroy_resource = &sub_8868DE48;
  rt.wait_begin = &sub_88690360, rt.wait_step = &sub_88690510, rt.wait_end = &sub_88690390;
  xdk::d3d_state::g_surface_viewport = &sub_88688FE8;
  xdk::d3d_state::g_scissor_packets = &sub_88686058;
  xdk::d3d_state::g_make_room = &sub_8868FBC8;
  return true;
}();

ANY360_XDK_BIND_XAUDIO_XMA_SUBMIT(886B0530, kNone)

ANY360_XDK_BIND(888679D0, CrtAddExp)
ANY360_XDK_BIND(888679B8, CrtGetExp)
ANY360_XDK_BIND(88867990, CrtSetExp)
ANY360_XDK_BIND(88867A08, CrtSptype)
ANY360_XDK_BIND(8885D380, CrtCeilNative)
ANY360_XDK_BIND(8885DA40, CrtFloorNative)
ANY360_XDK_BIND(88870BC0, CrtMbtowc)
ANY360_XDK_BIND(8885DA80, CrtStrncat)
ANY360_XDK_BIND(8885CF38, CrtStrncpy)
ANY360_XDK_BIND(88864CB0, CrtStrrchr)
ANY360_XDK_BIND(88861208, CrtWcslen)
ANY360_XDK_BIND(8867B3B0, XapiGetLastError)
ANY360_XDK_BIND(8867B360, XapiSetLastError)

ANY360_XDK_BIND_WITH(88697540, D3dDirtyWords, burnoutparadise_d3d::kLayout.command_cursor)
ANY360_XDK_BIND(88686930, KIND(GetBlendFactor))
ANY360_XDK_BIND(8868D830, KIND(SetIndices))
ANY360_XDK_BIND(886863D0, KIND(BlendEnable))
ANY360_XDK_BIND(88686890, KIND(BlendFactor))
ANY360_XDK_BIND(886879C0, FIELD(kPrimitiveResetIndex))
ANY360_XDK_BIND(88686760, KIND(SeparateAlphaBlend))
ANY360_XDK_BIND(886875A0, KIND(ViewportEnable))
ANY360_XDK_BIND(88688F48, KIND(Viewport))
ANY360_XDK_BIND(88688670, KIND(ApplyScissor))
ANY360_XDK_BIND(88688CD0, KIND(ViewportFloats))
ANY360_XDK_BIND(8868DDB8, KIND(ResourceType))
ANY360_XDK_BIND(8868E588, KIND(VertexBufferUnlock))
ANY360_XDK_BIND(88689DD0, KIND(FormatBlock))
ANY360_XDK_BIND(8868FDE0, KIND(Reserve))
ANY360_XDK_BIND(88687C30, FIELD(kHiZControlByte1))
ANY360_XDK_BIND(88689D20, KIND(TextureDimensions))
ANY360_D3D_BIND(8868E378, ResourceAddRefOrOriginal)
ANY360_D3D_BIND(8868E3F0, ResourceReleaseOrOriginal)
ANY360_D3D_BIND(8868F568, BlockOnFenceOrOriginal)
ANY360_D3D_BIND(886971A8, FlushStateOrOriginal)
ANY360_D3D_BIND(886981D8, LinkShadersOrOriginal)
ANY360_D3D_BIND(88686058, WindowScissorPacketsOrOriginal)

#if defined(BURNOUT_UNPROVEN)
[[maybe_unused]] static const bool kModuleLock =
    (::any360::host::rexglue::d3d_draw::g_runtime.device_slot = 0x88000804u,
     ::any360::host::rexglue::d3d_draw::g_runtime.block_on_fence = &sub_8868F568, true);
ANY360_XDK_BIND(886893E8, KIND(SetDepthStencilSurface))
ANY360_XDK_BIND(88686F28, KIND(DepthBias))
ANY360_XDK_BIND(88689EF0, KIND(TextureLevelBytes))
ANY360_D3D_BIND(8868E030, ResourceLockOrOriginal)
ANY360_D3D_BIND(8868E538, VertexBufferLockOrOriginal)
ANY360_D3D_BIND(88698488, ConstantListOrOriginal)
#endif
