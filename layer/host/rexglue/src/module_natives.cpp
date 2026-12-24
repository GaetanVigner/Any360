// The executable's side of module_host.h: the table of what its guest DLL modules' natives call in it. Built into the
// executable by any360_bind_module_targets.
#include "any360/host/module_host.h"

namespace any360::host::rexglue {
namespace {
const ModuleHost kModuleHost = {
    kModuleHostVersion,
    sizeof(ModuleHost),
    kModuleHostContract,
    &SharedStateFor,
    [](const PPCContext& ctx, uint8_t* base, uint32_t device) {
      d3d::FirstDevice(ctx, base, device);
      return d3d::g_device_calls_left;
    },
#define ANY360_HOST_RUN(returns, space, name, parameters, arguments) &space::name,
#define ANY360_HOST_CALL ANY360_HOST_RUN
#include "any360/host/module_host.inc"
#undef ANY360_HOST_CALL
#undef ANY360_HOST_RUN
};
}  // namespace
}  // namespace any360::host::rexglue

extern "C" const any360::host::rexglue::ModuleHost* any360_module_host() {
  return &any360::host::rexglue::kModuleHost;
}
