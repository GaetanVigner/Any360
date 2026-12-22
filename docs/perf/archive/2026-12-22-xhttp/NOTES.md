# XHTTP without a session (Far Cry 3), and NtYieldExecution's status

Three finds from the ports, recorded in docs/coverage/blockers.json:

- Far Cry 3 imports 13 NetDll_XHttp* calls Any360 did not define (the reference stubs them): ported here.
- Far Cry 3 imports 5 XAudioGetDucker* getters: recorded, not ported (below).
- NtYieldExecution always answered STATUS_SUCCESS (found by the library handler in Fable II's XAPI spin,
  2026-12-22-xapi-spin): fixed here.

## XHTTP

XHttpOpen fails (ERROR_NOT_SUPPORTED, no session), so no session, connection or request handle exists. Every call on
one (CloseHandle, Connect, OpenRequest, SendRequest, ReceiveResponse, QueryHeaders, ReadData, WriteData, SetOption,
DoWork) returns FALSE / NULL with ERROR_INVALID_HANDLE (6) and writes nothing; SetStatusCallback returns
XHTTP_INVALID_STATUS_CALLBACK (0xFFFFFFFF) with the same error; XHttpShutdown returns TRUE.

On Windows, WinHTTP gives ERROR_INVALID_HANDLE for a handle that is not one, and its own codes for a NULL handle
(5023 for WinHttpCloseHandle, 12172 for WinHttpConnect, 12018 for SetOption and SetStatusCallback). Those NULL-handle
codes are WinHTTP's desktop internals; Any360 answers ERROR_INVALID_HANDLE for every handle, since none is valid.

XHttpCrackUrl is WinHTTP's URL cracker (XHTTP_URL_COMPONENTS, 60 bytes, is URL_COMPONENTS with ANSI strings) and
does not need a session, so it is a real parser. The reference was WinHttpCrackUrl itself, probed for each rule:

- Schemes: http (1, port 80), https (2, 443), ftp (3, port 0), gopher (-1, port 0), any case; any other scheme or no
  ':' gives ERROR_WINHTTP_UNRECOGNIZED_SCHEME (12006). No "//" after the scheme, an empty host, a port that is not
  digits or is over 65535: ERROR_WINHTTP_INVALID_URL (12005).
- The authority ends at the first '/', '?' or '#'. User info ends at its first '@' and splits at its first ':' (an
  empty user or password counts as absent). A port follows the host's first ':' (after a ']' for [IPv6]). An empty
  port is the scheme's.
- The path runs to the first '?' or '#', and the extra info is the rest.
- In pointer mode (length set, pointer NULL), an absent user or password gives NULL and 0, and an absent path or
  extra info points at the end. In copy mode the string and a NUL are written, and the length is without the NUL.
- A buffer too small for the raw component gets a NUL at [0] and the raw length + 1; the other components still get
  filled; the call returns ERROR_INSUFFICIENT_BUFFER (122). nScheme and nPort are written whether the call succeeds
  or returns ERROR_INSUFFICIENT_BUFFER.
- ICU_DECODE percent-decodes every component, in copy mode only (a pointer-mode component with ICU_DECODE or
  ICU_ESCAPE: ERROR_INVALID_PARAMETER). A %00 that fits gives 12005.
- ICU_ESCAPE escapes the path and the extra info after decoding: control bytes, space, " % < > [ \ ] ^ ` { | } ~, DEL
  and every byte 0x80 and up, plus '#' in the extra info, as %XX in uppercase.
- ICU_REJECT_USERPWD with user info gives 12005.

Two differences are not compared. First, for a byte 0x80 and up WinHTTP (UTF-16) escapes its UTF-8 bytes; the
console's API is ANSI, so Any360 escapes the byte itself. Second, when an escaped path or extra info does not fit,
WinHTTP asks for a fixed 109, whatever the URL; Any360 asks for the escaped length + 1.

`sys_xhttp_tests` compares 19,875 calls with WinHttpCrackUrl: a generated corpus (schemes, separators, user info,
hosts, ports, paths, extra info and a random ASCII byte inserted) in pointer, copy and too-small modes, with each set
of flags, plus every ASCII byte in the path, the extra info and the user and host. It checks the result, the error
and every field and string written. It also runs Far Cry 3's call shape (sub_83B8FD20: host and path copied, flags 0)
and the argument errors. `sys_adapter_tests` covers the handle calls: the error, nothing written, and Shutdown.

## NtYieldExecution

On Windows the answer is now SwitchToThread's: STATUS_SUCCESS when another thread of this processor ran, and
STATUS_NO_YIELD_PERFORMED (0x40000024) when none was ready, as on the console. MSVC's std::this_thread::yield is
SwitchToThread already, so the cost does not change. On Linux sched_yield does not say whether another thread ran,
so STATUS_SUCCESS stays. XAPI's SwitchToThread (the same in eight titles, 71 call sites) turns the status into
its BOOL, and The Simpsons Game and NFS Most Wanted pass it on. Test: `sys_adapter_tests` pins a thread that stays
ready to the caller's processor; 95 or more of 100 calls answer STATUS_SUCCESS (a lone call can give either answer).

The library handler's pacing ideas for the spin itself (pacing a thread that keeps yielding with nothing else ready,
or waking yielders when a critical section is released) change frame timing. They need in-game A/B runs and are not
part of this change.

## XAudioGetDucker* (not ported)

Far Cry 3 calls XAudioGetDuckerLevel, Threshold, AttackTime, ReleaseTime and HoldTime. Each takes no arguments and
returns a float in f1, and the game's mixer divides by them. The reference stubs them and leaves f1 as it was. The
console's default values are not in any source found: the docs, the reference, or a web search. They are in
blockers.json as missing until the XDK's xaudio header or a console's answer gives them.

## Speed (sys_abi_bench, through the PowerPC ABI, fastest of 9 runs, 20,000 calls a run)

| call | original (reference stub) | Any360 | B / allocs a call | speed |
|---|---|---|---|---|
| XHttpShutdown | 71.5 ns | 2.7 ns | 0 / 0 | 26.7x |
| XHttpCloseHandle | 82.8 | 2.7-5.3 | 0 / 0 | 15.7-30x |
| XHttpConnect | 97.0 | 3.7 | 0 / 0 | 26.2x |
| XHttpSetStatusCallback | 69.7 | 2.4 | 0 / 0 | 29.1x |
| XHttpOpenRequest | 97.9 | 2.6 | 0 / 0 | 37.0x |
| XHttpSendRequest | 69.2 | 2.7-4.0 | 0 / 0 | 17.3-26x |
| XHttpReceiveResponse | 68.1 | 2.7 | 0 / 0 | 25.6x |
| XHttpQueryHeaders | 70.2 | 2.7 | 0 / 0 | 26.2x |
| XHttpReadData | 71.8 | 2.7 | 0 / 0 | 26.7x |
| XHttpWriteData | 70.6 | 2.7 | 0 / 0 | 26.4x |
| XHttpSetOption | 70.2 | 2.7 | 0 / 0 | 26.1x |
| XHttpDoWork | 70.6 | 2.7-3.5 | 0 / 0 | 19.9-26.3x |
| XHttpCrackUrl (Far Cry 3's call) | 70.1 (does nothing) | 53.4 | 0 / 0 | 1.3x |

Host comparison for XHttpCrackUrl (sys_xhttp_tests, the same URL and components): Any360 51-66 ns, WinHttpCrackUrl
169-252 ns, so Any360 is 2.6-3.8x faster.

Why 100x is out of reach:

- The handle calls are already at the floor. An empty function through the same loop costs 1.45 ns, so 100x
  against 68-98 ns would need 0.7-1.0 ns, which is below that floor. The most any implementation can reach is about
  47-67x.
- XHttpCrackUrl does work the reference skips: its stub writes nothing. 100x would need 0.7 ns, below the floor.
  Against the host's cracker, doing the same work, it is 2.6-3.8x faster.
- First version: the cracker copied the URL into a std::string, 129 ns with one allocation a call. It now reads the
  URL in place and keeps its decode and escape buffers per thread, for 51-55 ns and no allocation.

Files: sys_abi_bench.txt, sys_xhttp_tests.txt.
