# Lot 9: 20 system calls (xam Win32, CRT counting, Rtl, Ke, Nt)

`layer/sys/src/misc_calls.cpp` (NtQueryIoCompletion: `ObjectManager::QueryIoCompletion`, objects.cpp). The reference
runtime stubs all of them. All sources read on 2026-12-31. No Xbox 360 document was found for any of them: the
contracts are Microsoft's desktop and WDK documentation, ReactOS and nxdk (original Xbox), and that the console's export
takes the same arguments as the function of the same name is an assumption.

## Sources

MS = https://learn.microsoft.com/en-us/ ; ROS = https://raw.githubusercontent.com/reactos/reactos/master/ ;
NXDK = https://raw.githubusercontent.com/XboxDev/nxdk/master/lib/xboxkrnl/xboxkrnl.h

| Call | Source | Section used |
|---|---|---|
| MultiByteToWideChar | MS windows/win32/api/stringapiset/nf-stringapiset-multibytetowidechar | Syntax, Parameters, Return value, Remarks |
| WideCharToMultiByte | MS windows/win32/api/stringapiset/nf-stringapiset-widechartomultibyte | Syntax, Parameters, Return value, Remarks |
| wsprintfA, wsprintfW | MS windows/win32/api/winuser/nf-winuser-wsprintfa | Parameters, Return value, Remarks (format table); the W page was not read |
| IsBadReadPtr, IsBadWritePtr | MS windows/win32/api/winbase/nf-winbase-isbadreadptr, -isbadwriteptr | Parameters (ucb 0), Return value |
| LocalAlloc, LocalFree | MS windows/win32/api/winbase/nf-winbase-localalloc, -localfree | flags, Return value |
| FileTimeToLocalFileTime | MS windows/win32/api/fileapi/nf-fileapi-filetimetolocalfiletime | Syntax, Remarks (no per-date daylight saving) |
| GetLocalTime | MS windows/win32/api/sysinfoapi/nf-sysinfoapi-getlocaltime | Syntax |
| _scprintf, _scwprintf | MS cpp/c-runtime-library/reference/scprintf-scprintf-l-scwprintf-scwprintf-l | Return value |
| _vscprintf | MS cpp/c-runtime-library/reference/vscprintf-vscprintf-l-vscwprintf-vscwprintf-l | Return value |
| RtlUniform | ROS sdk/lib/rtl/random.c | RtlUniform (constants; its comment gives the range as 0..MAXLONG-1 against a documented 0..MAXLONG); https://raw.githubusercontent.com/wine-mirror/wine/master/dlls/ntdll/rtl.c (same formula, modulus 0x7FFFFFFF) and dlls/ntdll/tests/rtl.c (literal vectors, in the test) |
| KeInitializeMutant | NXDK prototype; ROS ntoskrnl/ke/mutex.c; MS windows-hardware/drivers/ddi/wdm/nf-wdm-keinitializemutex | signal state, owner |
| KeReleaseMutant | NXDK prototype (4 arguments); ROS ntoskrnl/ke/mutex.c; MS .../wdm/nf-wdm-kereleasemutex | previous state, non-owner, Abandoned |
| KeCancelTimer | NXDK prototype; MS .../wdm/nf-wdm-kecanceltimer | Return value |
| KeStallExecutionProcessor | NXDK prototype; MS .../wdm/nf-wdm-kestallexecutionprocessor | Remarks |
| NtQueryTimer | NXDK prototype and TIMER_BASIC_INFORMATION; ROS ntoskrnl/ex/timer.c | RemainingTime, TimerState |
| NtQueryIoCompletion | NXDK prototype and IO_COMPLETION_BASIC_INFORMATION | Depth |

Flag values: https://raw.githubusercontent.com/wine-mirror/wine/master/include/winnls.h. Last-error numbers: MS
windows/win32/debug/system-error-codes--0-499- (6, 8, 50, 87, 122) and --1000-1299- (1004, 1113).

## Unverified: the sources are silent or differ, the choice made

- CP_ACP on the console is unknown: a byte is the unit of the same value (any360::sys's RtlMultiByteToUnicodeN). CP_OEMCP,
  1252 and every other code page are refused (ERROR_INVALID_PARAMETER). MB_COMPOSITE, MB_USEGLYPHCHARS and
  WC_COMPOSITECHECK are refused (ERROR_INVALID_FLAGS).
- MultiByteToWideChar with a short buffer writes nothing; WideCharToMultiByte writes what fits (whole characters in
  UTF-8). A negative length other than -1 is ERROR_INVALID_PARAMETER.
- wsprintf stores at most 1023 characters (the page says a 1,024-byte buffer, for the A form); "(null)" for a null %s;
  %p is 8 upper-case hex digits; flags `+`, space and `*` are not part of its grammar; a null buffer or format returns 0.
- IsBadReadPtr / IsBadWritePtr see only memory `MemoryManager` manages: an address outside its heaps (a title image or
  stack owned by another runtime) reads as bad.
- LMEM_MOVEABLE is refused with ERROR_NOT_SUPPORTED (no LocalLock is exported by xam). LocalFree of an unknown handle
  is ERROR_INVALID_HANDLE; a large block is recognised only by being a page-aligned allocation.
- Local time follows the console's zone settings of `config.h` (bias and standard bias, UTC as they start), with no
  daylight saving. The bench file's local-time rows measured the earlier host-zone lookup.
- _scprintf / _scwprintf / _vscprintf count with any360::sys's CRT dialect; errno is not set.
- KeReleaseMutant by a non-owner raises on NT; here nothing changes and a line is logged. No wait reports
  STATUS_ABANDONED after an abandoned release. Increment and Wait are ignored.
- NtQueryTimer's remaining time is negative once the timer expired; error statuses (invalid handle, type mismatch,
  null pointer) are NT's usual ones.

- One U+FFFD for each maximal subpart of an ill-formed sequence is the Unicode standard's practice, not stated by the
  MultiByteToWideChar page. That page also says Windows XP dropped illegal sequences and older systems passed lone
  surrogates through; which of these the console's (of that era) does is unknown.
- `%I64` and `%I` with 64 are not in the wsprintf page (it has `Ix` / `IX` only).
- NtQueryTimer's remaining time of a timer never armed, or cancelled, has no meaning (it is computed from whatever
  due time the object holds).
- The hybrid bindings (`gen_host_binding.py`): IsBad*Ptr and Local* follow the memory group, NtQueryTimer and
  NtQueryIoCompletion the objects group with their handle's route.

## Left out

- KeSetTimer, KeSetTimerEx: a non-null DPC cannot be queued by the object manager's timers.
- Ke*DeviceQueue (6), KeInitializeQueue / Insert / Remove / Rundown: the console's structure layouts are not sourced.
- GetTimeZoneInformation: daylight saving transition rules and the console's zone settings are not sourced.
- ExQueryPoolBlockSize: never documented (MS), unimplemented in ReactOS.
- RtlUnicodeToUtf8(Size), RtlCompareUtf8ToUnicode, RtlCompareUnicodeStringN, XamBase64Decode, XMemAlloc / Free / Size,
  XGetOverlappedResult: no readable source for the arguments.
- SetUnhandledExceptionFilter, RaiseException, DebugBreak, RtlRaiseStatus, RtlAssert: need guest exception dispatch.

## Measurement

`sys_misc_calls_bench`, 9 repeats, fastest run; raw output in `sys_abi_bench_run1.txt`. The reference is a stub, so the
speed column compares doing the work with not doing it: none of these is at 100x and no limit proof was made. The
formatting counts (_scprintf, _scwprintf, _vscprintf) go through `format.cpp`, which builds the string on the host.
LocalFree's row includes the allocation of the block it frees,
and KeCancelTimer's the arming of the timer it cancels (on both sides).

## Changes after review

- IsBadReadPtr / IsBadWritePtr: the title's image (load address and size of its XEX2 security information) reads as
  readable and its writable PE sections as writable; memory the layer knows nothing about gets no answer (r3 left as
  the reference's stub left it) and one log line. Both stay stubs.
- wsprintf takes %I32 as the default size. Microsoft's wsprintf page lists neither I32 nor I64; a lone I is read as the
  console's 32-bit pointer size.
- The XEX2 offsets the image range is read with (security info at header +0x10; image size +4, load address +0x110)
  are those of the ReXGlue SDK's `rex/system/util/xex2_info.h`. Not run against a loaded title.
- The XAM date and time strings follow the console's zone too (they used the host's).
