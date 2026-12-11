# xam calls through the PowerPC ABI, second batch (2026-12-11)

## Method
`xam_abi_bench 9 - 0x0F00`, run three times under `Invoke-WithMachineLock -Lane A -Cores 0x0F00` (xam_abi_bench_run1-3.txt). The tables in LIMITS.md use the medians of the three runs.

Each row is the fastest of 9 runs. Each side's call count is scaled from one probe call to about 20 ms a run, at most 20,000 calls. This keeps slow calls in bounds: the reference's XamShowSigninUI blocks for up to 15 ms, and the filesystem and socket calls take µs.

New rows:
- session handle with NtClose;
- the guide screens: sign-in, marketplace, gamer card, friends, message box, device selector;
- voice create and headset;
- content open + close, and content creator (Any360 only: the reference's content calls fault in tool mode);
- 25 NetDll_* calls.

The socket rows pair calls on each side's own sockets:
- one datagram socket bound to 127.0.0.1, non-blocking, with its address read back;
- a second socket for connect.

New bound rows, measured bare in the same loop: the package folder's existence check, folder creation, and the Winsock calls (socket, setsockopt, ioctlsocket, select, getsockname, sendto + recvfrom, connect).

## Changes

| Call | Before (ns) | After (ns) | What changed |
|---|---:|---:|---|
| XamContentCreateEx + XamContentClose (open existing) | 624,607 | 20,897 | The package folder is created only when the package is made. `create_directories` on an existing folder cost about 600 µs. |
| XamShowDeviceSelectorUI | 48.1 | 23.1 | One clock read where there were two: the due close is delivered from the same reading. |
| NetDll_XNetRandom | 60.4 | 8.3 | splitmix64 gives 8 bytes a step, where one mt19937 draw gave each byte. |

Before figures come from single unlocked runs on the same build: before_xam_abi_bench_content.txt for the content rows, and the session's notes for the other two.

## What the reference does (Differs in LIMITS.md)
In tool mode, the reference's sockets get no address: getsockname answers port 0. Its datagram to itself never arrives (`network side 0: ... received -1 bytes (last error 10035)`), and its connect targets port 0. Its socket rows are therefore cheaper than any real socket.

Other differences:
- **XNetRandom**: the reference fills the buffer with 0xBB.
- **XNetXnAddrToInAddr**: the reference answers 1 (no address).
- **XamSessionCreateHandle + NtClose**: the reference's NtClose refuses the reference's own session handle.
- **XamContentGetDeviceData**: the reference answers fixed sizes.

## Open
Rows slower than the reference by 1-2 ns, with the same output:
- XamShowMessageBoxUIEx 0.75x;
- XamVoiceCreate 0.60x;
- NetDll___WSAFDIsSet 0.75x;
- NetDll_XNetGetTitleXnAddr 0.78x.

The cost is the call through `XamState()`, a function-local static, and the guest address check.

## Also in this batch
XexLoadImage now loads a guest DLL through the host (`XamHost::load_module`: the runtime's LoadUserModule, its recompiled module). Afterwards the DLL is found by file name and asked for its procedures. A title stop leaves with `std::quick_exit`, so no static destructors run.

## Build check (2026-12-11)
Recheck for a stale object reused across the two builds, done from the archived files. The content row the change touched moved far: XamContentCreateEx + XamContentClose 624,607 -> 20,897 ns. In the same files the untouched rows stayed level: the bounds at 1.0x, XamContentGetDeviceState 3.88 against 3.85-3.90, XamContentGetDeviceData 35.4 against 34.4-35.3. So the binaries differed. The before figures for the device selector (48.1 ns) and XNetRandom (60.4 ns) come from the session's notes, not from an archived run, so this archive cannot confirm them. Both changes were source edits rebuilt by ninja (new mtimes), and the gaps (2.1x, 7.3x) are far outside noise. Their hashes were not recorded at the time.
