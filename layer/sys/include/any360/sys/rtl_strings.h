// xboxkrnl.exe's counted-string calls with the NT kernel's contracts. STRING / UNICODE_STRING: length and maximum
// length in bytes, then the buffer's guest address. Characters of a wide string are big-endian 16-bit.
#pragma once

#include <cstdint>

#include "guest.h"

namespace any360::sys {

// Each byte widened to a character, the length set, a NUL written. With `allocate` the buffer comes from the kernel
// pool (RtlFreeUnicodeString gives it back). STATUS_INVALID_PARAMETER_2 past 32766 characters; STATUS_NO_MEMORY;
// STATUS_BUFFER_OVERFLOW (the length set, the buffer untouched) when the buffer cannot hold the characters and NUL.
uint32_t RtlAnsiStringToUnicodeString(Guest g, uint32_t destination, uint32_t source, uint32_t allocate);
// The source's bytes after the destination's; STATUS_BUFFER_TOO_SMALL, nothing written, when they do not fit.
uint32_t RtlAppendStringToString(Guest g, uint32_t destination, uint32_t source);
// The same for wide strings, with a NUL after them when the buffer has room. An empty source string writes nothing.
uint32_t RtlAppendUnicodeStringToString(Guest g, uint32_t destination, uint32_t source);
// The same from a NUL-terminated wide string; a null source writes nothing.
uint32_t RtlAppendUnicodeToString(Guest g, uint32_t destination, uint32_t source);
// Negative, zero or positive: the difference of the first characters that differ (upper-cased with
// RtlUpcaseUnicodeChar when case-insensitive), else of the lengths in characters.
uint32_t RtlCompareUnicodeString(Guest g, uint32_t string1, uint32_t string2, uint32_t case_insensitive);
// A pool copy of a NUL-terminated wide string described at `destination`: 1, or 0 with nothing written when it is
// longer than a UNICODE_STRING holds or the pool is exhausted.
uint32_t RtlCreateUnicodeString(Guest g, uint32_t destination, uint32_t source);
// The bytes the other form takes, stored at `size_out`; STATUS_SUCCESS.
uint32_t RtlMultiByteToUnicodeSize(Guest g, uint32_t size_out, uint32_t source, uint32_t source_length);
uint32_t RtlUnicodeToMultiByteSize(Guest g, uint32_t size_out, uint32_t source, uint32_t source_length);

}  // namespace any360::sys
