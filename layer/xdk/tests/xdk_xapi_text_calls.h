// MultiByteToWideChar (any360/xdk/xapi_text.h) and the titles' own functions it is checked and timed against
// (tools/xdk_title_models.py), with the calls both make: the including program defines `Import(ctx, memory, call)`.
#pragma once

#include <cstdlib>
#include <string_view>

#include "any360/xdk/ppc_model.h"
#include "any360/xdk/xapi_text.h"
#include "xdk_leaf_space.h"

using Ctx = any360::xdk::ppc_model::Ctx;
using any360::xdk::Memory;

enum class Call { kRtlMultiByteToUnicodeN, kRtlNtStatusToDosError, kUnknown };
void Import(Ctx& ctx, const Memory& memory, Call call);

inline constexpr Call CallOf(std::string_view library, int ordinal) {
  if (library == "xboxkrnl" && ordinal == 307) return Call::kRtlMultiByteToUnicodeN;
  if (library == "xboxkrnl" && ordinal == 309) return Call::kRtlNtStatusToDosError;
  return Call::kUnknown;
}
struct Imports {
  static void RtlMultiByteToUnicodeN(Ctx& ctx, const Memory& memory) { Import(ctx, memory, Call::kRtlMultiByteToUnicodeN); }
  static void RtlNtStatusToDosError(Ctx& ctx, const Memory& memory) { Import(ctx, memory, Call::kRtlNtStatusToDosError); }
};

#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) Import(ctx, base, CallOf(#library, ordinal))
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) std::abort()
#include "xdk_xapi_text_models.h"

__attribute__((noinline)) inline void Native(Ctx& ctx, const Memory& memory, uint32_t table) {
  any360::xdk::XapiMultiByteToWideChar<Imports>(ctx, memory, memory, table);
}

// The converter's data as the Unicode consortium's ConvertUTF holds it, around `table` (the offsets of xapi_text.h).
inline void PutStandardTables(const Memory& m, uint32_t table) {
  namespace d = any360::xdk::detail;
  for (uint32_t b = 0; b < 256; ++b)
    *m.Host(table + b) = uint8_t(b < 0xC0 ? 0 : b < 0xE0 ? 1 : b < 0xF0 ? 2 : b < 0xF8 ? 3 : b < 0xFC ? 4 : 5);
  const uint32_t offsets[6] = {0x00000000, 0x00003080, 0x000E2080, 0x03C82080, 0xFA082080, 0x82082080};
  for (uint32_t i = 0; i < 6; ++i) d::StoreBig32(m, table + d::kUtf8Offsets + 4 * i, offsets[i]);
  const std::pair<int32_t, uint32_t> words[] = {
      {d::kUtf8LastBmp, 0xFFFF},  {d::kUtf8Replacement, 0xFFFD}, {d::kUtf8Last, 0x10FFFF},
      {d::kUtf8HalfBase, 0x10000}, {d::kUtf8HalfShift, 10},      {d::kUtf8HighStart, 0xD800},
      {d::kUtf8HalfMask, 0x3FF},  {d::kUtf8LowStart, 0xDC00}};
  for (const auto& [at, value] : words) d::StoreBig32(m, table + at, value);
}
