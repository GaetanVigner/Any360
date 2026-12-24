// The executable's side of the native handlers, for its guest DLL modules (XexLoadImage's libraries). A module binds a
// native as the executable does, with the same macros (ANY360_XDK_BIND..., ANY360_D3D_BIND) in one of its own sources:
// the handler is compiled into the module, on the module's own code, build parameters, D3D device layout
// (SetD3dLayout) and D3D runtime table (d3d_draw::g_runtime). What the process has one of (the settings and mode, the
// guest memory's base, the counters, the verify and bench modes, the graphics binding, the XMA registers, the guest
// fibers) stays the executable's: ModuleHost is its table of those functions (module_host.inc), exported as
// any360_module_host and called by the module's module_host.cpp. any360_bind_module_targets (CMake) builds both in.
//
// The two images must come from one build of these headers: a table of another version, size or contract (the list's
// signatures and the sizes of the types that cross) stops the title with what differs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "any360/host/d3d_draw.h"
#include "any360/host/d3d_selftest.h"
#include "any360/host/guest_fibers.h"
#include "any360/host/xdk_natives.h"

namespace any360::host::rexglue {

// The executable's resolved state a module keeps a copy of (mode kUnresolved: nothing resolved it yet).
struct SharedState {
  xdk::Mode mode = xdk::Mode::kUnresolved;
  any360::xdk::Memory memory;
  bool unchecked = false;
};
// The executable's: resolves it first when nothing has and `base` is the guest memory's base (null: as it is).
void SharedStateFor(uint8_t* base, SharedState& out);

struct ModuleHost {
  uint32_t version;
  uint32_t size;
  uint64_t contract;
  void (*state)(uint8_t* base, SharedState& out);
  // d3d::FirstDevice, then the executable's count of D3D calls left (d3d::g_device_calls_left).
  int64_t (*first_device)(const PPCContext& ctx, uint8_t* base, uint32_t device);
#define ANY360_HOST_RUN(returns, space, name, parameters, arguments) returns(*name) parameters;
#define ANY360_HOST_CALL ANY360_HOST_RUN
#include "any360/host/module_host.inc"
#undef ANY360_HOST_CALL
#undef ANY360_HOST_RUN
};

inline constexpr uint32_t kModuleHostVersion = 1;

namespace module_host {
constexpr uint64_t Mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001B3ull; }
constexpr uint64_t Mix(uint64_t h, const char* text) {
  for (; *text; ++text) h = Mix(h, uint64_t(uint8_t(*text)));
  return h;
}
constexpr uint64_t Contract() {
  uint64_t h = 0xCBF29CE484222325ull;
#define ANY360_HOST_RUN(returns, space, name, parameters, arguments) h = Mix(h, #returns " " #space "::" #name #parameters);
#define ANY360_HOST_CALL ANY360_HOST_RUN
#include "any360/host/module_host.inc"
#undef ANY360_HOST_CALL
#undef ANY360_HOST_RUN
  for (const size_t size :
       {sizeof(PPCContext), offsetof(PPCContext, fpscr), sizeof(SharedState), sizeof(any360::xdk::Memory),
        sizeof(any360::xdk::Range), sizeof(any360::xdk::D3dLayout), sizeof(any360::xdk::CrtTrigBuild),
        sizeof(any360::xdk::CrtAsinBuild), sizeof(any360::xdk::CrtAtan2Build), sizeof(any360::xdk::CrtPowBuild),
        sizeof(any360::xdk::CrtExpBuild), sizeof(any360::xdk::CrtCtypeBuild), sizeof(any360::sys::FiberLayout),
        sizeof(xdk::CrtParseBuild), sizeof(xdk::XapiFiberBuild), sizeof(xdk::D3dTextureBuild),
        sizeof(xdk::XAudioMixImports), sizeof(xdk::D3dWaitSettings), sizeof(xdk::Counters), sizeof(d3d::Case),
        size_t(xdk::Function::kCount), sizeof(std::vector<any360::xdk::Range>), sizeof(std::string)}) {
    h = Mix(h, uint64_t(size));
  }
#if defined(_MSC_VER)
  // Containers cross: both images on the same C runtime.
#if defined(_DLL)
  h = Mix(h, "dll");
#endif
  h = Mix(h, uint64_t(_ITERATOR_DEBUG_LEVEL));
#endif
  return h;
}
}  // namespace module_host
inline constexpr uint64_t kModuleHostContract = module_host::Contract();

// Why a module of this build cannot use `host`; empty: it can.
inline std::string ModuleHostProblem(const ModuleHost* host) {
  if (!host) return "the executable exports no any360_module_host (any360_bind_module_targets)";
  const auto differs = [](const char* what, uint64_t executable, uint64_t module) {
    return std::string("the executable's native host table has ") + what + " " + std::to_string(executable) +
           ", the module was built for " + std::to_string(module) + ": build both from the same Any360";
  };
  if (host->version != kModuleHostVersion) return differs("version", host->version, kModuleHostVersion);
  if (host->size != sizeof(ModuleHost)) return differs("size", host->size, sizeof(ModuleHost));
  if (host->contract != kModuleHostContract) return differs("contract", host->contract, kModuleHostContract);
  return {};
}

}  // namespace any360::host::rexglue

#if defined(_WIN32)
#define ANY360_MODULE_HOST_EXPORT __declspec(dllexport)
#else
#define ANY360_MODULE_HOST_EXPORT __attribute__((visibility("default")))
#endif
// Exported by the executable (module_natives.cpp).
extern "C" ANY360_MODULE_HOST_EXPORT const any360::host::rexglue::ModuleHost* any360_module_host();
