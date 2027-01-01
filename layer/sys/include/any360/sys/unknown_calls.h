// The system calls no source gives the behaviour of: unknown_calls.inc lists them, ANY360_SYS_UNKNOWN
// (ppc/exports.cpp) is their adapter.
#pragma once

#include <cstdint>
#include <string_view>

namespace any360::sys {

// Writes `line` to the log once a run and returns `code`. Reads and writes no guest memory.
uint32_t UnknownCall(std::string_view line, uint32_t code);

}  // namespace any360::sys
