# Limits: xam calls through the PowerPC ABI, third pass

These are medians of xam_abi_bench_run1-3.txt (cores 0x0F00, under the machine lock). The ABI floor is 1.44 ns. Every other bound was measured bare in the same loop:
- clock read: 17.00 ns;
- uncontended lock + unlock: 7.18 ns;
- the package folder's existence check: 19,376 ns;
- the host's socket calls, one row each: getsockopt 27.52 ns, listen 23.54 ns, shutdown 377.15 ns, and the rows of 2026-12-11-xam-abi-2 measured again.
Handle lookups need no lock since 88e0ae8f (lock-free handle table), so the bounds that counted one are now the ABI floor.

Bound is the least the call must do. Differs says why the original does other work, when it does.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis | Differs |
|---|---|---:|---:|---|---|
| XMsgStartIORequest | through the ABI | 3.82 | 1.44 | ABI floor |  |
| XNotifyGetNext | through the ABI | 7.61 | 1.44 | ABI floor (the handle table is read without a lock since 88e0ae8f) |  |
| XamAlloc + XamFree | through the ABI | 50.92 | 43.79 | floor + 2 locks + zero one page |  |
| XamSessionRefObjByHandle | through the ABI | 4.91 | 1.44 | ABI floor (the handle table is read without a lock since 88e0ae8f) |  |
| XMsgInProcessCall | through the ABI | 2.64 | 1.44 | ABI floor |  |
| XamGetSystemVersion | through the ABI | 2.03 | 1.44 | ABI floor |  |
| XamUserGetSigninState | through the ABI | 1.98 | 1.44 | ABI floor |  |
| XGetGameRegion | through the ABI | 1.61 | 1.44 | ABI floor |  |
| XGetVideoMode | through the ABI | 3.02 | 2.45 | floor + ~30 uops (8 stores) at ~6/cycle, 5 GHz |  |
| XamUserGetXUID | through the ABI | 3.06 | 1.44 | ABI floor |  |
| XamUserReadProfileSettings | through the ABI | 16.22 | 1.44 | ABI floor |  |
| XMsgCancelIORequest | through the ABI | 1.89 | 1.44 | ABI floor |  |
| XamUserCheckPrivilege | through the ABI | 2.37 | 1.44 | ABI floor |  |
| XamVoiceClose | through the ABI | 1.61 | 1.44 | ABI floor |  |
| XamLoaderSetLaunchData | through the ABI | 4.67 | 1.44 | ABI floor |  |
| XNetLogonGetTitleID | through the ABI | 3.00 | 1.44 | ABI floor |  |
| XamCreateEnumeratorHandle | through the ABI | 1.60 | 1.44 | ABI floor |  |
| XamGetPrivateEnumStructureFromHandle | through the ABI | 5.22 | 1.44 | ABI floor (the handle table is read without a lock since 88e0ae8f) |  |
| XamNotifyCreateListener + NtClose | through the ABI | 83.96 | 15.89 | floor + 2 locks (create, close) |  |
| XamVoiceSubmitPacket | through the ABI | 1.61 | 1.44 | ABI floor |  |
| XamInputGetCapabilities | through the ABI | 7.26 | 1.44 | ABI floor |  |
| XMsgStartIORequestEx | through the ABI | 3.81 | 1.44 | ABI floor |  |
| XNotifyPositionUI | through the ABI | 1.60 | 1.44 | ABI floor |  |
| XamUserAreUsersFriends | through the ABI | 4.20 | 1.44 | ABI floor |  |
| XamUserCreateStatsEnumerator | through the ABI | 1.61 | 1.44 | ABI floor |  |
| XGetLanguage | through the ABI | 1.60 | 1.44 | ABI floor |  |
| XamInputSetState | through the ABI | 3.39 | 1.44 | ABI floor |  |
| XamEnumerate | through the ABI | 7.38 | 1.44 | ABI floor (the handle table is read without a lock since 88e0ae8f) |  |
| XamInputGetState | through the ABI | 43.24 | 26.04 | floor + clock read + pad lock |  |
| XamInputGetKeystrokeEx | through the ABI | 36.55 | 26.04 | floor + clock read + pad lock |  |
| XMsgSystemProcessCall | through the ABI | 2.65 | 1.44 | ABI floor |  |
| XamGetExecutionId | through the ABI | 3.15 | 1.44 | ABI floor |  |
| XamUserGetName | through the ABI | 5.72 | 1.44 | ABI floor |  |
| XamContentGetDeviceState | through the ABI | 2.23 | 1.44 | ABI floor |  |
| XGetAVPack | through the ABI | 1.61 | 1.44 | ABI floor |  |
| XamContentGetDeviceData | through the ABI | 34.50 | 24.18 | clock read + lock + unlock (the cached volume size, read again at most once a second) | the original answers fixed sizes; Any360 reports the host volume's |
| XamUserGetSigninInfo | through the ABI | 5.97 | 1.44 | ABI floor |  |
| XamSessionCreateHandle + NtClose | through the ABI | 55.80 | 14.36 | a handle opened and closed: two lock + unlock of the handle table | the original's NtClose refuses its own session handle (STATUS_INVALID_HANDLE): it frees nothing |
| XamShowSigninUI | through the ABI | 4.22 | 1.44 | ABI floor |  |
| XamShowMarketplaceUI | through the ABI | 4.21 | 1.44 | ABI floor |  |
| XamShowGamerCardUIForXUID | through the ABI | 4.08 | 1.44 | ABI floor |  |
| XamShowFriendsUI | through the ABI | 4.18 | 1.44 | ABI floor |  |
| XamShowMessageBoxUIEx | through the ABI | 3.31 | 1.44 | ABI floor |  |
| XamShowDeviceSelectorUI | through the ABI | 21.79 | 17.00 | one clock read: when the guide closes |  |
| XamVoiceCreate | through the ABI | 2.61 | 1.44 | ABI floor |  |
| XamVoiceHeadsetPresent | through the ABI | 1.60 | 1.44 | ABI floor |  |
| XamContentCreateEx + XamContentClose | through the ABI | 20670.62 | 19376.12 | the package folder's existence check (open existing) |  |
| XamContentGetCreator | through the ABI | 19913.75 | 19376.12 | the package folder's existence check |  |
| NetDll_WSAStartup | through the ABI | 7.54 | 1.44 | ABI floor |  |
| NetDll_XNetStartup | through the ABI | 3.62 | 1.44 | ABI floor |  |
| NetDll_WSAGetLastError | through the ABI | 2.42 | 1.44 | ABI floor |  |
| NetDll_inet_addr | through the ABI | 8.45 | 1.44 | ABI floor |  |
| NetDll_XNetGetTitleXnAddr | through the ABI | 4.34 | 1.44 | ABI floor |  |
| NetDll_XNetRandom | through the ABI | 7.95 | 1.44 | ABI floor | the original fills the buffer with 0xBB; Any360 writes random bytes |
| NetDll_XNetXnAddrToInAddr | through the ABI | 4.01 | 1.44 | ABI floor | the original answers 1 (no address) and writes nothing |
| NetDll_XNetServerToInAddr | through the ABI | 1.60 | 1.44 | ABI floor |  |
| NetDll_XNetConnect | through the ABI | 3.44 | 1.44 | ABI floor |  |
| NetDll_XNetGetConnectStatus | through the ABI | 3.42 | 1.44 | ABI floor |  |
| NetDll_XNetQosListen | through the ABI | 1.60 | 1.44 | ABI floor |  |
| NetDll_XNetGetEthernetLinkStatus | through the ABI | 1.60 | 1.44 | ABI floor |  |
| NetDll___WSAFDIsSet | through the ABI | 2.91 | 1.44 | ABI floor |  |
| NetDll_socket + NetDll_closesocket | through the ABI | 10523.60 | 10427.62 | the host's socket (UDP reset reports off) and closesocket |  |
| NetDll_setsockopt | through the ABI | 364.85 | 348.30 | the host's setsockopt |  |
| NetDll_ioctlsocket | through the ABI | 389.22 | 376.08 | the host's ioctlsocket |  |
| NetDll_select | through the ABI | 1119.38 | 917.74 | the host's select |  |
| NetDll_getsockname | through the ABI | 1022.85 | 1003.55 | the host's getsockname | the original's socket has no address (port 0): it never asks the host |
| NetDll_sendto + NetDll_recvfrom | through the ABI | 4445.37 | 4398.98 | the host's sendto and recvfrom | the original's datagram goes to port 0 and never arrives (recvfrom: WSAEWOULDBLOCK) |
| NetDll_connect | through the ABI | 1997.44 | 1929.45 | the host's connect | the original connects to its own port 0 address |
| NetDll_WSAStartup + NetDll_WSACleanup | through the ABI | 9.25 | 1.44 | ABI floor |  |
| NetDll_XNetStartup + NetDll_XNetCleanup | through the ABI | 7.05 | 1.44 | ABI floor |  |
| NetDll_WSACreateEvent + NetDll_WSACloseEvent | through the ABI | 94.58 | 14.36 | an event object made and its handle opened and closed: two lock + unlock of the handle table |  |
| NetDll_XNetRegisterKey + NetDll_XNetUnregisterKey | through the ABI | 3.63 | 1.44 | ABI floor |  |
| NetDll_XNetCreateKey | through the ABI | 6.42 | 1.44 | ABI floor |  |
| NetDll_XNetInAddrToString | through the ABI | 8.49 | 1.44 | ABI floor (at most 15 characters stored) | the outputs differ (the bench check reads them back): the original does not write the dotted address |
| NetDll_XNetInAddrToXnAddr | through the ABI | 4.83 | 1.44 | ABI floor | the original answers 1 (no address) and writes nothing |
| NetDll_WSAResetEvent | through the ABI | 11.66 | 7.18 | one lock + unlock: the event's state written under the object lock |  |
| NetDll_WSAWaitForMultipleEvents | through the ABI | 89.97 | 7.18 | one lock + unlock: the event's state read under the object lock (zero timeout) |  |
| NetDll_getsockopt | through the ABI | 13.90 | 1.44 | ABI floor (the socket type is kept with the socket; the host is not asked) |  |
| NetDll_listen | through the ABI | 34.40 | 23.54 | the host's listen |  |
| NetDll_shutdown | through the ABI | 389.64 | 377.15 | the host's shutdown |  |
| XamShowFriendRequestUI | through the ABI | 4.20 | 1.44 | ABI floor |  |
| XamShowGameInviteUI | through the ABI | 4.08 | 1.44 | ABI floor |  |
| XamShowPlayerReviewUI | through the ABI | 3.98 | 1.44 | ABI floor |  |
| XamUserGetMembershipTierFromXUID | through the ABI | 1.61 | 1.44 | ABI floor | the original answers 1; Any360 0 (no tier offline) |
| XamUserGetOnlineCountryFromXUID | through the ABI | 2.41 | 1.44 | ABI floor | the original answers 1; Any360 the console's country |
