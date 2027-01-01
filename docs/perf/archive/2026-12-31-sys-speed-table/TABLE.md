# System calls the titles import and any360::sys provides: time and state

Columns: ms/s, the median of the newest archived profiles of a title, the largest title shown; sites, static call sites in all titles; at the profile: negligible under 1 ms/s (0.1 % of a core), "not listed" when no report lists the call; changed since: the commits of its source file after the profiled version (filled for the calls to work on); ns, speed, bound: docs/perf/functions.json (through the PowerPC ABI, the slowest row).

| # | call | titles | sites | ms/s (title) | at the profile | changed since | ns | bound ns | speed | verdict | measure | archive |
|--:|---|--:|--:|---|---|---|--:|--:|--:|---|---|---|
| 1 | KeDelayExecutionThread | 14 | 16 | 66.262 (mirrorsedge) | to work on | scheduler.cpp: 19 commits since (8d948446d 6c37a07fb bb37c5188) | 179.8 | 173.99 |  | limit proven; profiled case not benched | indexed | 2026-12-14-fx-abi-open |
| 2 | NtWaitForSingleObjectEx | 14 | 85 | 48.520 (codbo) | to work on | objects.cpp: 8 commits since (330bc0b55 8d948446d 6518fbe36) | 60.1 |  | 4.3x | open; profiled case not benched | indexed | 2026-12-11-fx-kernel-rtl |
| 3 | RtlEnterCriticalSection | 14 | 4656 | 14.095 (farcry3) | to work on | threading.cpp: 1 commits since (cd189ff2d) | 4.4 |  | 1.3x | open; profiled case not benched | indexed | 2026-12-11-fx-kernel-rtl |
| 4 | RtlLeaveCriticalSection | 14 | 6790 | 12.752 (farcry3) | to work on | threading.cpp: 1 commits since (cd189ff2d) | 3.0 | 2.77 | 1.3x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 5 | NtYieldExecution | 8 | 12 | 12.512 (codbo) | to work on | scheduler.cpp: 8 commits since (8d948446d 6c37a07fb bb37c5188) | 190.4 |  | 1.0x | open; profiled case not benched | indexed | 2026-12-31-sys-speed-table |
| 6 | RtlTryEnterCriticalSection | 14 | 299 | 7.806 (farcry3) | to work on | threading.cpp: 1 commits since (cd189ff2d) | 4.1 |  | 1.1x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 7 | XMAEnableContext | 6 | 38 | 6.269 (simpsons) | to work on | no |  |  |  | no measure; profiled case not benched | benched, not indexed |  |
| 8 | KeWaitForMultipleObjects | 14 | 22 | 5.451 (sonic06) | to work on | objects.cpp: 3 commits since (330bc0b55 8d948446d 6518fbe36) |  |  |  | no measure; profiled case not benched | benched, not indexed |  |
| 9 | NtPulseEvent | 6 | 6 | 3.420 (codbo) | to work on | objects.cpp: 8 commits since (330bc0b55 8d948446d 6518fbe36) | 10.9 |  | 22.1x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 10 | KeWaitForSingleObject | 14 | 144 | 2.877 (simpsons) | to work on | objects.cpp: 3 commits since (330bc0b55 8d948446d 6518fbe36) | 37.1 |  | 7.0x | open; profiled case not benched | indexed | 2026-12-11-fx-kernel-rtl |
| 11 | NtSetEvent | 14 | 16 | 2.639 (farcry3) | to work on | objects.cpp: 2 commits since (330bc0b55 8d948446d) | 14.1 |  | 14.4x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 12 | NtReleaseSemaphore | 13 | 15 | 1.880 (splitsecond) | to work on | objects.cpp: 2 commits since (330bc0b55 8d948446d) |  |  |  | no measure | benched, not indexed |  |
| 13 | XamInputGetState | 14 | 17 | 1.858 (splitsecond) | to work on | xam.cpp: 4 commits since (e673d0982 8d948446d 6c37a07fb) | 44.1 | 26.04 |  | open | indexed | 2026-12-31-sys-speed-table |
| 14 | NetDll_recvfrom | 12 | 13 | 1.687 (codbo) | to work on | net.cpp: 7 commits since (348fd88bd 154ce45f7 8d948446d) | 4513.1 | 4398.98 | 0.1x | open | indexed, with other calls | 2026-12-14-fx-abi-open |
| 15 | XMADisableContext | 6 | 32 | 1.649 (farcry3) | to work on | no |  |  |  | no measure | benched, not indexed |  |
| 16 | MmAllocatePhysicalMemoryEx | 14 | 54 | 1.558 (farcry3) | to work on | memory.cpp: 1 commits since (8d948446d) | 68328.5 |  |  | open | indexed | 2026-12-31-sys-speed-table |
| 17 | KeGetCurrentProcessType | 14 | 472 | 1.442 (codbo) | to work on | threading.cpp: 4 commits since (cd189ff2d 6518fbe36 79478fde5) | 3.6 |  | 2.1x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 18 | NtWriteFile | 14 | 108 | 1.329 (gta4) | to work on | files.cpp: 3 commits since (6c37a07fb 91eb2e0bd 8c63bcb7b) |  |  |  | no measure | benched, not indexed |  |
| 19 | NtReadFile | 14 | 41 | 1.195 (farcry3) | to work on | files.cpp: 3 commits since (6c37a07fb 91eb2e0bd 8c63bcb7b) | 55334.5 |  | 0.5x | open; profiled case not benched | indexed, with other calls | 2026-12-12-fx-mounts-link-step |
| 20 | NtAllocateVirtualMemory | 14 | 231 | 1.192 (mirrorsedge) | to work on | memory.cpp: 7 commits since (8d948446d bb37c5188 79478fde5) |  |  |  | no measure | benched, not indexed |  |
| 21 | KeRaiseIrqlToDpcLevel | 11 | 1118 | 1.164 (mirrorsedge) | to work on | threading.cpp: 8 commits since (cd189ff2d 6518fbe36 79478fde5) | 3.2 | 2.57 | 1.5x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 22 | KeReleaseSpinLockFromRaisedIrql | 14 | 1393 | 1.105 (mirrorsedge) | to work on | threading.cpp: 8 commits since (cd189ff2d 6518fbe36 79478fde5) | 2.6 | 2.58 | 1.3x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 23 | KfLowerIrql | 11 | 1385 | 1.048 (mirrorsedge) | to work on | threading.cpp: 8 commits since (cd189ff2d 6518fbe36 79478fde5) | 2.6 | 2.58 | 2.2x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 24 | KeAcquireSpinLockAtRaisedIrql | 14 | 1126 | 1.019 (mirrorsedge) | to work on | threading.cpp: 8 commits since (cd189ff2d 6518fbe36 79478fde5) | 3.5 |  | 1.2x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 25 | XamInputSetState | 13 | 18 | 1.015 (codbo) | to work on | xam.cpp: 8 commits since (e673d0982 8d948446d 6c37a07fb) | 3.5 | 1.44 |  | open | indexed | 2026-12-31-sys-speed-table |
| 26 | KeTlsGetValue | 14 | 7881 | 1.007 (codbo) | to work on | threading.cpp: 4 commits since (cd189ff2d 6518fbe36 79478fde5) | 3.6 |  | 1.6x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 27 | XMAIsOutputBufferValid | 6 | 8 | 0.931 (farcry3) | negligible |  |  |  |  | no measure | benched, not indexed |  |
| 28 | KeSetBasePriorityThread | 14 | 50 | 0.918 (farcry3) | negligible |  | 11.2 |  |  | open | indexed | 2026-12-30-xnet-keys-lookup |
| 29 | XAudioSubmitRenderDriverFrame | 14 | 16 | 0.884 (farcry3) | negligible |  |  |  |  | no measure; profiled case not benched | benched, not indexed |  |
| 30 | KeSetEvent | 14 | 207 | 0.862 (sonic06) | negligible |  | 12.8 |  | 16.4x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 31 | XamInputGetCapabilities | 14 | 28 | 0.700 (codbo) | negligible |  | 7.3 | 1.44 |  | open | indexed | 2026-12-31-sys-speed-table |
| 32 | KfAcquireSpinLock | 14 | 154 | 0.340 (farcry3) | negligible |  | 5.1 |  | 1.4x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 33 | NetDll_select | 13 | 14 | 0.317 (tdu) | negligible |  | 1052.7 | 917.74 | 1.0x | open | indexed | 2026-12-14-fx-abi-open |
| 34 | NtWaitForMultipleObjectsEx | 13 | 14 | 0.309 (farcry3) | negligible |  |  |  |  | no measure; profiled case not benched | benched, not indexed |  |
| 35 | NtReleaseMutant | 13 | 15 | 0.218 (splitsecond) | negligible |  |  |  |  | no measure | benched, not indexed |  |
| 36 | XMAGetOutputBufferWriteOffset | 6 | 9 | 0.147 (simpsons) | negligible |  |  |  |  | no measure | benched, not indexed |  |
| 37 | KeQueryPerformanceFrequency | 14 | 58 | 0.110 (tdu) | negligible |  | 3.2 | 2.58 | 0.9x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 38 | XNotifyGetNext | 14 | 191 | 0.058 (splitsecond) | negligible |  | 6.6 | 1.39 | 4.2x | open | indexed | 2026-12-14-fx-abi-open |
| 39 | NtClearEvent | 13 | 15 | 0.058 (splitsecond) | negligible |  | 11.2 |  | 20.9x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 40 | NtCreateFile | 14 | 62 | 0.046 (mirrorsedge) | negligible |  | 55334.5 |  | 0.5x | open | indexed, with other calls | 2026-12-12-fx-mounts-link-step |
| 41 | KeTlsSetValue | 14 | 664 |  | negligible, not listed |  | 3.6 |  | 3.0x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 42 | XMsgStartIORequest | 14 | 582 |  | negligible, not listed |  | 28.2 |  | 3.6x | open | indexed | 2026-12-31-xsession-table |
| 43 | RtlInitializeCriticalSection | 14 | 535 |  | negligible, not listed |  | 3.2 | 2.58 | 1.3x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 44 | XamFree | 13 | 471 |  | negligible, not listed |  | 143.3 | 2.80 |  | open | indexed, with other calls | 2026-12-14-fx-abi-open |
| 45 | XamAlloc | 13 | 410 |  | negligible, not listed |  | 47.6 | 43.79 | 22.0x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 46 | RtlInitAnsiString | 14 | 327 |  | negligible, not listed |  | 5.7 |  | 1.3x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 47 | ObDereferenceObject | 14 | 314 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 48 | NtClose | 14 | 262 |  | negligible, not listed |  | 106804.4 | 1.40 |  | open | indexed, with other calls | 2026-12-14-fx-abi-open |
| 49 | RtlInitializeCriticalSectionAndSpinCount | 11 | 243 |  | negligible, not listed |  | 4.0 |  | 0.7x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 50 | XMsgInProcessCall | 14 | 228 |  | negligible, not listed |  | 2.0 | 1.39 | 2.9x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 51 | ExGetXConfigSetting | 14 | 211 |  | negligible, not listed |  | 4.0 |  | 1.5x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 52 | KfReleaseSpinLock | 14 | 177 |  | negligible, not listed |  | 3.0 | 2.57 | 1.9x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 53 | NtFreeVirtualMemory | 14 | 171 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 54 | XamSessionRefObjByHandle | 13 | 160 |  | negligible, not listed |  | 3.9 | 1.39 | 0.7x | open | indexed | 2026-12-14-fx-abi-open |
| 55 | ExRegisterTitleTerminateNotification | 13 | 136 |  | negligible, not listed |  | 19.8 |  |  | open | indexed | 2026-12-31-sys-speed-table |
| 56 | RtlCompareMemoryUlong | 14 | 133 |  | negligible, not listed |  | 6.3 | 1.39 | 1.0x | open | indexed | 2026-12-14-fx-abi-open |
| 57 | NtSetInformationFile | 14 | 131 |  | negligible, not listed |  | 107195.3 |  | 0.0x | open | indexed | 2026-12-30-win32-files-priority |
| 58 | KeBugCheck | 14 | 130 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 59 | MmGetPhysicalAddress | 14 | 123 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 60 | sprintf | 14 | 113 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 61 | NtOpenFile | 14 | 112 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 62 | RtlNtStatusToDosError | 14 | 112 |  | negligible, not listed |  | 5.4 |  | 1.8x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 63 | XNetLogonGetTitleID | 11 | 105 |  | negligible, not listed |  | 2.8 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 64 | ObReferenceObjectByHandle | 14 | 95 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 65 | XamGetSystemVersion | 14 | 91 |  | negligible, not listed |  | 2.0 | 1.39 | 1.2x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 66 | IoCompleteRequest | 7 | 87 |  | negligible, not listed |  | 12.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 67 | KeQuerySystemTime | 14 | 83 |  | negligible, not listed |  | 20.4 | 18.82 | 1.3x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 68 | RtlTimeFieldsToTime | 14 | 83 |  | negligible, not listed |  | 8.8 |  | 1.0x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 69 | KeBugCheckEx | 14 | 82 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 70 | MmFreePhysicalMemory | 14 | 80 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 71 | KeTlsAlloc | 14 | 74 |  | negligible, not listed |  | 4.4 |  | 5.2x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 72 | RtlTimeToTimeFields | 14 | 74 |  | negligible, not listed |  | 8.4 |  | 1.6x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 73 | XNetLogonGetMachineID | 6 | 64 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 74 | KeEnterCriticalRegion | 14 | 62 |  | negligible, not listed |  | 2.8 | 2.58 | 1.9x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 75 | KeLeaveCriticalRegion | 14 | 62 |  | negligible, not listed |  | 2.8 | 2.58 | 1.8x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 76 | RtlRaiseException | 14 | 62 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 77 | XamUserGetSigninState | 14 | 62 |  | negligible, not listed |  | 2.0 | 1.39 | 1.7x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 78 | XexGetProcedureAddress | 13 | 62 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 79 | DbgPrint | 14 | 61 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 80 | XeCryptSha | 10 | 60 |  | negligible, not listed |  | 111974.8 |  | 0.6x | open | indexed | 2026-11-21-sys-step12-resolve |
| 81 | KeResetEvent | 14 | 57 |  | negligible, not listed |  | 10.7 |  | 23.0x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 82 | NtQueryInformationFile | 14 | 57 |  | negligible, not listed |  | 72165.3 |  | 0.1x | open | indexed | 2026-12-30-win32-files-priority |
| 83 | NtQueryVirtualMemory | 14 | 55 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 84 | ExFreePool | 12 | 54 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 85 | NtQueryVolumeInformationFile | 14 | 53 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 86 | XamUserReadProfileSettings | 14 | 51 |  | negligible, not listed |  | 15.4 | 1.39 | 1.4x | open | indexed | 2026-12-14-fx-abi-open |
| 87 | XexCheckExecutablePrivilege | 14 | 51 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 88 | XamUserGetXUID | 13 | 50 |  | negligible, not listed |  | 2.7 | 1.39 | 1.6x | open | indexed | 2026-12-14-fx-abi-open |
| 89 | KeTlsFree | 14 | 49 |  | negligible, not listed |  | 4.0 |  | 21.9x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 90 | _snprintf | 6 | 49 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 91 | VdSetSystemCommandBufferGpuIdentifierAddress | 14 | 48 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 92 | XGetVideoMode | 14 | 48 |  | negligible, not listed |  | 3.3 | 2.45 | 65.4x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 93 | XGetGameRegion | 13 | 47 |  | negligible, not listed |  | 2.0 | 1.39 | 1.2x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 94 | VdGetCurrentDisplayInformation | 14 | 44 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 95 | NtCreateEvent | 14 | 43 |  | negligible, not listed |  | 72.0 |  | 7.4x | open | indexed, with other calls | 2026-12-11-fx-kernel-rtl |
| 96 | RtlCompareStringN | 7 | 43 |  | negligible, not listed |  | 5.9 |  | 1.0x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 97 | RtlUnwind | 14 | 42 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 98 | XamUserCheckPrivilege | 13 | 42 |  | negligible, not listed |  | 2.5 | 1.39 | 1.2x | open | indexed | 2026-12-14-fx-abi-open |
| 99 | XamVoiceClose | 13 | 42 |  | negligible, not listed |  | 2.0 | 1.39 | 1.2x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 100 | ExCreateThread | 14 | 40 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 101 | ObDeleteSymbolicLink | 12 | 40 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 102 | VdQueryVideoMode | 14 | 40 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 103 | XexGetModuleHandle | 13 | 40 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 104 | _vsnprintf | 14 | 40 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 105 | DbgBreakPoint | 13 | 39 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 106 | XMsgCancelIORequest | 13 | 38 |  | negligible, not listed |  | 2.2 | 1.39 | 1.8x | open | indexed | 2026-12-14-fx-abi-open |
| 107 | RtlImageXexHeaderField | 14 | 37 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 108 | ExTerminateThread | 14 | 34 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 109 | VdShutdownEngines | 14 | 33 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 110 | VdRetrainEDRAM | 14 | 32 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 111 | VdSetGraphicsInterruptCallback | 14 | 32 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 112 | XamLoaderTerminateTitle | 14 | 32 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 113 | MmQueryAddressProtect | 14 | 31 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 114 | XAudioUnregisterRenderDriverClient | 14 | 30 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 115 | XamNotifyCreateListener | 14 | 29 |  | negligible, not listed |  | 78.8 | 15.89 | 7.2x | open | indexed | 2026-12-14-fx-abi-open |
| 116 | XMACreateContext | 14 | 28 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 117 | XMAReleaseContext | 14 | 28 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 118 | XMsgStartIORequestEx | 14 | 28 |  | negligible, not listed |  | 2.2 | 1.39 | 45.8x | open | indexed | 2026-12-14-fx-abi-open |
| 119 | XamVoiceSubmitPacket | 13 | 28 |  | negligible, not listed |  | 2.0 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 120 | NtFlushBuffersFile | 14 | 27 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 121 | XamCreateEnumeratorHandle | 12 | 27 |  | negligible, not listed |  | 2.0 | 1.39 | 1.1x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 122 | XamLoaderSetLaunchData | 8 | 27 |  | negligible, not listed |  | 5.8 | 1.44 |  | open | indexed | 2026-12-31-sys-speed-table |
| 123 | XamGetPrivateEnumStructureFromHandle | 13 | 26 |  | negligible, not listed |  | 4.0 | 1.44 |  | open | indexed | 2026-12-31-sys-speed-table |
| 124 | XamUserAreUsersFriends | 13 | 26 |  | negligible, not listed |  | 3.8 | 1.39 | 1.1x | open | indexed | 2026-12-14-fx-abi-open |
| 125 | NtDeviceIoControlFile | 9 | 25 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 126 | ObCreateSymbolicLink | 12 | 25 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 127 | XMsgSystemProcessCall | 3 | 25 |  | negligible, not listed |  | 2.2 | 1.39 | 2.9x | open | indexed | 2026-12-14-fx-abi-open |
| 128 | IoSetShareAccess | 7 | 24 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 129 | XAudioGetSpeakerConfig | 7 | 24 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 130 | XGetLanguage | 14 | 23 |  | negligible, not listed |  | 2.0 | 1.39 | 1.2x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 131 | XamUserGetOnlineCountryFromXUID | 8 | 23 |  | negligible, not listed |  | 2.2 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 132 | KeReleaseSemaphore | 10 | 22 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 133 | VdGetCurrentDisplayGamma | 14 | 22 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 134 | RtlFillMemoryUlong | 14 | 21 |  | negligible, not listed |  | 6.6 |  | 0.7x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 135 | VdEnableDisableClockGating | 14 | 21 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 136 | VdPersistDisplay | 14 | 21 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 137 | XeCryptBnQw_SwapDwQwLeBe | 1 | 21 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 138 | KeUnlockL2 | 14 | 20 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 139 | RtlCaptureContext | 13 | 20 |  | negligible, not listed |  | 348.9 |  | 0.1x | open | indexed | 2026-12-31-sys-speed-table |
| 140 | XamUserCreateStatsEnumerator | 9 | 20 |  | negligible, not listed |  | 1.8 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 141 | RtlUnicodeToMultiByteN | 14 | 19 |  | negligible, not listed |  | 8.8 |  | 0.8x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 142 | XamEnumerate | 14 | 19 |  | negligible, not listed |  | 6.0 | 1.44 |  | open | indexed | 2026-12-31-sys-speed-table |
| 143 | NtQueryFullAttributesFile | 13 | 18 |  | negligible, not listed |  | 5757.3 | 5626.00 | 0.3x | open | indexed | 2026-12-30-win32-files-priority |
| 144 | VdCallGraphicsNotificationRoutines | 14 | 18 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 145 | VdInitializeEngines | 14 | 18 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 146 | XMASetOutputBufferValid | 6 | 18 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 147 | ExAllocatePoolTypeWithTag | 7 | 17 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 148 | KeLockL2 | 14 | 17 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 149 | XamContentClose | 14 | 17 |  | negligible, not listed |  | 5543.9 | 19376.12 |  | open | indexed, with other calls | 2026-12-31-sys-speed-table |
| 150 | XamGetExecutionId | 14 | 17 |  | negligible, not listed |  | 3.3 | 1.44 |  | open | indexed | 2026-12-31-sys-speed-table |
| 151 | IoCheckShareAccess | 7 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 152 | IoRemoveShareAccess | 7 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 153 | KeSetAffinityThread | 14 | 16 |  | negligible, not listed |  | 388.3 | 377.80 |  | limit proven | indexed | 2026-12-10-cpu-hooks-limits |
| 154 | KiApcNormalRoutineNop | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 155 | NtResumeThread | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 156 | ObIsTitleObject | 7 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 157 | RtlMultiByteToUnicodeN | 14 | 16 |  | negligible, not listed |  | 7.2 |  | 0.8x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 158 | RtlUpcaseUnicodeChar | 7 | 16 |  | negligible, not listed |  | 3.2 | 2.61 |  | open (stub original) | indexed | 2026-12-11-fx-kernel-rtl |
| 159 | VdEnableRingBufferRPtrWriteBack | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 160 | VdGetSystemCommandBuffer | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 161 | VdInitializeRingBuffer | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 162 | VdInitializeScalerCommandBuffer | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 163 | VdIsHSIOTrainingSucceeded | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 164 | VdQueryVideoFlags | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 165 | VdRetrainEDRAMWorker | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 166 | VdSetDisplayMode | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 167 | VdSwap | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 168 | XAudioGetVoiceCategoryVolume | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 169 | XAudioRegisterRenderDriverClient | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 170 | XamContentCreateEnumerator | 14 | 16 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 171 | XamContentCreateEx | 14 | 16 |  | negligible, not listed |  | 5543.9 | 19376.12 |  | limit proven | indexed | 2026-12-31-sys-speed-table |
| 172 | XamContentGetDeviceState | 12 | 16 |  | negligible, not listed |  | 2.3 | 1.39 | 1.1x | open | indexed | 2026-12-14-fx-abi-open |
| 173 | XamReadTileToTexture | 7 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 174 | swprintf | 2 | 16 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 175 | InterlockedPopEntrySList | 2 | 15 |  | negligible, not listed |  | 8.5 |  | 0.9x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 176 | NetDll_WSAStartup | 14 | 15 |  | negligible, not listed |  | 9.2 | 1.39 | 4.2x | open | indexed | 2026-12-14-fx-abi-open |
| 177 | NtCreateMutant | 13 | 15 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 178 | NtCreateSemaphore | 13 | 15 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 179 | NtDuplicateObject | 14 | 15 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 180 | XamShowDeviceSelectorUI | 14 | 15 |  | negligible, not listed |  | 21.8 | 17.00 | 11.3x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 181 | XamShowSigninUI | 14 | 15 |  | negligible, not listed |  | 4.1 | 1.39 | 1449254.9x | 100x | indexed | 2026-12-14-fx-abi-open |
| 182 | ExReleaseReadWriteLock | 1 | 14 |  | negligible, not listed |  | 5.5 |  | 1.8x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 183 | HalReturnToFirmware | 14 | 14 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 184 | IoDismountVolume | 6 | 14 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 185 | NetDll_WSACleanup | 13 | 14 |  | negligible, not listed |  | 9.2 | 1.39 | 4.2x | open | indexed, with other calls | 2026-12-14-fx-abi-open |
| 186 | NetDll_WSAGetLastError | 13 | 14 |  | negligible, not listed |  | 2.2 | 1.39 | 2.2x | open | indexed | 2026-12-14-fx-abi-open |
| 187 | NetDll_XNetGetTitleXnAddr | 13 | 14 |  | negligible, not listed |  | 2.9 | 1.39 | 1.1x | open | indexed | 2026-12-30-xnet-keys |
| 188 | NetDll_XNetQosListen | 13 | 14 |  | negligible, not listed |  | 2.0 | 1.39 | 0.9x | open | indexed | 2026-12-30-xnet-keys |
| 189 | NetDll_XNetQosRelease | 13 | 14 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 190 | NetDll_XNetStartup | 13 | 14 |  | negligible, not listed |  | 11.0 | 1.39 | 1.4x | open | indexed | 2026-12-30-xnet-keys |
| 191 | NetDll_XNetXnAddrToInAddr | 13 | 14 |  | negligible, not listed |  | 3.1 | 1.39 | 0.5x | open (differs) | indexed | 2026-12-30-xnet-keys |
| 192 | NetDll_bind | 13 | 14 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 193 | NetDll_closesocket | 13 | 14 |  | negligible, not listed |  | 10567.5 | 10427.62 | 1.0x | open | indexed, with other calls | 2026-12-14-fx-abi-open |
| 194 | NetDll_connect | 13 | 14 |  | negligible, not listed |  | 1954.5 | 1929.45 | 0.0x | open (differs) | indexed | 2026-12-14-fx-abi-open |
| 195 | NetDll_ioctlsocket | 13 | 14 |  | negligible, not listed |  | 391.0 | 376.08 | 1.0x | open | indexed | 2026-12-14-fx-abi-open |
| 196 | NetDll_recv | 13 | 14 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 197 | NetDll_send | 13 | 14 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 198 | NetDll_setsockopt | 13 | 14 |  | negligible, not listed |  | 359.5 | 348.30 | 1.0x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 199 | NetDll_socket | 13 | 14 |  | negligible, not listed |  | 10567.5 | 10427.62 | 1.0x | open | indexed | 2026-12-14-fx-abi-open |
| 200 | NtCancelTimer | 13 | 14 |  | negligible, not listed |  | 5.1 | 1.39 | 1.1x | open | indexed | 2026-12-14-fx-abi-open |
| 201 | NtCreateTimer | 13 | 14 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 202 | NtSetTimerEx | 13 | 14 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 203 | XamLoaderLaunchTitle | 13 | 14 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 204 | XamSessionCreateHandle | 13 | 14 |  | negligible, not listed |  | 52.6 | 14.36 | 0.4x | open (differs) | indexed | 2026-12-14-fx-abi-open |
| 205 | XamShowGamerCardUIForXUID | 13 | 14 |  | negligible, not listed |  | 4.4 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 206 | XamShowMessageBoxUIEx | 14 | 14 |  | negligible, not listed |  | 3.7 | 1.39 | 0.9x | open | indexed | 2026-12-14-fx-abi-open |
| 207 | XamUserGetName | 13 | 14 |  | negligible, not listed |  | 4.8 | 1.39 | 1.5x | open | indexed | 2026-12-14-fx-abi-open |
| 208 | XamVoiceCreate | 13 | 14 |  | negligible, not listed |  | 2.3 | 1.39 | 1.0x | open | indexed | 2026-12-14-fx-abi-open |
| 209 | XamVoiceHeadsetPresent | 13 | 14 |  | negligible, not listed |  | 1.8 | 1.39 | 1.2x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 210 | NetDll_XNetGetConnectStatus | 12 | 13 |  | negligible, not listed |  | 10.2 | 1.39 |  | open (stub original) | indexed | 2026-12-30-xnet-keys |
| 211 | NetDll_XNetQosLookup | 12 | 13 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 212 | NetDll_sendto | 12 | 13 |  | negligible, not listed |  | 4513.1 | 4398.98 | 0.1x | open (differs) | indexed | 2026-12-14-fx-abi-open |
| 213 | ObReferenceObject | 8 | 13 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 214 | RtlInitUnicodeString | 10 | 13 |  | negligible, not listed |  | 4.8 |  | 2.7x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 215 | XGetAVPack | 13 | 13 |  | negligible, not listed |  | 2.0 | 1.39 | 2.1x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 216 | XMAIsInputBuffer0Valid | 6 | 13 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 217 | XMAIsInputBuffer1Valid | 6 | 13 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 218 | XNotifyPositionUI | 5 | 13 |  | negligible, not listed |  | 2.0 | 1.39 | 1.2x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 219 | XamShowDirtyDiscErrorUI | 12 | 13 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 220 | XexLoadImage | 8 | 13 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 221 | ExAcquireReadWriteLockShared | 1 | 12 |  | negligible, not listed |  | 5.9 |  | 1.6x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 222 | NetDll_XNetCleanup | 11 | 12 |  | negligible, not listed |  | 11.0 | 1.39 | 1.4x | open | indexed, with other calls | 2026-12-30-xnet-keys |
| 223 | NetDll_XNetConnect | 11 | 12 |  | negligible, not listed |  | 10.2 | 1.39 |  | open (stub original) | indexed | 2026-12-30-xnet-keys |
| 224 | NetDll_XNetGetEthernetLinkStatus | 11 | 12 |  | negligible, not listed |  | 1.6 | 1.39 | 1.1x | limit proven | indexed | 2026-12-30-xnet-keys |
| 225 | NetDll_XNetServerToInAddr | 11 | 12 |  | negligible, not listed |  | 1.6 | 1.39 |  | open (stub original) | indexed | 2026-12-30-xnet-keys |
| 226 | NetDll_accept | 11 | 12 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 227 | NetDll_getsockname | 11 | 12 |  | negligible, not listed |  | 1019.5 | 1003.55 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 228 | NetDll_inet_addr | 12 | 12 |  | negligible, not listed |  | 8.6 | 1.39 | 3.1x | open | indexed | 2026-12-14-fx-abi-open |
| 229 | NetDll_shutdown | 11 | 12 |  | negligible, not listed |  | 382.5 | 377.15 | 1.0x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 230 | XAudioGetVoiceCategoryVolumeChangeMask | 11 | 12 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 231 | XamContentGetDeviceData | 11 | 12 |  | negligible, not listed |  | 32.8 | 24.18 | 0.2x | open (differs) | indexed | 2026-12-14-fx-abi-open |
| 232 | XamInputGetKeystrokeEx | 8 | 12 |  | negligible, not listed |  | 37.4 | 26.04 |  | limit proven | indexed | 2026-12-31-sys-speed-table |
| 233 | XamLoaderGetLaunchData | 8 | 12 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 234 | KeEnableFpuExceptions | 10 | 11 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 235 | KeInitializeSemaphore | 10 | 11 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 236 | KeResumeThread | 10 | 11 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 237 | NetDll_XNetRandom | 10 | 11 |  | negligible, not listed |  | 7.5 | 1.39 | 0.4x | open (differs) | indexed | 2026-12-30-xnet-keys |
| 238 | NetDll_XNetRegisterKey | 10 | 11 |  | negligible, not listed |  | 19.6 | 1.39 |  | open (stub original) | indexed | 2026-12-30-xnet-keys |
| 239 | NetDll_XNetUnregisterKey | 10 | 11 |  | negligible, not listed |  | 19.6 | 1.39 |  | open | indexed, with other calls | 2026-12-30-xnet-keys |
| 240 | NetDll_listen | 11 | 11 |  | negligible, not listed |  | 33.3 | 23.54 | 1.1x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 241 | NtSuspendThread | 11 | 11 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 242 | XamShowFriendsUI | 10 | 11 |  | negligible, not listed |  | 4.5 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 243 | XamShowKeyboardUI | 10 | 11 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 244 | XamShowMarketplaceUI | 10 | 11 |  | negligible, not listed |  | 4.1 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 245 | XamTaskSchedule | 10 | 11 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 246 | XamUserCreateAchievementEnumerator | 10 | 11 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 247 | XamUserGetMembershipTierFromXUID | 8 | 11 |  | negligible, not listed |  | 2.0 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 248 | MmQueryAllocationSize | 9 | 10 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 249 | MmQueryStatistics | 8 | 10 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 250 | NetDll_WSAGetOverlappedResult | 9 | 10 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 251 | NetDll_WSARecvFrom | 9 | 10 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 252 | NetDll_XNetCreateKey | 9 | 10 |  | negligible, not listed |  | 9.3 | 1.39 |  | open (stub original) | indexed | 2026-12-30-xnet-keys |
| 253 | NetDll___WSAFDIsSet | 10 | 10 |  | negligible, not listed |  | 2.4 | 1.39 | 1.0x | open | indexed | 2026-12-14-fx-abi-open |
| 254 | NetDll_getsockopt | 9 | 10 |  | negligible, not listed |  | 12.7 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 255 | NtQueryDirectoryFile | 14 | 10 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 256 | StfsControlDevice | 9 | 10 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 257 | XMASetOutputBufferReadOffset | 6 | 10 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 258 | XamContentDelete | 9 | 10 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 259 | XamContentGetCreator | 10 | 10 |  | negligible, not listed |  | 5202.0 | 19376.12 |  | limit proven | indexed | 2026-12-31-sys-speed-table |
| 260 | XamShowMessageBoxUI | 9 | 10 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 261 | XamUserGetSigninInfo | 9 | 10 |  | negligible, not listed |  | 5.1 | 1.39 | 1.5x | open | indexed | 2026-12-14-fx-abi-open |
| 262 | XexUnloadImage | 8 | 10 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 263 | _snwprintf | 2 | 10 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 264 | InterlockedFlushSList | 2 | 9 |  | negligible, not listed |  | 5.0 |  | 1.2x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 265 | IoDismountVolumeByFileHandle | 8 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 266 | MmSetAddressProtect | 9 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 267 | NetDll_WSACloseEvent | 8 | 9 |  | negligible, not listed |  | 89.8 | 14.36 | 75.4x | open | indexed, with other calls | 2026-12-14-fx-abi-open |
| 268 | NetDll_WSACreateEvent | 8 | 9 |  | negligible, not listed |  | 89.8 | 14.36 | 75.4x | open | indexed | 2026-12-14-fx-abi-open |
| 269 | NetDll_WSAWaitForMultipleEvents | 8 | 9 |  | negligible, not listed |  | 86.1 | 7.18 | 6.2x | open | indexed | 2026-12-14-fx-abi-open |
| 270 | NetDll_XNetDnsLookup | 8 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 271 | NetDll_XNetDnsRelease | 8 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 272 | NetDll_XNetUnregisterInAddr | 9 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 273 | ObOpenObjectByName | 3 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 274 | RtlFreeAnsiString | 9 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 275 | RtlUnicodeStringToAnsiString | 9 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 276 | XMAGetOutputBufferReadOffset | 6 | 9 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 277 | XMASetInputBuffer1Valid | 6 | 9 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 278 | XamShowPlayerReviewUI | 8 | 9 |  | negligible, not listed |  | 4.4 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 279 | XamTaskCloseHandle | 8 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 280 | XamTaskShouldExit | 8 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 281 | XamUserWriteProfileSettings | 9 | 9 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 282 | XeKeysConsolePrivateKeySign | 8 | 9 |  | negligible, not listed |  | 559.2 |  | 0.0x | open | indexed | 2026-12-31-sys-speed-table |
| 283 | XeKeysConsoleSignatureVerification | 8 | 9 |  | negligible, not listed |  | 555.5 |  | 0.0x | open | indexed | 2026-12-31-sys-speed-table |
| 284 | ExAllocatePoolWithTag | 5 | 8 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 285 | IoCreateDevice | 7 | 8 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 286 | IoDeleteDevice | 7 | 8 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 287 | KeQueryBasePriorityThread | 7 | 8 |  | negligible, not listed |  | 10.8 |  |  | open | indexed | 2026-12-30-xnet-keys-lookup |
| 288 | KeTryToAcquireSpinLockAtRaisedIrql | 5 | 8 |  | negligible, not listed |  | 3.6 |  | 1.1x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 289 | NetDll_WSAResetEvent | 7 | 8 |  | negligible, not listed |  | 10.6 | 7.18 | 21.7x | limit proven | indexed | 2026-12-14-fx-abi-open |
| 290 | NetDll_XNetInAddrToXnAddr | 8 | 8 |  | negligible, not listed |  | 3.5 | 1.39 | 0.5x | open (differs) | indexed | 2026-12-30-xnet-keys |
| 291 | NetDll_XNetQosServiceLookup | 7 | 8 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 292 | NetDll_getpeername | 7 | 8 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 293 | XMAInitializeContext | 6 | 8 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 294 | XMASetInputBuffer0Valid | 6 | 8 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 295 | XamLoaderGetLaunchDataSize | 6 | 8 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 296 | XamParseGamerTileKey | 7 | 8 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 297 | FscSetCacheElementCount | 7 | 7 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 298 | NetDll_WSARecv | 6 | 7 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 299 | NetDll_WSASendTo | 7 | 7 |  | negligible, not listed |  | 6961.8 |  |  | open | indexed | 2026-12-31-sys-speed-table |
| 300 | NetDll_XNetInAddrToString | 7 | 7 |  | negligible, not listed |  | 7.2 | 1.39 | 0.5x | open (differs) | indexed | 2026-12-30-xnet-keys |
| 301 | XMASetInputBufferReadOffset | 4 | 7 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 302 | XamContentFlush | 6 | 7 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 303 | XamContentSetThumbnail | 6 | 7 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 304 | XexGetModuleSection | 7 | 7 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 305 | ExAllocatePool | 6 | 6 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 306 | NetDll_WSASetEvent | 5 | 6 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 307 | NetDll_XNetXnAddrToMachineId | 6 | 6 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 308 | NtProtectVirtualMemory | 4 | 6 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 309 | Refresh | 3 | 6 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 310 | VdGetGraphicsAsicID | 1 | 6 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 311 | XUsbcamSetConfig | 1 | 6 |  | negligible, not listed |  | 90.0 |  |  | open | indexed | 2026-12-31-sys-speed-table |
| 312 | XamContentResolve | 3 | 6 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 313 | XamShowAchievementsUI | 6 | 6 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 314 | XamShowFriendRequestUI | 6 | 6 |  | negligible, not listed |  | 4.1 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 315 | XamShowGameInviteUI | 6 | 6 |  | negligible, not listed |  | 4.2 | 1.39 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 316 | XamShowMessagesUI | 5 | 6 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 317 | vswprintf | 4 | 6 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 318 | KeInitializeApc | 2 | 5 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 319 | KeInsertQueueApc | 2 | 5 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 320 | KeSetDisableBoostThread | 5 | 5 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 321 | RtlComputeCrc32 | 1 | 5 |  | negligible, not listed |  | 17.3 |  | 23.2x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 322 | XMASetInputBuffer0 | 3 | 5 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 323 | XMASetInputBuffer1 | 3 | 5 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 324 | KeInitializeDpc | 3 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 325 | KeSetCurrentStackPointers | 2 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 326 | MmMapIoSpace | 3 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 327 | NetDll_WSAEventSelect | 4 | 4 |  | negligible, not listed |  | 85.4 |  |  | open (stub original) | indexed | 2026-12-31-wsa-event-select |
| 328 | NetDll_WSASend | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 329 | NetDll_WSASetLastError | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 330 | NetDll_XNetGetDebugXnAddr | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 331 | NetDll_XnpLogonGetStatus | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 332 | NtQueueApcThread | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 333 | NtSignalAndWaitForSingleObjectEx | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 334 | ObLookupThreadByThreadId | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 335 | ObOpenObjectByPointer | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 336 | RmcDeviceRequest | 1 | 4 |  | negligible, not listed |  | 2.1 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 337 | StfsCreateDevice | 9 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 338 | XamContentGetLicenseMask | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 339 | XamContentGetThumbnail | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 340 | XamContentLaunchImage | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 341 | XamShowMarketplaceDownloadItemsUI | 3 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 342 | XamShowMessageComposeUI | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 343 | XamShowPlayersUI | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 344 | XamWriteGamerTile | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 345 | XeCryptShaFinal | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 346 | XeCryptShaInit | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 347 | XeCryptShaUpdate | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 348 | vsprintf | 4 | 4 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 349 | FscGetCacheElementCount | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 350 | KeInsertQueueDpc | 2 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 351 | MicDeviceRequest | 1 | 3 |  | negligible, not listed |  | 3.1 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 352 | MmAllocatePhysicalMemory | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 353 | NetDll_WSACancelOverlappedIO | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 354 | NetDll_XNetGetBroadcastVersionStatus | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 355 | NetDll_XNetGetOpt | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 356 | NetDll_XNetInAddrToServer | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 357 | NetDll_XNetQosGetListenStats | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 358 | NetDll_XNetTsAddrToInAddr | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 359 | NtWriteFileGather | 2 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 360 | RtlCompareMemory | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 361 | VdQuerySystemCommandBuffer | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 362 | VdSetSystemCommandBuffer | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 363 | XAudioQueryDriverPerformance | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 364 | XamContentCreateDeviceEnumerator | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 365 | XamContentGetDeviceName | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 366 | XamContentInstall | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 367 | XamShowQuickChatUI | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 368 | XamShowSigninUIp | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 369 | XamShowVoiceMailUI | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 370 | XamUserGetDeviceContext | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 371 | XamVoiceIsActiveProcess | 1 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 372 | XeCryptRandom | 1 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 373 | XeKeysGetKey | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 374 | XexLoadImageHeaders | 3 | 3 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 375 | ExAcquireReadWriteLockExclusive | 1 | 2 |  | negligible, not listed |  | 5.9 |  | 1.6x | open | indexed | 2026-12-11-fx-kernel-rtl |
| 376 | ExInitializeReadWriteLock | 1 | 2 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 377 | KePulseEvent | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 378 | KeSetCurrentProcessType | 1 | 2 |  | negligible, not listed |  | 3.0 | 2.57 | 2.5x | limit proven | indexed | 2026-12-11-fx-kernel-rtl |
| 379 | MmCreateKernelStack | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 380 | MmDeleteKernelStack | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 381 | NetDll_XNetSetSystemLinkPort | 2 | 2 |  | negligible, not listed |  | 2.0 |  | 1.2x | open | indexed | 2026-12-31-sys-speed-table |
| 382 | NtCreateIoCompletion | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 383 | NtReadFileScatter | 10 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 384 | NtRemoveIoCompletion | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 385 | NtSetIoCompletion | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 386 | VdSetDisplayModeOverride | 1 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 387 | XMABlockWhileInUse | 1 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 388 | XMAGetInputBufferReadOffset | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 389 | XMASetLoopData | 1 | 2 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 390 | XMsgCompleteIORequest | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 391 | XUsbcamCreate | 1 | 2 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 392 | XUsbcamDestroy | 1 | 2 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 393 | XUsbcamGetState | 1 | 2 |  | negligible, not listed |  | 3.1 |  |  | open | indexed | 2026-12-31-sys-speed-table |
| 394 | XUsbcamReadFrame | 1 | 2 |  | negligible, not listed |  | 5.4 |  |  | open | indexed | 2026-12-31-sys-speed-table |
| 395 | XUsbcamSetCaptureMode | 1 | 2 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 396 | XamBackgroundDownloadItemGetHistoryStatus | 1 | 2 |  | negligible, not listed |  | 1.8 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 397 | XamBackgroundDownloadItemGetStatus | 1 | 2 |  | negligible, not listed |  | 1.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 398 | XamContentCreate | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | benched, not indexed |  |
| 399 | XamGetOverlappedResult | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 400 | XeCryptBnQwBeSigVerify | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 401 | XeCryptRotSumSha | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 402 | XexUnloadImageAndExitThread | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 403 | _vscwprintf | 2 | 2 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 404 | CurlOpenTitleBackingFile | 1 | 1 |  | negligible, not listed |  | 1.8 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 405 | KeRestoreFloatingPointState | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 406 | KeSaveFloatingPointState | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 407 | NetDll_XHttpCloseHandle | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 408 | NetDll_XHttpConnect | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 409 | NetDll_XHttpCrackUrl | 1 | 1 |  | negligible, not listed |  | 50.6 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 410 | NetDll_XHttpDoWork | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 411 | NetDll_XHttpOpen | 1 | 1 |  | negligible, not listed |  | 2.9 | 1.40 |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 412 | NetDll_XHttpOpenRequest | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 413 | NetDll_XHttpQueryHeaders | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 414 | NetDll_XHttpReadData | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 415 | NetDll_XHttpReceiveResponse | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 416 | NetDll_XHttpSendRequest | 1 | 1 |  | negligible, not listed |  | 2.8 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 417 | NetDll_XHttpSetOption | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 418 | NetDll_XHttpSetStatusCallback | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 419 | NetDll_XHttpShutdown | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 420 | NetDll_XHttpStartup | 1 | 1 |  | negligible, not listed |  | 2.9 | 1.40 |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 421 | NetDll_XHttpWriteData | 1 | 1 |  | negligible, not listed |  | 2.9 |  |  | open (stub original) | indexed | 2026-12-31-sys-speed-table |
| 422 | VdInitializeEDRAM | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 423 | XAudioEnableDucker | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 424 | XCustomGetLastActionPress | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 425 | XCustomSetAction | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 426 | XamEnableInactivityProcessing | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 427 | XamResetInactivity | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 428 | XampXAuthGetTitleBuffer | 1 | 1 |  | negligible, not listed |  | 1.8 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 429 | XampXAuthShutdown | 1 | 1 |  | negligible, not listed |  | 2.0 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 430 | XampXAuthStartup | 1 | 1 |  | negligible, not listed |  | 3.0 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 431 | XeCryptAesEcb | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 432 | XeCryptAesKey | 1 | 1 |  | negligible, not listed |  | 236.9 |  | 0.5x | open | indexed | 2026-12-31-sys-speed-table |
| 433 | XeCryptBnQwNeRsaKeyGen | 1 | 1 |  | negligible, not listed |  | 6379980.0 |  |  | open (stub original) | indexed | 2026-12-30-win32-files-priority |
| 434 | XeCryptBnQwNeRsaPrvCrypt | 1 | 1 |  | negligible, not listed |  | 89091.9 |  |  | open (stub original) | indexed | 2026-12-30-win32-files-priority |
| 435 | XeCryptBnQwNeRsaPubCrypt | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 436 | XeCryptMd5Final | 1 | 1 |  | negligible, not listed |  | 72.5 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 437 | XeCryptMd5Init | 1 | 1 |  | negligible, not listed |  | 2.9 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 438 | XeCryptMd5Update | 1 | 1 |  | negligible, not listed |  | 240.5 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 439 | XeCryptRc4Ecb | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 440 | XeCryptRc4Key | 1 | 1 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 441 | XeKeysGetKeyProperties | 1 | 1 |  | negligible, not listed |  | 2.8 | 1.40 |  | open (stub original) | indexed | 2026-12-14-fx-abi-open |
| 442 | IoInvalidDeviceRequest | 7 | 0 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
| 443 | __C_specific_handler | 14 | 0 |  | negligible, not listed |  |  |  |  | no measure | no bench |  |
