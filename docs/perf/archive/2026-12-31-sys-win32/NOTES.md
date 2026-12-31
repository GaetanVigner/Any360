# xam.xex Win32 string, synchronization and time calls

`layer/sys/src/xam_win32.cpp`. The reference runtime stubs these; no known title imports them (db/system_calls.json).
The contracts are Microsoft's Win32 documentation, read on 2026-12-31. That the console's exports take the same
arguments as the Win32 functions of the same name is assumed from the XDK's Win32 form; no console source was read.

## Sources

All under `https://learn.microsoft.com/en-us/windows/`.

| Call | Page | Section used |
|---|---|---|
| lstrlenA | win32/api/winbase/nf-winbase-lstrlena | Return value (NULL gives 0) |
| lstrcpyA, lstrcpyW | .../winbase/nf-winbase-lstrcpya, ...lstrcpyw | Return value, Remarks (SEH: NULL; overlap undefined) |
| lstrcpynA, lstrcpynW | .../winbase/nf-winbase-lstrcpyna, ...lstrcpynw | Parameters (iMaxLength includes the NUL) |
| lstrcatA, lstrcatW | .../winbase/nf-winbase-lstrcata, ...lstrcatw | Parameters, Return value |
| SetLastError | win32/api/errhandlingapi/nf-errhandlingapi-setlasterror | Syntax, Remarks |
| CreateEventA | win32/api/synchapi/nf-synchapi-createeventa | Parameters, Return value |
| CreateMutexA | win32/api/synchapi/nf-synchapi-createmutexa | Parameters, Return value |
| CreateWaitableTimerA | win32/api/synchapi/nf-synchapi-createwaitabletimerw (the A page is a 404) | Parameters, Return value |
| OpenMutexA | win32/api/synchapi/nf-synchapi-openmutexw | Return value (ERROR_FILE_NOT_FOUND) |
| SetEvent, ResetEvent | win32/api/synchapi/nf-synchapi-setevent, ...resetevent | Return value |
| ReleaseMutex | win32/api/synchapi/nf-synchapi-releasemutex | Remarks (fails for a non-owner) |
| SetWaitableTimer | win32/api/synchapi/nf-synchapi-setwaitabletimer | lpDueTime, lPeriod, fResume |
| CancelWaitableTimer | win32/api/synchapi/nf-synchapi-cancelwaitabletimer | Return value, Remarks |
| DuplicateHandle | win32/api/handleapi/nf-handleapi-duplicatehandle | Parameters, dwOptions |
| GetOverlappedResult | win32/api/ioapiset/nf-ioapiset-getoverlappedresult, win32/api/minwinbase/ns-minwinbase-overlapped | bWait, Remarks, members |
| GetSystemTime | win32/api/sysinfoapi/nf-sysinfoapi-getsystemtime, win32/api/minwinbase/ns-minwinbase-systemtime | members and ranges |
| SystemTimeToFileTime | win32/api/timezoneapi/nf-timezoneapi-systemtimetofiletime | wDayOfWeek ignored |
| FileTimeToSystemTime | win32/api/timezoneapi/nf-timezoneapi-filetimetosystemtime | lpFileTime limit |
| QueryPerformanceCounter | win32/api/profileapi/nf-profileapi-queryperformancecounter | Parameters, Return value |
| error numbers | win32/debug/system-error-codes--0-499-, ...--500-999- | values |

Guest FILETIME (high word first): Xenia Canary 27d11a2, `kernel/util/xfiletime.h` `X_FILETIME`, and its
`GetSystemTimeAsFileTime` (one 64-bit store), as any360::sys already writes it. This differs from the desktop's member
order (low first), which is a little-endian layout. QueryPerformanceCounter is the guest time base, whose rate is what
KeQueryPerformanceFrequency answers (time_base.h).

## Unverified: the sources are silent, the choice made

- Last error after a successful create: 0 (the pages only promise ERROR_ALREADY_EXISTS when the object existed).
  Other successes leave it unchanged.
- ERROR_INVALID_PARAMETER for: a name past MAX_PATH, a negative timer period, a null due time, an invalid SYSTEMTIME, a
  file time past the limit, DuplicateHandle with no target process and no close flag, a null OVERLAPPED or count.
- ERROR_INVALID_HANDLE for a handle of another object type.
- Null pointers of the time and counter calls: nothing written; QueryPerformanceCounter returns 0 and leaves the last
  error. A faulting pointer is not caught (the desktop catches it in lstr* and returns NULL).
- lstrcpyn with a negative length: nothing written.
- A GetOverlappedResult still pending after its wait: ERROR_IO_INCOMPLETE.
- DuplicateHandle of the current-process pseudo handle: ERROR_INVALID_HANDLE.
- A SetWaitableTimer completion routine is queued by the kernel timer's APC (context, time low, time high); no test
  runs one.

- GetOverlappedResult takes the Win32 OVERLAPPED; whether the console's export means the XOVERLAPPED layout that
  XGetOverlappedExtendedError reads (win32.cpp) is unknown. With a null hEvent the wait is on the file handle through
  the object manager, it is not alertable and delivers no kernel APC, and the count is written for a failed operation
  too.
- The kernel object name the console gives a Win32 named object is unknown: the name is used as it is.
- The A pages of OpenMutexA and CreateWaitableTimerA were not read (the W pages were).
- The adapters work in guest stack at (r1 - 0x400) rounded down, plus 0x40, as the APC deliveries do.

## Left out

- MultiByteToWideChar, WideCharToMultiByte: no source for the console's ANSI code page (CP_ACP).
- wsprintfA/W: needs its own formatter (no floats, 1024 limit, no allocation).
- GetLocalTime, FileTimeToLocalFileTime, GetTimeZoneInformation: no source for the console's time zone settings' use.
- IsBadReadPtr, IsBadWritePtr: MemoryManager::IsAddressValid only knows the manager's own pages; memory.h says the
  executable's range is not allocatable, so image addresses would read as bad.
- LocalAlloc, LocalFree, GetProcessHeap, Rtl*Heap, XMemAlloc/Free/Size: a heap design first; XALLOC_ATTRIBUTES unsourced.
- RaiseException, DebugBreak, SetUnhandledExceptionFilter, UnhandledExceptionFilter: need guest exception dispatch.
- RtlUniform, RtlDebug*, RtlFind*File, RtlGetModuleFileName, RtlRemoveDirectory, GetCodecVersion, XamXlfs*: no public
  contract read for the console's form.

## Measures

`sys_abi_bench_run1.txt`: one run under the machine lock, Clang RelWithDebInfo. The original is the
reference's stub (about 70 ns, no work), so no call is 100x and no LIMITS.md is written: open. Named CreateMutexA and
OpenMutexA allocate (the object manager's std::string name): 1 and 2 allocations a call.
