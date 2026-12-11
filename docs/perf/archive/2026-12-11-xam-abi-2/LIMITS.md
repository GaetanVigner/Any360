# Limits: xam calls through the PowerPC ABI, second batch

These are medians of xam_abi_bench_run1-3.txt (cores 0x0F00, under the machine lock). The ABI floor is 1.45 ns (fx-abi measured 1.40 ns, archive 2026-12-10-fx-abi-glue). Every other bound was measured bare in the same loop:
- clock read: 17.43 ns;
- uncontended lock + unlock: 7.21 ns;
- the package folder's existence check: 19,319 ns;
- a datagram socket made with UDP reset reports off, then closed: 10,740 ns;
- setsockopt: 355 ns;
- ioctlsocket (FIONBIO): 382 ns;
- select on one socket with a zero timeout: 903 ns;
- getsockname: 1,031 ns;
- a 16-byte datagram to the socket's own address, received back: 4,572 ns;
- connect on a datagram socket: 2,060 ns.

Bound is the least the call must do. Differs says why the original does other work, when it does.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis | Differs |
|---|---|---:|---:|---|---|
| XamSessionCreateHandle + NtClose | through the ABI | 51.95 | 14.42 | a handle opened and closed: two lock + unlock of the handle table | the original's NtClose refuses its own session handle (STATUS_INVALID_HANDLE): it frees nothing |
| XamShowSigninUI | through the ABI | 4.94 | 1.45 | ABI floor | |
| XamShowMarketplaceUI | through the ABI | 5.03 | 1.45 | ABI floor | |
| XamShowGamerCardUIForXUID | through the ABI | 5.03 | 1.45 | ABI floor | |
| XamShowFriendsUI | through the ABI | 5.03 | 1.45 | ABI floor | |
| XamShowMessageBoxUIEx | through the ABI | 4.37 | 1.45 | ABI floor | |
| XamShowDeviceSelectorUI | through the ABI | 23.06 | 17.43 | one clock read: when the guide closes | |
| XamVoiceCreate | through the ABI | 4.08 | 1.45 | ABI floor | |
| XamVoiceHeadsetPresent | through the ABI | 1.85 | 1.45 | ABI floor | |
| XamContentCreateEx + XamContentClose | through the ABI | 20896.71 | 19319.25 | the package folder's existence check (open existing) | |
| XamContentGetCreator | through the ABI | 19948.60 | 19319.25 | the package folder's existence check | |
| XamContentGetDeviceData | through the ABI | 35.01 | 24.64 | clock read + lock + unlock (the cached volume size, read again at most once a second) | the original answers fixed sizes; Any360 reports the host volume's |
| NetDll_WSAStartup | through the ABI | 7.95 | 1.45 | ABI floor | |
| NetDll_XNetStartup | through the ABI | 4.33 | 1.45 | ABI floor | |
| NetDll_WSAGetLastError | through the ABI | 3.71 | 1.45 | ABI floor | |
| NetDll_inet_addr | through the ABI | 8.01 | 1.45 | ABI floor | |
| NetDll_XNetGetTitleXnAddr | through the ABI | 4.35 | 1.45 | ABI floor | |
| NetDll_XNetRandom | through the ABI | 8.28 | 1.45 | ABI floor | the original fills the buffer with 0xBB; Any360 writes random bytes |
| NetDll_XNetXnAddrToInAddr | through the ABI | 4.33 | 1.45 | ABI floor | the original answers 1 (no address) and writes nothing |
| NetDll_XNetServerToInAddr | through the ABI | 1.85 | 1.45 | ABI floor | |
| NetDll_XNetConnect | through the ABI | 3.71 | 1.45 | ABI floor | |
| NetDll_XNetGetConnectStatus | through the ABI | 3.69 | 1.45 | ABI floor | |
| NetDll_XNetQosListen | through the ABI | 1.84 | 1.45 | ABI floor | |
| NetDll_XNetGetEthernetLinkStatus | through the ABI | 1.85 | 1.45 | ABI floor | |
| NetDll___WSAFDIsSet | through the ABI | 3.29 | 1.45 | ABI floor | |
| NetDll_socket + NetDll_closesocket | through the ABI | 10813.31 | 10740.30 | the host's socket (UDP reset reports off) and closesocket | |
| NetDll_setsockopt | through the ABI | 368.45 | 354.56 | the host's setsockopt | |
| NetDll_ioctlsocket | through the ABI | 394.19 | 382.14 | the host's ioctlsocket | |
| NetDll_select | through the ABI | 1099.45 | 902.62 | the host's select | |
| NetDll_getsockname | through the ABI | 1061.79 | 1031.21 | the host's getsockname | the original's socket has no address (port 0): it never asks the host |
| NetDll_sendto + NetDll_recvfrom | through the ABI | 4656.26 | 4572.35 | the host's sendto and recvfrom | the original's datagram goes to port 0 and never arrives (recvfrom: WSAEWOULDBLOCK) |
| NetDll_connect | through the ABI | 2155.00 | 2059.82 | the host's connect | the original connects to its own port 0 address |
| XamProfileCreateEnumerator (left open) | through the ABI | 61.50 | 1.40 | ABI floor (fx-abi, 2026-12-10-fx-abi-glue); original 66.5 ns: ceiling 47.5x | |
