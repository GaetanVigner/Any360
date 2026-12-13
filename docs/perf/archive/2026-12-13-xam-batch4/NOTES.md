# xam batch 4: the cheapest Xam answers and Net() without a guard

## What changed
- `xam.h`: XMsgStartIORequest(Ex), XMsgInProcessCall, XMsgSystemProcessCall, XamUserGetXUID, XamUserGetName,
  XamUserGetSigninInfo and WSAGetLastError are inline, so the export calls no function past XamState().
- `net.h`: Net() reads a published pointer (no static guard after the first call), as XamState() does; __WSAFDIsSet is inline.

## Before and after
Medians of three locked runs of xam_abi_bench (cores 0x0F00). Before: the runs archived in 2026-12-11-xam-open
(e42a2d4f). After: xam_abi_bench_run1-3.txt here (a66ba387).

| Call | Before (ns) | After (ns) | Ratio | Original (ns) |
|---|---:|---:|---:|---:|
| XMsgStartIORequest | 3.82 | 2.44 | 1.57x | 102.42 |
| XMsgStartIORequestEx | 3.81 | 2.46 | 1.55x | 103.39 |
| XMsgInProcessCall | 2.64 | 1.83 | 1.44x | 5.38 |
| XMsgSystemProcessCall | 2.65 | 2.13 | 1.24x | 5.57 |
| XamUserGetXUID | 3.06 | 2.65 | 1.15x | 3.81 |
| XamUserGetName | 5.72 | 4.63 | 1.24x | 6.79 |
| XamUserGetSigninInfo | 5.97 | 4.95 | 1.21x | 7.4 |
| NetDll_WSAGetLastError | 2.42 | 2.25 | 1.08x | 4.9 |
| NetDll___WSAFDIsSet | 2.91 | 2.47 | 1.18x | 2.27 |
| NetDll_XNetGetTitleXnAddr | 4.34 | 3.06 | 1.42x | 3.32 |
| XGetLanguage (untouched) | 1.60 | 1.62 | 0.99x | 2.03 |
| XamEnumerate (untouched) | 7.38 | 7.47 | 0.99x | - |
| XNotifyGetNext (untouched) | 7.61 | 7.51 | 1.01x | 26.61 |
| NetDll_XNetStartup (untouched) | 3.62 | 3.67 | 0.99x | 4.54 |
| NetDll_inet_addr (untouched) | 8.45 | 8.02 | 1.05x | 27.14 |

## Build check
The after exe is xam_abi_bench.exe SHA256 A4481532961958666AC2AA2B0542324EEF048FC7D272A7F254966BCB850DCC40, from a full
build at a66ba387 checked fresh (Assert-FreshBuild) before the bench. Every touched row moved, by 1.08x to 1.57x. The
untouched rows stayed between 0.99x and 1.05x.

## Still above 1.5x the bound
The floor is 1.44 ns, so 1.5x the bound is 2.16 ns. XMsgInProcessCall (1.83 ns) and XMsgSystemProcessCall (2.13 ns) are
now within it. The others are still above it:
- XMsgStartIORequest stores the overlapped result (and sets its event when it has one).
- XamUserGetName and XamUserGetSigninInfo copy the gamertag.
- XamUserGetXUID, WSAGetLastError (a thread-local read), __WSAFDIsSet (2.47 ns, the original 2.27 ns) and
  XNetGetTitleXnAddr (now faster than the original) need deeper work.
