// The executable's side of module_imports.h: the table of its `__imp__<name>` a guest DLL module forwards to. Built
// into the executable by any360_bind_module_targets; each entry is whatever the executable links for that name (its
// Any360 override, or the runtime's export when it has none).
#include "any360/host/module_imports.h"

#include <iterator>

#include "any360/host/system.h"

#define ANY360_MODULE_IMPORT(symbol, text) extern "C" void symbol(PPCContext& __restrict ctx, uint8_t* base);
#include "any360/host/module_imports.inc"
#undef ANY360_MODULE_IMPORT

namespace any360::host::rexglue {
namespace {
const ModuleImport kModuleImports[] = {
#define ANY360_MODULE_IMPORT(symbol, text) {text, &symbol},
#include "any360/host/module_imports.inc"
#undef ANY360_MODULE_IMPORT
};
}  // namespace

}  // namespace any360::host::rexglue

extern "C" const any360::host::rexglue::ModuleImport* any360_module_imports(uint32_t* count) {
  if (count) *count = uint32_t(std::size(any360::host::rexglue::kModuleImports));
  return any360::host::rexglue::kModuleImports;
}
