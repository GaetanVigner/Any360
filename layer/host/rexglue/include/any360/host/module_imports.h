// Guest DLL modules: a title's XEX loads DLLs (XexLoadImage), each recompiled into its own host shared library that
// the runtime loads beside the executable. Any360's rule: a module calls the system exactly as the executable does, so
// a module's `__imp__<name>` is the executable's `__imp__<name>` for every call Any360 can take over (system calls and
// graphics exports, module_imports.inc). The executable keeps one table of them (module_exports.cpp, exported as
// any360_module_imports); each module's forwarders (module_forward.cpp) look their name up there once and call it.
// A module that cannot find the table or a name stops the title: running that call on the runtime while the rest of
// the title runs on Any360 splits the state (a GPU ring on one side, its interrupts on the other).
//
// CMake: any360_bind_module_targets(<executable>) after the title's DLL targets exist (generated/rexglue.cmake).
#pragma once

#include <cstdint>
#include <cstring>

#include "any360/host/rexglue.h"

namespace any360::host::rexglue {

struct ModuleImport {
  const char* name;        // without the __imp__ prefix: "VdInitializeRingBuffer"
  GuestFunction function;  // the executable's __imp__<name>
};

// A native of a library function the module links (xdk_natives.h's handlers: `original` the module's own code of the
// function). The executable keeps their table (module_natives.cpp, exported as any360_module_natives), so that a
// module's bound function runs with the executable's state (the graphics binding, the settings, the counters).
using ModuleNativeHandler = void (*)(PPCContext& ctx, uint8_t* base, GuestFunction original);
struct ModuleNative {
  const char* name;  // the handler's name in xdk_natives.h: "D3dGpuWaitStep"
  ModuleNativeHandler handler;
};
inline const ModuleNative* FindModuleNative(const ModuleNative* table, uint32_t count, const char* name) {
  for (uint32_t i = 0; table && i < count; ++i) {
    if (std::strcmp(table[i].name, name) == 0) return &table[i];
  }
  return nullptr;
}
// In a module (module_forward.cpp): the executable's handler named `name`; stops the title when absent.
ModuleNativeHandler ExecutableNative(const char* name);

// The entry named `name` in a table of `count` entries; null when absent. Linear search: a module looks each name up
// once.
inline const ModuleImport* FindModuleImport(const ModuleImport* table, uint32_t count, const char* name) {
  for (uint32_t i = 0; table && i < count; ++i) {
    if (std::strcmp(table[i].name, name) == 0) return &table[i];
  }
  return nullptr;
}

}  // namespace any360::host::rexglue

#if defined(_WIN32)
#define ANY360_MODULE_IMPORTS_EXPORT __declspec(dllexport)
#else
#define ANY360_MODULE_IMPORTS_EXPORT __attribute__((visibility("default")))
#endif

// Exported by the executable (module_exports.cpp): its table, `count` set to the number of entries.
extern "C" ANY360_MODULE_IMPORTS_EXPORT const any360::host::rexglue::ModuleImport* any360_module_imports(uint32_t* count);
// Exported by the executable (module_natives.cpp): its natives a module binds, `count` set to the number of entries.
extern "C" ANY360_MODULE_IMPORTS_EXPORT const any360::host::rexglue::ModuleNative* any360_module_natives(uint32_t* count);

// In a module's code: `sub_<address>` runs the executable's `handler` (by name), with the module's own code of the
// function (`__imp__sub_<address>`) as its original. The module's form of ANY360_XDK_BIND (xdk_natives.h).
#define ANY360_MODULE_XDK_BIND(address, handler)                                                                 \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                               \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                                     \
    static const ::any360::host::rexglue::ModuleNativeHandler native =                                           \
        ::any360::host::rexglue::ExecutableNative(#handler);                                                     \
    native(ctx, base, &__imp__sub_##address);                                                                    \
  }
