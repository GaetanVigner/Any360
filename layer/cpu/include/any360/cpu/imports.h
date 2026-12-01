// A translated function's call to an import (ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal)) as any360::sys's
// export of that import: the (library, ordinal) found in the generated table at compile time (a bound function that
// calls an import any360::sys does not export does not compile), the export's function looked up by name in kExports
// once a call site, then called on the caller's context, with r3..r10 and the frame as the translated code set them.
#pragma once

#include <cstdint>
#include <cstring>

#include "any360/sys/exports.h"

namespace any360::cpu {

struct ImportEntry {
  const char* library;
  uint32_t ordinal;
  const char* name;
};

}  // namespace any360::cpu

#include "any360_cpu_imports_table.h"

namespace any360::cpu {

consteval bool SameName(const char* a, const char* b) {
  while (*a && *a == *b) ++a, ++b;
  return *a == *b;
}

consteval int ImportIndex(const char* library, uint32_t ordinal) {
  for (int i = 0; i < int(sizeof kImports / sizeof kImports[0]); ++i) {
    if (kImports[i].ordinal == ordinal && SameName(kImports[i].library, library)) return i;
  }
  throw "any360::cpu: an import any360::sys does not export";
}

using ExportFunction = void (*)(PPCContext& ctx, uint8_t* base);

inline ExportFunction FindExport(const char* name) {
  for (unsigned i = 0; i < any360::sys::kExportCount; ++i) {
    if (std::strcmp(any360::sys::kExports[i].name, name) == 0) return any360::sys::kExports[i].function;
  }
  return nullptr;
}

template <int Index>
inline void CallImport(PPCContext& ctx, uint8_t* base) {
  static const ExportFunction function = FindExport(kImports[Index].name);
  function(ctx, base);
}

}  // namespace any360::cpu
