# Limits: system calls through the PowerPC ABI

Bound = the row's ABI calls x the call floor, 1.39 ns (the fastest call through sys_abi_bench's loop, the empty function or a row, over 3 runs). Ceiling = original / bound.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| KeDelayExecutionThread (0) | through the ABI | 179.8 | 173.99 | 1 ABI call x 1.39 ns floor + the host thread's yield (std::this_thread::yield alone, 172.6 ns, the OS's); no original |
| KeDelayExecutionThread (0, alertable) | through the ABI | 179.1 | 173.99 | 1 ABI call x 1.39 ns floor + the host thread's yield (std::this_thread::yield alone, 172.6 ns, the OS's); no original |
| NtCancelTimer (idle timer; original: no handle) | through the ABI | 5.1 | 1.39 | 1 ABI call x 1.39 ns floor; ceiling 4x; the call's own work above the floor |
| RtlCompareMemoryUlong (256 bytes equal) | through the ABI | 6.3 | 1.39 | 1 ABI call x 1.39 ns floor; ceiling 5x; the call's own work above the floor |

## xam_abi_bench rows

Medians of xam_abi_bench_run1-3.txt (`xam_abi_bench 9 - 0xF00`, cores 0x0F00, under the machine lock); ABI floor 1.39 ns, the median of each run's floor (the fastest call through its loop). Bounds from the latest earlier LIMITS.md that has the row (named in the basis); those on the floor take this run's floor.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis | Differs |
|---|---|---:|---:|---|---|
| NetDll_WSACreateEvent + NetDll_WSACloseEvent | through the ABI | 90.22 | 14.36 | an event object made and its handle opened and closed: two lock + unlock of the handle table (2026-12-11-xam-open) |  |
| NetDll_WSAGetLastError | through the ABI | 2.34 | 1.39 | ABI floor |  |
| NetDll_WSAResetEvent | through the ABI | 10.56 | 7.18 | one lock + unlock: the event's state written under the object lock (2026-12-11-xam-open) |  |
| NetDll_WSAStartup | through the ABI | 7.33 | 1.39 | ABI floor |  |
| NetDll_WSAStartup + NetDll_WSACleanup | through the ABI | 9.52 | 1.39 | ABI floor |  |
| NetDll_WSAWaitForMultipleEvents | through the ABI | 89.44 | 7.18 | one lock + unlock: the event's state read under the object lock (zero timeout) (2026-12-11-xam-open) |  |
| NetDll_XNetConnect | through the ABI | 2.97 | 1.39 | ABI floor |  |
| NetDll_XNetCreateKey | through the ABI | 6.76 | 1.39 | ABI floor |  |
| NetDll_XNetGetConnectStatus | through the ABI | 2.97 | 1.39 | ABI floor |  |
| NetDll_XNetGetEthernetLinkStatus | through the ABI | 1.98 | 1.39 | ABI floor |  |
| NetDll_XNetGetTitleXnAddr | through the ABI | 2.96 | 1.39 | ABI floor |  |
| NetDll_XNetInAddrToString | through the ABI | 8.65 | 1.39 | ABI floor (at most 15 characters stored) | the outputs differ (the bench check reads them back): the original does not write the dotted address |
| NetDll_XNetInAddrToXnAddr | through the ABI | 3.85 | 1.39 | ABI floor | the original answers 1 (no address) and writes nothing |
| NetDll_XNetQosListen | through the ABI | 1.98 | 1.39 | ABI floor |  |
| NetDll_XNetRandom | through the ABI | 8.53 | 1.39 | ABI floor | the original fills the buffer with 0xBB; Any360 writes random bytes |
| NetDll_XNetRegisterKey + NetDll_XNetUnregisterKey | through the ABI | 3.81 | 1.39 | ABI floor |  |
| NetDll_XNetServerToInAddr | through the ABI | 1.99 | 1.39 | ABI floor |  |
| NetDll_XNetStartup | through the ABI | 3.58 | 1.39 | ABI floor |  |
| NetDll_XNetStartup + NetDll_XNetCleanup | through the ABI | 5.57 | 1.39 | ABI floor |  |
| NetDll_XNetXnAddrToInAddr | through the ABI | 3.17 | 1.39 | ABI floor | the original answers 1 (no address) and writes nothing |
| NetDll___WSAFDIsSet | through the ABI | 2.44 | 1.39 | ABI floor |  |
| NetDll_connect | through the ABI | 1962.39 | 1929.45 | the host's connect (2026-12-11-xam-open) | the original connects to its own port 0 address |
| NetDll_getsockname | through the ABI | 1019.81 | 1003.55 | the host's getsockname (2026-12-11-xam-open) | the original's socket has no address (port 0): it never asks the host |
| NetDll_getsockopt | through the ABI | 14.28 | 1.39 | ABI floor (the socket type is kept with the socket; the host is not asked) |  |
| NetDll_inet_addr | through the ABI | 8.97 | 1.39 | ABI floor |  |
| NetDll_ioctlsocket | through the ABI | 391.00 | 376.08 | the host's ioctlsocket (2026-12-11-xam-open) |  |
| NetDll_listen | through the ABI | 34.62 | 23.54 | the host's listen (2026-12-11-xam-open) |  |
| NetDll_select | through the ABI | 1054.44 | 917.74 | the host's select (2026-12-11-xam-open) |  |
| NetDll_sendto + NetDll_recvfrom | through the ABI | 4549.30 | 4398.98 | the host's sendto and recvfrom (2026-12-11-xam-open) | the original's datagram goes to port 0 and never arrives (recvfrom: WSAEWOULDBLOCK) |
| NetDll_setsockopt | through the ABI | 363.81 | 348.30 | the host's setsockopt (2026-12-11-xam-open) |  |
| NetDll_shutdown | through the ABI | 384.50 | 377.15 | the host's shutdown (2026-12-11-xam-open) |  |
| NetDll_socket + NetDll_closesocket | through the ABI | 10649.88 | 10427.62 | the host's socket (UDP reset reports off) and closesocket (2026-12-11-xam-open) |  |
| XGetAVPack | through the ABI | 1.99 | 1.39 | ABI floor |  |
| XGetGameRegion | through the ABI | 1.99 | 1.39 | ABI floor |  |
| XGetLanguage | through the ABI | 1.99 | 1.39 | ABI floor |  |
| XGetVideoMode | through the ABI | 3.27 | 2.45 | floor + ~30 uops (8 stores) at ~6/cycle, 5 GHz (2026-12-11-xam-open) |  |
| XMsgCancelIORequest | through the ABI | 2.20 | 1.39 | ABI floor |  |
| XMsgInProcessCall | through the ABI | 2.04 | 1.39 | ABI floor |  |
| XMsgStartIORequest | through the ABI | 2.29 | 1.39 | ABI floor |  |
| XMsgStartIORequestEx | through the ABI | 2.34 | 1.39 | ABI floor |  |
| XMsgSystemProcessCall | through the ABI | 2.18 | 1.39 | ABI floor |  |
| XNetLogonGetTitleID | through the ABI | 3.00 | 1.39 | ABI floor |  |
| XNotifyGetNext | through the ABI | 6.93 | 1.39 | ABI floor (the handle table is read without a lock since 88e0ae8f) |  |
| XNotifyPositionUI | through the ABI | 1.99 | 1.39 | ABI floor |  |
| XamAlloc + XamFree | through the ABI | 48.74 | 43.79 | floor + 2 locks + zero one page (2026-12-11-xam-open) |  |
| XamContentGetDeviceData | through the ABI | 33.08 | 24.18 | clock read + lock + unlock (the cached volume size, read again at most once a second) (2026-12-11-xam-open) | the original answers fixed sizes; Any360 reports the host volume's |
| XamContentGetDeviceState | through the ABI | 2.34 | 1.39 | ABI floor |  |
| XamCreateEnumeratorHandle | through the ABI | 2.00 | 1.39 | ABI floor |  |
| XamGetSystemVersion | through the ABI | 2.03 | 1.39 | ABI floor |  |
| XamNotifyCreateListener + NtClose | through the ABI | 82.74 | 15.89 | floor + 2 locks (create, close) (2026-12-11-xam-open) |  |
| XamSessionCreateHandle + NtClose | through the ABI | 52.68 | 14.36 | a handle opened and closed: two lock + unlock of the handle table (2026-12-11-xam-open) | the original's NtClose refuses its own session handle (STATUS_INVALID_HANDLE): it frees nothing |
| XamSessionRefObjByHandle | through the ABI | 4.10 | 1.39 | ABI floor (the handle table is read without a lock since 88e0ae8f) |  |
| XamShowDeviceSelectorUI | through the ABI | 21.79 | 17.00 | one clock read: when the guide closes (2026-12-11-xam-open) |  |
| XamShowFriendRequestUI | through the ABI | 4.13 | 1.39 | ABI floor |  |
| XamShowFriendsUI | through the ABI | 4.53 | 1.39 | ABI floor |  |
| XamShowGameInviteUI | through the ABI | 4.38 | 1.39 | ABI floor |  |
| XamShowGamerCardUIForXUID | through the ABI | 4.39 | 1.39 | ABI floor |  |
| XamShowMarketplaceUI | through the ABI | 4.13 | 1.39 | ABI floor |  |
| XamShowMessageBoxUIEx | through the ABI | 3.71 | 1.39 | ABI floor |  |
| XamShowPlayerReviewUI | through the ABI | 4.40 | 1.39 | ABI floor |  |
| XamShowSigninUI | through the ABI | 4.29 | 1.39 | ABI floor |  |
| XamUserAreUsersFriends | through the ABI | 3.81 | 1.39 | ABI floor |  |
| XamUserCheckPrivilege | through the ABI | 2.53 | 1.39 | ABI floor |  |
| XamUserCreateStatsEnumerator | through the ABI | 1.99 | 1.39 | ABI floor |  |
| XamUserGetMembershipTierFromXUID | through the ABI | 1.98 | 1.39 | ABI floor | the original answers 1; Any360 0 (no tier offline) |
| XamUserGetName | through the ABI | 4.85 | 1.39 | ABI floor |  |
| XamUserGetOnlineCountryFromXUID | through the ABI | 2.19 | 1.39 | ABI floor | the original answers 1; Any360 the console's country |
| XamUserGetSigninInfo | through the ABI | 5.41 | 1.39 | ABI floor |  |
| XamUserGetSigninState | through the ABI | 2.00 | 1.39 | ABI floor |  |
| XamUserGetXUID | through the ABI | 2.71 | 1.39 | ABI floor |  |
| XamUserReadProfileSettings | through the ABI | 15.93 | 1.39 | ABI floor |  |
| XamVoiceClose | through the ABI | 2.00 | 1.39 | ABI floor |  |
| XamVoiceCreate | through the ABI | 2.36 | 1.39 | ABI floor |  |
| XamVoiceHeadsetPresent | through the ABI | 1.99 | 1.39 | ABI floor |  |
| XamVoiceSubmitPacket | through the ABI | 1.99 | 1.39 | ABI floor |  |
