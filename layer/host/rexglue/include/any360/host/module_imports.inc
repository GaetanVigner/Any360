// Every import a recompiled guest DLL module forwards to the executable (module_imports.h): the system calls of
// system_exports.inc, every one of them whatever a title skips there (a skipped call is overridden elsewhere in the
// executable, input_lock.cpp for the controller calls), the graphics exports with VdSwap, and the display calls of
// display_exports.inc (the runtime's own when the title does not include it).
//
// The including file defines ANY360_MODULE_IMPORT(symbol, text): `symbol` is the pasted `__imp__<name>` (one token,
// never macro-expanded: a name such as RtlMoveMemory is a macro in some host headers), `text` the name as a string.
// Included after any360/host/system.h, any number of times.
#pragma push_macro("ANY360_REXGLUE_BIND_SYSTEM")
#pragma push_macro("ANY360_REXGLUE_BIND_HANDLE")
#pragma push_macro("ANY360_REXGLUE_BIND_HANDLE_AT")
#pragma push_macro("ANY360_REXGLUE_BIND_PATH")
#pragma push_macro("ANY360_REXGLUE_BIND_BOTH")
#pragma push_macro("ANY360_REXGLUE_BIND_TLS_GET")
#pragma push_macro("ANY360_REXGLUE_BIND_GRAPHICS")
#pragma push_macro("ANY360_REXGLUE_BIND_TIME_BASE")
#undef ANY360_REXGLUE_BIND_TIME_BASE
#pragma push_macro("ANY360_REXGLUE_BIND_DISPLAY")
#undef ANY360_REXGLUE_BIND_SYSTEM
#undef ANY360_REXGLUE_BIND_HANDLE
#undef ANY360_REXGLUE_BIND_HANDLE_AT
#undef ANY360_REXGLUE_BIND_PATH
#undef ANY360_REXGLUE_BIND_BOTH
#undef ANY360_REXGLUE_BIND_TLS_GET
#undef ANY360_REXGLUE_BIND_GRAPHICS
#define ANY360_REXGLUE_BIND_TIME_BASE()  // not an import: a module reads the executable's through module_host.inc
#undef ANY360_REXGLUE_BIND_DISPLAY
#define ANY360_REXGLUE_BIND_SYSTEM(name, ...) ANY360_MODULE_IMPORT(__imp__##name, #name)
#define ANY360_REXGLUE_BIND_HANDLE(name, ...) ANY360_MODULE_IMPORT(__imp__##name, #name)
#define ANY360_REXGLUE_BIND_HANDLE_AT(name, ...) ANY360_MODULE_IMPORT(__imp__##name, #name)
#define ANY360_REXGLUE_BIND_PATH(name, ...) ANY360_MODULE_IMPORT(__imp__##name, #name)
#define ANY360_REXGLUE_BIND_BOTH(name, ...) ANY360_MODULE_IMPORT(__imp__##name, #name)
#define ANY360_REXGLUE_BIND_TLS_GET(name, ...) ANY360_MODULE_IMPORT(__imp__##name, #name)
#define ANY360_REXGLUE_BIND_GRAPHICS(name) ANY360_MODULE_IMPORT(__imp__##name, #name)
#define ANY360_REXGLUE_BIND_DISPLAY(name) ANY360_MODULE_IMPORT(__imp__##name, #name)
#include "any360/host/system_exports.inc"
ANY360_REXGLUE_GRAPHICS_EXPORTS()
ANY360_REXGLUE_BIND_GRAPHICS(VdSwap)
#pragma pop_macro("ANY360_REXGLUE_BIND_TIME_BASE")
#include "any360/host/display_exports.inc"
#pragma pop_macro("ANY360_REXGLUE_BIND_SYSTEM")
#pragma pop_macro("ANY360_REXGLUE_BIND_HANDLE")
#pragma pop_macro("ANY360_REXGLUE_BIND_HANDLE_AT")
#pragma pop_macro("ANY360_REXGLUE_BIND_PATH")
#pragma pop_macro("ANY360_REXGLUE_BIND_BOTH")
#pragma pop_macro("ANY360_REXGLUE_BIND_TLS_GET")
#pragma pop_macro("ANY360_REXGLUE_BIND_GRAPHICS")
#pragma pop_macro("ANY360_REXGLUE_BIND_DISPLAY")
