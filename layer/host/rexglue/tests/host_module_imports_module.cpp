// The stand-in guest DLL module of host_module_imports_tests: module_forward.cpp's forwarders (built with it), and a
// table of them so the test can call each one the way a recompiled module's code calls its imports.
#include "any360/host/module_imports.h"
#include "any360/host/system.h"

#define ANY360_MODULE_IMPORT(symbol, text) extern "C" void symbol(PPCContext& __restrict ctx, uint8_t* base);
#include "any360/host/module_imports.inc"
#undef ANY360_MODULE_IMPORT

namespace {
const any360::host::rexglue::ModuleImport kForwarders[] = {
#define ANY360_MODULE_IMPORT(symbol, text) {text, &symbol},
#include "any360/host/module_imports.inc"
#undef ANY360_MODULE_IMPORT
};
}  // namespace

// A library function of the module (its own code: r3 + 1) bound on the executable's handler named TestNative, the
// way the module form of a native binding is written (tools/xdk_d3d_wait.py --module).
extern "C" void __imp__sub_82000100(PPCContext& __restrict ctx, uint8_t*) { ctx.r3.u64 = ctx.r3.u64 + 1; }
ANY360_MODULE_XDK_BIND(82000100, TestNative)
extern "C" ANY360_MODULE_IMPORTS_EXPORT any360::host::rexglue::GuestFunction test_module_bound() { return &sub_82000100; }
extern "C" ANY360_MODULE_IMPORTS_EXPORT any360::host::rexglue::GuestFunction test_module_original() {
  return &__imp__sub_82000100;
}

extern "C" ANY360_MODULE_IMPORTS_EXPORT const any360::host::rexglue::ModuleImport* test_module_forwarders(uint32_t* count) {
  *count = uint32_t(sizeof(kForwarders) / sizeof(kForwarders[0]));
  return kForwarders;
}
