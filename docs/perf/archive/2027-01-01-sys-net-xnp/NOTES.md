# 2027-01-01: XNetSetOpt and the Xnp calls titles import, their behaviour unknown

The 25 calls of the XNet family that titles import and `db/system_calls.json` did not mark native: `NetDll_XNetSetOpt`
(NFS Most Wanted, The Simpsons Game, Test Drive Unlimited) and 24 `NetDll_Xnp*` of ordinals 101 to 125 (NFS Most Wanted
and Test Drive Unlimited). No game was launched.

## Sources

No source gives the behaviour of these calls. No XDK header or document declaring them was found in the repository, the
ReXGlue SDK or the toolchain folders searched (not every drive was searched to the end). They have no Windows NT, ReactOS
or Wine equivalent, and the static scans recorded in `db/system_calls.json` and `layer/sys/native.json` find no title code
reaching them, so no caller shows what it reads back. Their arguments, return types, structures, error codes and handle
effects are unknown.

## What they do now

They are lines of `layer/sys/include/any360/sys/unknown_calls.inc`: each returns its line's value, reads and writes no
guest memory and logs one line a run naming the call (`sys_unknown_calls_tests`).

- The 24 `Xnp` calls return WSAEOPNOTSUPP (10045). The value is a choice: nothing says what a call returns, and non-zero
  is a failure under the Winsock convention the public XNet calls follow. A call that in fact returns a BOOL or a value
  would read it as one.
- `XNetSetOpt` returns 0 as it did before. No code reaches its wrapper in NFS MW, Simpsons and TDU (static scan).

They are recorded `uncertain` in `db/system_call_proofs/net_xnp.json`: not counted as native.

## Also recorded, already native

- `NetDll_XnpLogonGetStatus`: uncertain, behaviour unchanged.
- `NetDll_XNetGetOpt`: uncertain; option 1, the 13-byte size, WSAEMSGSIZE and WSAEINVAL are the reference runtime's. A
  null value pointer with room for the 13 bytes wrote at guest address 0; it now returns WSAEFAULT (10014), also a
  choice, writes nothing and logs it.

## Bench

`sys_abi_bench`, rows `NetDll_Xnp` and `NetDll_XNetSetOpt` of commit 8cb2fe41d, one adapter a call, before the list
(the bench now keeps one row for the list, `NetDll_XnpConfig (ANY360_SYS_UNKNOWN)`, not measured again yet): the reference runtime's `__imp__` (it stubs these) against
Any360's adapter, through the PowerPC ABI. No speed claim and no limit proof: the calls are not counted as migrated. The
original is a stub, so the ratio compares two calls that do nothing of the console's work.

Medians of three runs of 5 repeats (`sys_abi_bench_run*.txt`), on the NVIDIA lane of the machine lock. Memory is Any360's side only: the
meter does not see the reference DLL's heap. The differences between rows follow the order the lines were logged in
and run-to-run noise; every adapter does the same work.

| call | original ns | Any360 ns | bytes a call | allocations a call |
|---|--:|--:|--:|--:|
| `NetDll_XnpLoadConfigParams` | 73.2 | 16.4 | 0 | 0 |
| `NetDll_XnpSaveConfigParams` | 70.2 | 21.4 | 0 | 0 |
| `NetDll_XnpConfigUPnP` | 76.2 | 14.7 | 0 | 0 |
| `NetDll_XnpConfig` | 75.3 | 15.1 | 0 | 0 |
| `NetDll_XnpGetConfigStatus` | 73.8 | 16.4 | 0 | 0 |
| `NetDll_XnpLoadMachineAccount` | 70.6 | 14.6 | 0 | 0 |
| `NetDll_XnpSaveMachineAccount` | 76.3 | 19.0 | 0 | 0 |
| `NetDll_XnpCapture` | 69.7 | 15.9 | 0 | 0 |
| `NetDll_XnpEthernetInterceptSetCallbacks` | 71.9 | 16.5 | 0 | 0 |
| `NetDll_XnpEthernetInterceptXmit` | 80.2 | 17.3 | 0 | 0 |
| `NetDll_XnpEthernetInterceptRecv` | 72.0 | 21.6 | 0 | 0 |
| `NetDll_XnpLogonGetQFlags` | 74.4 | 17.1 | 0 | 0 |
| `NetDll_XnpLogonSetQFlags` | 80.4 | 19.1 | 0 | 0 |
| `NetDll_XnpLogonSetQEvent` | 73.4 | 21.5 | 0 | 0 |
| `NetDll_XnpLogonClearQEvent` | 69.5 | 23.6 | 0 | 0 |
| `NetDll_XnpLogonGetQVals` | 71.2 | 18.0 | 0 | 0 |
| `NetDll_XnpLogonSetQVals` | 74.5 | 22.2 | 0 | 0 |
| `NetDll_XnpLogonSetPState` | 94.4 | 26.1 | 0 | 0 |
| `NetDll_XnpGetVlanXboxName` | 69.9 | 22.1 | 0 | 0 |
| `NetDll_XnpSetVlanXboxName` | 69.4 | 24.0 | 0 | 0 |
| `NetDll_XnpGetActiveSocketList` | 70.4 | 21.5 | 0 | 0 |
| `NetDll_XnpNoteSystemTime` | 78.3 | 29.1 | 0 | 0 |
| `NetDll_XnpRegisterKeyForCallerType` | 75.4 | 23.3 | 0 | 0 |
| `NetDll_XnpUnregisterKeyForCallerType` | 74.2 | 23.6 | 0 | 0 |
| `NetDll_XNetSetOpt` | 68.9 | 15.8 | 0 | 0 |
