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

// A module's natives (module_host.h) are bound by the executable's macros; this one is ANY360_XDK_BIND in a module's
// source that includes this header.
#if defined(ANY360_GUEST_MODULE) && !defined(ANY360_MODULE_IMPORTS_ONLY)
#include "any360/host/xdk_natives.h"
#endif
#define ANY360_MODULE_XDK_BIND(address, handler) ANY360_XDK_BIND(address, handler)
