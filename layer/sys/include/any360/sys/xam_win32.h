// xam.xex's Win32 forms of the string, synchronization and time calls, with the contracts Microsoft documents
// (sources in docs/perf/archive/2026-12-31-sys-win32/NOTES.md). `thread` is the calling KTHREAD, whose last error
// (win32.h) a failure sets. A BOOL result is 1 or 0, a HANDLE result 0 on failure.
#pragma once

#include <cstdint>

#include "guest.h"

namespace any360::sys {

// lstrlenA: the bytes before the NUL; 0 for a null pointer.
uint32_t Win32LstrlenA(Guest g, uint32_t string);
// lstrcpyA / W: the source and its NUL at `destination`, which is returned; 0, nothing written, for a null pointer.
uint32_t Win32LstrcpyA(Guest g, uint32_t destination, uint32_t source);
uint32_t Win32LstrcpyW(Guest g, uint32_t destination, uint32_t source);
// lstrcpynA / W: at most `maximum` - 1 characters and a NUL; nothing written when `maximum` is 0 or negative.
uint32_t Win32LstrcpynA(Guest g, uint32_t destination, uint32_t source, uint32_t maximum);
uint32_t Win32LstrcpynW(Guest g, uint32_t destination, uint32_t source, uint32_t maximum);
// lstrcatA / W: the source and its NUL after the destination's characters.
uint32_t Win32LstrcatA(Guest g, uint32_t destination, uint32_t source);
uint32_t Win32LstrcatW(Guest g, uint32_t destination, uint32_t source);

// The bytes of guest memory the creating and opening calls work in (the kernel's OBJECT_ATTRIBUTES, ANSI_STRING and
// handle), for which an adapter gives the free stack below r1.
constexpr uint32_t kWin32ObjectScratch = 24;
// The longest object name (MAX_PATH).
constexpr uint32_t kWin32NameLimit = 260;

// CreateEventA, CreateMutexA, CreateWaitableTimerA. A success leaves the last error 0, or ERROR_ALREADY_EXISTS when the
// name was already there (the handle is then the existing object's). A name of another kind of object is
// ERROR_INVALID_HANDLE.
uint32_t Win32CreateEvent(Guest g, uint32_t thread, uint32_t manual_reset, uint32_t initial_state, uint32_t name,
                          uint32_t scratch);
uint32_t Win32CreateMutex(Guest g, uint32_t thread, uint32_t initial_owner, uint32_t name, uint32_t scratch);
uint32_t Win32CreateWaitableTimer(Guest g, uint32_t thread, uint32_t manual_reset, uint32_t name, uint32_t scratch);
// OpenMutexA: ERROR_FILE_NOT_FOUND when no object has the name.
uint32_t Win32OpenMutex(Guest g, uint32_t thread, uint32_t name, uint32_t scratch);

uint32_t Win32SetEvent(Guest g, uint32_t thread, uint32_t handle);
uint32_t Win32ResetEvent(Guest g, uint32_t thread, uint32_t handle);
// ERROR_NOT_OWNER for a mutex the thread does not own.
uint32_t Win32ReleaseMutex(Guest g, uint32_t thread, uint32_t handle);
// The due time is a FILETIME (negative: relative); a negative period fails. With `resume` the call succeeds and the last
// error is ERROR_NOT_SUPPORTED.
uint32_t Win32SetWaitableTimer(Guest g, uint32_t thread, uint32_t handle, uint32_t due_time, uint32_t period,
                               uint32_t routine, uint32_t argument, uint32_t resume);
uint32_t Win32CancelWaitableTimer(Guest g, uint32_t thread, uint32_t handle);
// DuplicateHandle within the one process: the current-thread pseudo handle becomes a real one; with a null target
// process the call only closes the source (DUPLICATE_CLOSE_SOURCE).
uint32_t Win32DuplicateHandle(Guest g, uint32_t thread, uint32_t source, uint32_t target_process, uint32_t target_out,
                              uint32_t options);

// A wait on a handle until it is signalled, as an NTSTATUS.
using Win32Waiter = uint32_t (*)(Guest g, uint32_t handle, uint32_t thread);
// GetOverlappedResult on an OVERLAPPED (Internal, InternalHigh, Offset, OffsetHigh, hEvent): ERROR_IO_INCOMPLETE while
// Internal is STATUS_PENDING and `wait` is 0; with `wait`, after waiting for hEvent, or for `file` without one.
uint32_t Win32GetOverlappedResult(Guest g, uint32_t thread, uint32_t file, uint32_t overlapped, uint32_t transferred,
                                  uint32_t wait, Win32Waiter waiter);

// A SYSTEMTIME: year, month, day of week, day, hour, minute, second, milliseconds, big-endian 16-bit. A FILETIME is one
// big-endian 64-bit count (high word first).
void Win32GetSystemTime(Guest g, uint32_t system_time);
// The day of week is ignored; an invalid date or time is ERROR_INVALID_PARAMETER.
uint32_t Win32SystemTimeToFileTime(Guest g, uint32_t thread, uint32_t system_time, uint32_t file_time);
// A file time of 0x8000000000000000 or more is ERROR_INVALID_PARAMETER.
uint32_t Win32FileTimeToSystemTime(Guest g, uint32_t thread, uint32_t file_time, uint32_t system_time);
// The guest time base's count (KeQueryPerformanceFrequency's rate).
uint32_t Win32QueryPerformanceCounter(Guest g, uint32_t counter);

}  // namespace any360::sys
