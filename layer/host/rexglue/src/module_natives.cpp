// The executable's side of module_imports.h's natives: the handlers of xdk_natives.h a guest DLL module binds its
// library functions to (ANY360_MODULE_XDK_BIND), exported as any360_module_natives. Built into the executable by
// any360_bind_module_targets.
#include <iterator>

#include "any360/host/module_imports.h"
#include "any360/host/xdk_natives.h"

namespace any360::host::rexglue {
namespace {
const ModuleNative kModuleNatives[] = {
    {"D3dGpuWaitStep", &xdk::D3dGpuWaitStep},
    {"XAudioXmaSubmit",
     [](PPCContext& ctx, uint8_t* base, GuestFunction original) {
       xdk::XAudioXmaSubmit(ctx, base, original, ::any360::xdk::XAudioXmaSubmitStack::kNone);
     }},
};
}  // namespace
}  // namespace any360::host::rexglue

extern "C" const any360::host::rexglue::ModuleNative* any360_module_natives(uint32_t* count) {
  if (count) *count = uint32_t(std::size(any360::host::rexglue::kModuleNatives));
  return any360::host::rexglue::kModuleNatives;
}
