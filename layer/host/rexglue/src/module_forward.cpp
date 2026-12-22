// A guest DLL module's side of module_imports.h: its `__imp__<name>` for every name of module_imports.inc, each
// calling the executable's. Built into each module's shared library by any360_bind_module_targets; it defines the
// names the runtime's import library would otherwise give the module. No host headers beyond the C library: names such
// as RtlMoveMemory are macros in some of them.
#include "any360/host/module_imports.h"

#include <string>

#include <rex/assert.h>

#include "any360/host/system.h"

#if defined(_WIN32)
extern "C" __declspec(dllimport) void* __stdcall GetModuleHandleW(const wchar_t* name);
extern "C" __declspec(dllimport) void* __stdcall GetProcAddress(void* module, const char* name);
#else
#include <dlfcn.h>
#endif

namespace {

using any360::host::rexglue::GuestFunction;
using any360::host::rexglue::ModuleImport;
using TableFn = const ModuleImport* (*)(uint32_t*);

struct Table {
  const ModuleImport* entries = nullptr;
  uint32_t count = 0;
};

const Table& ExecutableTable() {
  static const Table table = [] {
#if defined(_WIN32)
    auto fn = reinterpret_cast<TableFn>(GetProcAddress(GetModuleHandleW(nullptr), "any360_module_imports"));
#else
    auto fn = reinterpret_cast<TableFn>(dlsym(RTLD_DEFAULT, "any360_module_imports"));
#endif
    if (!fn) {
      rex::FatalError("Any360: this module's executable exports no any360_module_imports (any360_bind_module_targets)");
    }
    Table t;
    t.entries = fn(&t.count);
    return t;
  }();
  return table;
}

GuestFunction Resolve(const char* name) {
  const Table& table = ExecutableTable();
  const ModuleImport* entry = any360::host::rexglue::FindModuleImport(table.entries, table.count, name);
  if (!entry || !entry->function) {
    rex::FatalError(std::string("Any360: the executable's module import table has no ") + name);
  }
  return entry->function;
}

}  // namespace

namespace any360::host::rexglue {
ModuleNativeHandler ExecutableNative(const char* name) {
  using NativesFn = const ModuleNative* (*)(uint32_t*);
#if defined(_WIN32)
  auto fn = reinterpret_cast<NativesFn>(GetProcAddress(GetModuleHandleW(nullptr), "any360_module_natives"));
#else
  auto fn = reinterpret_cast<NativesFn>(dlsym(RTLD_DEFAULT, "any360_module_natives"));
#endif
  uint32_t count = 0;
  const ModuleNative* table = fn ? fn(&count) : nullptr;
  const ModuleNative* entry = FindModuleNative(table, count, name);
  if (!entry || !entry->handler) {
    rex::FatalError(std::string("Any360: the executable's module natives (any360_bind_module_targets) have no ") + name);
  }
  return entry->handler;
}
}  // namespace any360::host::rexglue

#define ANY360_MODULE_IMPORT(symbol, text)                                  \
  extern "C" void symbol(PPCContext& __restrict ctx, uint8_t* base) {      \
    static const GuestFunction target = Resolve(text);                     \
    target(ctx, base);                                                     \
  }
#include "any360/host/module_imports.inc"
#undef ANY360_MODULE_IMPORT
