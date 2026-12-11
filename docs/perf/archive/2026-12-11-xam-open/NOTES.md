# xam calls, third pass: Xam state fast path, inline answers, batch 3 rows

xam_abi_bench, 3 runs under the machine lock (lane A, cores 0x0F00), medians in LIMITS.md. Before = the archived runs of
2026-12-11-xam-abi-2 (same bench, same rows). After = xam-next at e42a2d4f, rebased on 88e0ae8f (lock-free handle lookup).

## What changed

- `XamState()` reads a pointer published once (acquire load) instead of a function-local static, whose guard every call
  checked. Every xam call goes through it.
- The console constants (XGetLanguage, XGetGameRegion, XGetAVPack, XamGetSystemVersion), the sign-in state, the
  cancelled IO request, the no-overlapped completion (`Finish`), the privilege check and the device state are inline
  in their headers: the export is the whole call.
- XNetInAddrToString writes the dotted address digit by digit instead of through snprintf (checked against printf on
  4,000 addresses and every buffer length, sys_net_tests).
- Batch 3 rows: WSAStartup/XNetStartup with their cleanups, WSACreateEvent + WSACloseEvent, XNetRegisterKey +
  XNetUnregisterKey, XNetCreateKey, XNetInAddrToString, XNetInAddrToXnAddr, WSAResetEvent, WSAWaitForMultipleEvents,
  getsockopt, listen, shutdown (with the host's getsockopt, listen and shutdown as bounds), the friend request, game
  invite and player review screens, XamUserGetMembershipTierFromXUID and XamUserGetOnlineCountryFromXUID.
- sys_object_tests: XamProfileOpen + XamProfileClose (the name resolves into the profile folder only while open, a
  second close fails, reopening finds the file, 100 pairs leave no mount or link); 6 allocations, 440 bytes a pair.

## Before and after (ns, median of 3)

| Call | Before | After | Original | What changed |
|---|---:|---:|---:|---|
| XamGetSystemVersion | 2.96 | 2.03 | 2.11 | inline constant |
| XGetLanguage | 2.68 | 1.60 | 2.01 | inline constant |
| XGetGameRegion | 2.90 | 1.61 | 2.02 | inline constant |
| XGetAVPack | 2.68 | 1.61 | 3.82 | inline constant |
| XamUserGetSigninState | 3.75 | 1.98 | 3.75 | inline, XamState fast path |
| XMsgCancelIORequest | 3.92 | 1.89 | 3.62 | inline |
| XamUserCheckPrivilege | 3.92 | 2.37 | 2.62 | inline |
| XamContentGetDeviceState | 3.73 | 2.23 | 2.46 | inline with Finish |
| XamUserGetXUID | 4.12 | 3.06 | 3.96 | XamState fast path |
| XMsgInProcessCall | 3.94 | 2.64 | 5.00 | XamState fast path |
| XamSessionRefObjByHandle | 13.05 | 4.91 | 2.23 | lock-free handle lookup (88e0ae8f, fx-kernel) |
| XNotifyGetNext | 15.00 | 7.61 | 27.39 | lock-free handle lookup |
| XamEnumerate | 15.27 | 7.38 | - | lock-free handle lookup |

Still slower than the original: XamSessionRefObjByHandle 0.45x, XamSessionCreateHandle + NtClose 0.38x (the original's
NtClose frees nothing), XamUserAreUsersFriends 0.91x, XamShowMessageBoxUIEx 0.97x, XamVoiceCreate 0.84x,
NetDll_XNetGetTitleXnAddr 0.82x, NetDll___WSAFDIsSet 0.81x, and rows where the original does less (Differs in LIMITS.md).
XNetInAddrToString: no before run was archived, so only its ratio to the original (0.53x, outputs differ) is claimed.
WSAWaitForMultipleEvents (90 ns) and WSACreateEvent + WSACloseEvent (95 ns) spend their time in the kernel's wait and
object calls (fx-kernel's).

## Build check

The after exe is xam_abi_bench.exe SHA256 DE869E01D0F4045A6B2BA0A3B79FA067878814B66ED34F582F229D64A903225F; ninja rebuilt
info.cpp, xam.cpp, net.cpp and exports.cpp before linking it. The before exe (xam-abi-2) was overwritten, so the check is
from the runs: the touched rows moved (above), while untouched rows stayed level: every bound row within 2%, XGetVideoMode
2.90 -> 3.02, the socket rows within 4%.
