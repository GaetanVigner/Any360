// xam.xex's code page conversions, wsprintf, local heap, pointer probes and local time, the CRT's counting printf
// forms, RtlUniform and a few xboxkrnl mutant, timer and stall calls (sources in
// docs/perf/archive/2026-12-31-sys-lot9/NOTES.md). `thread` is the calling KTHREAD, whose last error (win32.h) a Win32
// failure sets.
#pragma once

#include <cstdint>
#include <optional>

#include "format.h"
#include "guest.h"

namespace any360::sys {

constexpr uint32_t kCodePageAnsi = 0, kCodePageUtf8 = 65001;
// The characters wsprintf stores at most, the terminating NUL not counted.
constexpr uint32_t kWsprintfLimit = 1023;
constexpr uint32_t kLocalTag = 0x6C636F4C;  // the pool tag of LocalAlloc's blocks

// CP_ACP maps a byte to the unit of the same value (units past 255 to the default character), as any360::sys's
// RtlMultiByteToUnicodeN; CP_UTF8 is UTF-8. Any other code page is ERROR_INVALID_PARAMETER.
uint32_t Win32MultiByteToWideChar(Guest g, uint32_t thread, uint32_t code_page, uint32_t flags, uint32_t source,
                                  uint32_t source_bytes, uint32_t destination, uint32_t capacity);
uint32_t Win32WideCharToMultiByte(Guest g, uint32_t thread, uint32_t code_page, uint32_t flags, uint32_t source,
                                  uint32_t source_units, uint32_t destination, uint32_t capacity,
                                  uint32_t default_char, uint32_t used_default);

// wsprintfA / W: the characters stored before the NUL; 0, nothing written, for a null buffer or format.
uint32_t Win32Wsprintf(Guest g, uint32_t buffer, uint32_t format, ArgumentSource& args, bool wide);

// IsBadReadPtr / IsBadWritePtr: 0 when every byte of the range is committed with the access, or is in the title's
// loaded image (writable: its sections flagged so), 1 when a byte is known to lack it. No value, and one log line a
// run, for a range in memory the layer knows nothing about: the adapter then leaves r3 as it was.
std::optional<uint32_t> Win32IsBadPtr(Guest g, uint32_t address, uint32_t bytes, bool write);

// LocalAlloc: a zeroed fixed block. LMEM_MOVEABLE is refused with ERROR_NOT_SUPPORTED.
uint32_t Win32LocalAlloc(Guest g, uint32_t thread, uint32_t flags, uint32_t bytes);
// LocalFree: 0 when freed or null; the handle, with ERROR_INVALID_HANDLE, for what LocalAlloc did not give.
uint32_t Win32LocalFree(Guest g, uint32_t thread, uint32_t block);

// UTC to the console's local time in 100 ns units, from the zone of its settings (config.h).
int64_t LocalTimeOffset();
uint32_t Win32FileTimeToLocalFileTime(Guest g, uint32_t thread, uint32_t file_time, uint32_t local_file_time);
void Win32GetLocalTime(Guest g, uint32_t system_time);

// _scprintf / _scwprintf / _vscprintf: the characters the format would produce, -1 for a null or invalid format.
int32_t Scprintf(Guest g, uint32_t format, ArgumentSource& args, bool wide);

// RtlUniform: the next seed of the generator, stored at `seed` and returned (0 to 0x7FFFFFFE).
uint32_t RtlUniform(Guest g, uint32_t seed);

void KeInitializeMutant(Guest g, uint32_t mutant, uint32_t initial_owner, uint32_t thread);
// The previous signal state. A release by a thread that does not own the mutant changes nothing and logs a line;
// `abandoned` releases it whoever owns it and marks it abandoned.
uint32_t KeReleaseMutant(Guest g, uint32_t mutant, uint32_t abandoned, uint32_t thread);
// 1 when the timer was armed.
uint32_t KeCancelTimer(Guest g, uint32_t timer);
// Busy-waits at least `microseconds`.
void KeStallExecutionProcessor(uint32_t microseconds);
// TIMER_BASIC_INFORMATION: the 64-bit time left (due time less the system time), then the signal state byte.
uint32_t NtQueryTimer(Guest g, uint32_t handle, uint32_t information);

}  // namespace any360::sys
