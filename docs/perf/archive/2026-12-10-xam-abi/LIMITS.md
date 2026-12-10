# Limits: xam calls through the PowerPC ABI

Medians of xam_abi_bench_run1-3.txt. ABI floor 1.45 ns; bounds measured bare in the same loop: clock read 17.37, uncontended lock + unlock 7.22, zero 4 KB 27.90 ns. Bound = the least the call must do; % of bound = bound / Any360; max = original / bound (the most any implementation reaches). Verdicts: 100x, limit < 100x (max under 100x), at limit (>= 80% of a bound), open.

| Function | Measure | Original (ns) | Any360 (ns) | Bound (ns) | % of bound | Max | Basis | Verdict |
|---|---|---:|---:|---:|---:|---:|---|---|
| XMsgStartIORequest | through the ABI | 102.66 | 4.50 | 1.45 | 32 | 70.8x | ABI floor | limit < 100x |
| XNotifyGetNext | through the ABI | 25.64 | 15.51 | 8.67 | 56 | 3.0x | floor + handle lookup lock | open |
| XamAlloc + XamFree | through the ABI | 1080.22 | 51.41 | 43.79 | 85 | 24.7x | floor + 2 locks + zero one page | at limit |
| XamSessionRefObjByHandle | through the ABI | 2.48 | 13.31 | 8.67 | 65 | 0.3x | floor + handle lookup lock | open |
| XMsgInProcessCall | through the ABI | 5.33 | 4.10 | 1.45 | 35 | 3.7x | ABI floor | limit < 100x |
| XamGetSystemVersion | through the ABI | 2.46 | 2.87 | 1.45 | 51 | 1.7x | ABI floor | limit < 100x |
| XamUserGetSigninState | through the ABI | 3.48 | 3.89 | 1.45 | 37 | 2.4x | ABI floor | limit < 100x |
| XGetGameRegion | through the ABI | 2.46 | 2.87 | 1.45 | 51 | 1.7x | ABI floor | limit < 100x |
| XGetVideoMode | through the ABI | 215.18 | 2.98 | 2.45 | 82 | 87.8x | floor + ~30 uops (8 stores) at ~6/cycle, 5 GHz | at limit |
| XamUserGetXUID | through the ABI | 4.10 | 4.30 | 1.45 | 34 | 2.8x | ABI floor | limit < 100x |
| XamUserReadProfileSettings | through the ABI | 19.71 | 15.47 | 1.45 | 9 | 13.6x | ABI floor | limit < 100x |
| XMsgCancelIORequest | through the ABI | 3.51 | 3.92 | 1.45 | 37 | 2.4x | ABI floor | limit < 100x |
| XamUserCheckPrivilege | through the ABI | 2.89 | 3.90 | 1.45 | 37 | 2.0x | ABI floor | limit < 100x |
| XamVoiceClose | through the ABI | 2.46 | 2.05 | 1.45 | 71 | 1.7x | ABI floor | limit < 100x |
| XamLoaderSetLaunchData | through the ABI | - | 5.54 | 1.45 | 26 | - | ABI floor | open (no reference) |
| XNetLogonGetTitleID | through the ABI | 69.83 | 3.69 | 1.45 | 39 | 48.2x | ABI floor | limit < 100x |
| XamCreateEnumeratorHandle | through the ABI | 2.05 | 1.84 | 1.45 | 79 | 1.4x | ABI floor | limit < 100x |
| XamGetPrivateEnumStructureFromHandle | through the ABI | - | 12.86 | 8.67 | 67 | - | floor + handle lookup lock | open (no reference) |
| XamNotifyCreateListener + NtClose | through the ABI | 602.33 | 82.59 | 15.89 | 19 | 37.9x | floor + 2 locks (create, close) | open |
| XamVoiceSubmitPacket | through the ABI | 70.83 | 1.84 | 1.45 | 79 | 48.8x | ABI floor | limit < 100x |
| XamInputGetCapabilities | through the ABI | - | 8.02 | 1.45 | 18 | - | ABI floor | open (no reference) |
| XMsgStartIORequestEx | through the ABI | 102.36 | 4.49 | 1.45 | 32 | 70.6x | ABI floor | limit < 100x |
| XNotifyPositionUI | through the ABI | 2.27 | 1.85 | 1.45 | 78 | 1.6x | ABI floor | limit < 100x |
| XamUserAreUsersFriends | through the ABI | 3.83 | 4.87 | 1.45 | 30 | 2.6x | ABI floor | limit < 100x |
| XamUserCreateStatsEnumerator | through the ABI | 69.29 | 1.84 | 1.45 | 79 | 47.8x | ABI floor | limit < 100x |
| XGetLanguage | through the ABI | 2.25 | 2.67 | 1.45 | 54 | 1.6x | ABI floor | limit < 100x |
| XamInputSetState | through the ABI | - | 4.49 | 1.45 | 32 | - | ABI floor | open (no reference) |
| XamEnumerate | through the ABI | - | 15.88 | 8.67 | 55 | - | floor + handle lookup lock | open (no reference) |
| XamInputGetState | through the ABI | - | 43.86 | 26.04 | 59 | - | floor + clock read + pad lock | open (no reference) |
| XamInputGetKeystrokeEx | through the ABI | - | 37.38 | 26.04 | 70 | - | floor + clock read + pad lock | open (no reference) |
| XMsgSystemProcessCall | through the ABI | 5.72 | 3.90 | 1.45 | 37 | 3.9x | ABI floor | limit < 100x |
| XamGetExecutionId | through the ABI | - | 3.90 | 1.45 | 37 | - | ABI floor | open (no reference) |
| XamUserGetName | through the ABI | 6.97 | 6.76 | 1.45 | 21 | 4.8x | ABI floor | limit < 100x |
| XamContentGetDeviceState | through the ABI | 2.46 | 3.90 | 1.45 | 37 | 1.7x | ABI floor | limit < 100x |
| XGetAVPack | through the ABI | 4.10 | 2.67 | 1.45 | 54 | 2.8x | ABI floor | limit < 100x |
| XamContentGetDeviceData | through the ABI | 6.39 | 33.52 | 26.04 | 78 | 0.2x | floor + clock read + lock (the reference writes constants) | limit < 100x |
| XamUserGetSigninInfo | through the ABI | 7.34 | 6.80 | 1.45 | 21 | 5.1x | ABI floor | limit < 100x |
