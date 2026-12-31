# 30 system calls: hashes, array helpers, strings, object queries, XMem

15 crypt calls and 15 rtl, io and memory calls, none imported by a known title. Nothing here was checked on a console.

## Sources

Crypt: FIPS 180-4, RFC 2104/2202 and https://github.com/emoose/ExCrypt (src/excrypt_sha2.c, excrypt_md5.c,
excrypt_bn.c).

`ExCryptHmacMd5Final` feeds 0x14 bytes of the 16-byte inner digest to the outer hash, and the one-call `ExCryptHmacMd5`
goes through it. `XeCryptHmacMd5Final` is `stub` for that reason. The same doubt holds for `XeCryptHmacMd5`, already
native before this change: it feeds 16; its result is unchanged, no console answer is at hand.

The other 15 calls, checked against public documents:

Keys: NXDK = https://raw.githubusercontent.com/XboxDev/nxdk/master/lib/xboxkrnl/xboxkrnl.h (original Xbox, not 360).
ROS = https://raw.githubusercontent.com/reactos/reactos/master/ (Windows NT reimplementation).
MS = https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ (Windows NT).
XEN = https://raw.githubusercontent.com/xenia-project/xenia/master/src/xenia/kernel/ (Xbox 360 emulator).
No Microsoft Xbox 360 document was found for any of the 15.

- RtlAnsiStringToUnicodeString: ROS sdk/lib/rtl/unicode.c (same function); MS wdm/nf-wdm-rtlansistringtounicodestring; NXDK (3 params). MATCHES. Edges only: odd MaximumLength == length+1 overflows here, not in ROS; on STATUS_NO_MEMORY ROS has already written Length/MaximumLength, this code writes nothing.
- RtlAppendStringToString: ROS unicode.c; NXDK (2 params). MATCHES.
- RtlAppendUnicodeStringToString: ROS unicode.c; MS wdm/nf-wdm-rtlappendunicodestringtostring; NXDK. MATCHES (terminator condition differs only for odd MaximumLength).
- RtlAppendUnicodeToString: ROS unicode.c; MS wdm/nf-wdm-rtlappendunicodetostring; NXDK. MATCHES (ROS truncates an over-long source's length in RtlInitUnicodeString; this code answers BUFFER_TOO_SMALL).
- RtlCompareUnicodeString: ROS unicode.c; https://raw.githubusercontent.com/wine-mirror/wine/master/dlls/ntdll/locale.c (RtlCompareUnicodeStrings); MS wdm/nf-wdm-rtlcompareunicodestring; NXDK. Signature and sign MATCH. Value for equal prefix: here and Wine = difference in characters, ROS = difference in bytes (s1->Length - s2->Length). Sources disagree.
- RtlCreateUnicodeString: ROS unicode.c; MS ntifs/nf-ntifs-rtlcreateunicodestring; NXDK. MATCHES.
- RtlMultiByteToUnicodeSize: MS ntifs/nf-ntifs-rtlmultibytetounicodesize; NXDK. MATCHES (3 params, STATUS_SUCCESS); 2 x length assumes a single-byte code page.
- RtlUnicodeToMultiByteSize: MS ntifs/nf-ntifs-rtlunicodetomultibytesize; NXDK. MATCHES, same single-byte assumption.
- RtlSetLastError: XEN xboxkrnl/xboxkrnl_threading.cc, comment "RtlSetLastError:" (360 disassembly); Win32 analogue https://learn.microsoft.com/en-us/windows/win32/api/errhandlingapi/nf-errhandlingapi-setlasterror (1 param, no return). DIFFERS: XEN stores at KTHREAD+0x160 only when lwz 0x150(r13) == 0; the adapter (exports.cpp:310, win32.cpp:15) does not test r13+0x150.
- NtQuerySemaphore: NXDK (2 params, {CurrentCount, MaximumCount}); ROS ntoskrnl/ex/sem.c (NT form has class, length, return length). MATCHES NXDK. Type-mismatch/invalid-handle codes not stated by either.
- NtQueryMutant: NXDK (2 params, {LONG CurrentCount; UCHAR OwnedByCaller; UCHAR AbandonedState}); ROS ntoskrnl/ex/mutant.c (NT 5-param form). MATCHES NXDK.
- NtDeleteFile: NXDK (1 param); ROS ntoskrnl/io/iomgr/file.c; MS ntifs/nf-ntifs-zwdeletefile. Signature MATCHES. NAME_NOT_FOUND, PATH_NOT_FOUND, INVALID_PARAMETER listed by MS; DIRECTORY_NOT_EMPTY, CANNOT_DELETE, ACCESS_DENIED: no source read confirms them for this call.
- XMemCpy: NO SOURCE for the contract (params, return). Only the name: XEN xam/xam_table.inc (ordinal 0x468, in xam).
- XMemCpyStreaming: NO SOURCE for the contract. Name only: XEN xam/xam_table.inc (0x469).
- XMemSet: NO SOURCE for the contract. Name only: XEN xam/xam_table.inc (0x438).

## Measured, 2026-12-31 (lot G, one run each)

`sys_crypt_more_bench 9` and `sys_rtl_mem_io_bench 9`. The reference stubs these calls (it returns at once), so its
times are no work, not the same work. `NtDeleteFile` allocates 992 bytes in 15 allocations a call; the other calls
allocate nothing. Open: no 100x and no limit proof.
