# XAM messages: offline answers in place of "success, nothing written"

2026-12-23, branch `xmsg-offline-answers` from `origin/main` 6c0d672a. Nothing built or run yet: the bench results
come from the coordinator's slot (section 5).

## 1. What changed

`XMsgInProcessCall`, `XMsgSystemProcessCall`, `XMsgStartIORequest` and `XMsgStartIORequestEx` answered every message
with success and wrote nothing. A title reading an output then read whatever its stack held. They now go through a
dispatcher, `layer/sys/{include/any360/sys/xam_messages.h, src/xam_messages.cpp}`: one sorted table per system app,
one row per id, with a handler `(guest, buffer, length) -> X_HRESULT`.

| app | id | name | answer | reference (ReXGlue) |
|---|---|---|---|---|
| 0xFC | 0x58004 | XLiveBaseGetLogonId | 1 written, success | the same |
| 0xFC | 0x58006 | XOnlineGetNatType | 1 (open) written, success | the same |
| 0xFC | 0x58007 | XOnlineGetServiceInfo | 0x80151802 | the same |
| 0xFC | 0x58020 | XFriendsCreateEnumerator | E_FAIL | the same |
| 0xFC | 0x58023 | XInviteGetAcceptedInfo | E_FAIL | the same |
| 0xFC | 0x58037, 0x58046 | XPresenceInitialize, ? | success | the same |
| 0xFB | the 25 XGI ids the reference accepts | sessions, stats, contexts, achievements | success, nothing written | the same |
| 0xFB | 0xB0013 | XSessionLeave | success, nothing written | **E_FAIL** (no case for it) |
| 0xFA | the 18 XMP ids the reference names | music player | success, nothing written | writes some outputs (below) |
| 0xFE | 0x2000E, 0x20021, 0x21012, 0x22005 | XamApp | success, nothing written | 0x2000E fills its buffer |
| known app | any other id | | E_FAIL, one log line for the app and id | E_FAIL, an error line every call |
| unknown app | any | | InProcess / SystemProcess: E_NOTFOUND; StartIORequest: E_INVALIDARG, last error ERROR_NOT_FOUND | the same |

`XMsgStartIORequest[Ex]` follows the reference's `xeXMsgStartIORequestEx`. With an overlapped structure, the request
completes at once: result and extended error are the answer, and the length is 0, or 0xFFFFFFFF on failure (its
`CompleteOverlappedImmediate`). The event is set and the call returns ERROR_IO_PENDING. A success or a pending call
clears the thread's last error. Two things are not done that the reference does:
- it stores the thread's handle in the overlapped's internal context;
- it queues a completion routine as an APC.

Any360 did neither before this change either.

### Why each answer

- **XSessionLeave accepted.** The reference has a case for XSessionJoin (0xB0012), not for Leave. On a console,
  leaving a local session succeeds. The coordinator's rule keeps the session messages as they are, and 13 titles
  call Leave (section 3).
- **The NAT type is 1.** The XDK wrapper itself returns 1 when the message fails (`if (hr < 0) return 1`, read in
  all 10 titles). So 1 is also what the library falls back to.
- **Known XMP and XamApp ids are accepted, writing nothing.** That is the behaviour before this change. The
  reference fills XMPGetPlaybackController (0x7001B, 14 titles, sonic06 included), the volume and the state. Those
  go to the music-player review, not this change.
- **Unknown ids log once.** The dynamic Live requests (section 3.3) can run every frame. One line per app and id
  keeps the log readable and the unknown path to one locked search of a short list.

## 2. XSessionSearch's size request (task item 2)

The title's own XDK code answers it: no fix is owed, and Any360 is never asked. Read [code] in Fable II's XSessionSearch
wrapper `sub_82CF96A0`:

    required = 8 + 1326 * dwNumResults
    if (*pcbResultsBuffer < required || pSearchResults == NULL) { *pcbResultsBuffer = required; return 122; }
    pSearchResults->dwSearchResults = 0; pSearchResults->pResults = 0;   (written before the message is sent)
    XMsgStartIORequest(0xFB, 0xB0016, ...)

The documented XSessionSearch behaviour is ERROR_INSUFFICIENT_BUFFER with the size written. The library does that
before any message. It also zeroes the results header before sending, so a search that "succeeds" with nothing
written returns 0 sessions. My earlier page (`network-honest-states.md`) said Fable II records error state 21 here.
**That was wrong**: the size probe gets 122 from the wrapper, and `sub_822FA5F8` goes on to its second call. For N3:
a real search must fill the buffer within that 1326-byte-a-result layout.

## 3. What the titles do with the new answers (task item 3)

Every changed id, with the direct callers of its wrapper in the 14 titles' recompiled code. The wrappers and the 25
instructions after each call were extracted with `react.py` in `F:\Crackdown\scratch\fn-handler\network\`
(`react.txt`, `react_short.txt`). [code] = read there.

### 3.1 The five named Live ids

| id | titles (wrapper callers) | effect of the new answer |
|---|---|---|
| 0x58006 NAT type, 1 | burnoutparadise, codbo, crackdown (2), farcry3, forza2, mirrorsedge (2), nfsmw (2), simpsons, splitsecond, tdu (3) | [code] Each wrapper returns the word the message writes. Before: an unwritten stack word. Callers map 1/2/3 to their own enum (burnout, mirrorsedge, simpsons, farcry3, tdu `sub_829C0C40`) or store it (forza2 `sub_824DE140`, nfsmw/tdu packed into a byte). Crackdown `sub_8241C4F0` builds session flags 0x21/0x221 when it is not 3, and `sub_82662F68` sets a byte on 3. With 1, every title takes its "open NAT" branch, which is also the XDK's own fallback. Nothing waits on it |
| 0x58004 logon id, 1 | 13 (inside the XDK's Live request builder) | [code] Fable II `sub_82CF9D38`: the word goes into the header of the request it builds. Before: stack garbage; now 1, as the reference. The request then goes to a message that fails (below) |
| 0x58007 service info, 0x80151802 | burnoutparadise (3), codbo, crackdown, mirrorsedge (3), nfsmw (2), simpsons (3), svr2009 (3), tdu | [code] The XDK wrapper maps 0x80151802 to 1229 (ERROR_CONNECTION_INVALID), 0x80151100 to 1243, other failures to 1627. Callers test `!= 0` and take their "no service" path: codbo `sub_822106B0` (DemonWare LSP), mirrorsedge/simpsons `sub_8227A680`/`sub_822CEF28` return 0, tdu `sub_826A3D00` stores the error, svr2009 `sub_82677EB0` records 22. The loop callers (`sub_885BCE40`, `sub_82819200`, `sub_824202B8`, `sub_829D0550`) ignore the result. The Massive callers (crackdown `sub_82AA0920`, burnout `sub_88827990`, svr2009 `sub_825FED20`) test `>= 0`, so the positive 1229 goes on to XNetServerToInAddr, which fails with WSAENETDOWN as before. No caller waits |
| 0x58020 friends enumerator, E_FAIL | all 13 | [code] The XDK wrapper closes its handle and returns 1627. Callers take their "no friends" branch: crackdown/svr2009 compare with 0 and 18, codbo `sub_824700D8` and gta4 `sub_8297B0E8` skip, fable2 `sub_822FA2A0` records error state 16, forza2/nfsmw/simpsons/splitsecond/mirrorsedge/burnout skip the enumeration, tdu `sub_826A67A0` stores the error. Before: a "successful" enumerator on an unwritten handle field |
| 0x58023 accepted invite, E_FAIL | all 13 | [code] The wrapper returns 1627. Before, success sent titles into their "launched from an invite" branch with an unwritten XINVITE_INFO: codbo `sub_823339F8` loops users 0-3 and acts on the first success; gta4 `sub_829753F8` compares XUIDs; splitsecond `sub_88623F58` sets states 9/10. Now every title takes the "no invite" path, a console's answer when no invite was accepted. fable2 `sub_822CAD30` and tdu `sub_826A62C8` ignore the result; nfsmw `sub_8245E850` compares its own field with 0x80151003 |

### 3.2 Ids no table names: now E_FAIL

| id | titles | effect |
|---|---|---|
| 0x5800E (13 titles) | all but sonic06 | [code] The wrapper ignores the message's result and returns the word at block+16, which it zeroes itself. Before and after, the caller reads its own out parameter (80(r1)/84(r1)), still unwritten. **Unchanged.** The shape is (user index, XUID, BOOL*), read in every caller's voice/player loop. It matches XUserMuteListQuery; the honest answer would write FALSE. Proposed next, not done (identity from the argument shape only) |
| 0x58035 (6: codbo, crackdown, fable2, forza2, gta4, svr2009) | | [code] The wrapper maps 0x80070057 to 87, 0x8007007A to 122, other failures to 1627. Callers stop the operation on `!= 0`: fable2 `sub_8238E7D8` branches past its Live storage request (and returns 0x80004005 at its third call), gta4 skips, forza2 returns false. Crackdown `sub_82439670` doubles a size and retries only on 122, so it stops on 1627 |
| 0x58009 (4), 0x58017 (4), 0x58019 (6), 0x5801E (5), 0x58032 (4), 0x58044 (3) | burnout, codbo, crackdown, farcry3, forza2, mirrorsedge, nfsmw, simpsons, svr2009, tdu | [code] The wrappers return 1627 (or 997 with an overlapped structure). Callers compare with 0 and 997 (crackdown `sub_82437940` also with 18) and take their failure branch, which sets a state or abandons the operation (crackdown `sub_82438090`, codbo `sub_82473E70`, `sub_82484950`, farcry3 `sub_8340AFA8`, mirrorsedge `sub_82762A40`). codbo `sub_82473F88`, `sub_824825A8` and crackdown `sub_82437678` ignore it. None loops on the result |
| 0x5800C/D, 0x58014-16, 0x5801C/D/F, 0x58024/25, 0x5802A-E, 0x58030/31, 0x58038; XMP 0x70056, 0x70068; XamApp 0x2000B, 0x2000D | nfsmw, tdu, simpsons | no direct caller (wrappers linked in the EA / XDK library) |
| XMP 0x70025 (svr2009 3, tdu 1) | | [code] svr2009 `sub_822995B0`, `sub_8252F8D0` and `sub_8242E578` return 0 on failure (no title playlist); tdu `sub_828F1DC0` skips |
| XMP 0x7003B (svr2009, tdu) | | [code] svr2009 `sub_8242E6C0` retries once with other arguments, then returns 1; tdu `sub_828F12E0` returns false |
| app 0xF4, 0x50001F (farcry3) | | [code] InProcessCall: E_NOTFOUND. The wrapper `sub_8363E1D0` passes it on; caller `sub_82F52C98` tests only 997 (pending) and takes the same "done" branch as before |

### 3.3 Live requests whose id is built at run time

There are 247 call sites in 12 titles: the XDK's generic Live request (stats, leaderboards, storage, presence). The
id is `0x50000 | (request & 0xFFFF)`, so no static read gives it. Unless it lands on a row, it is now E_FAIL, or
pending with an E_FAIL overlapped result. [code] Sample: fable2 `sub_8238E348` expects 997 and records state 2;
`sub_8238E7D8` returns 0x80004005 on failure. These are Live operations, and a console not logged on fails them too.
**Residual risk:** a caller that waits for success in a loop. None was found in the samples, and the 247 were not
all read. The first game run of each title after this change should grep its log for
`xam: message ... not known`: each line names one id, once.

### 3.3b Wrappers whose app and id come from their caller

The extraction (`xmsg.py`) covers all four exports. Where r3/r4 are not constants at the call site, it records the wrapper and its direct callers:
- **XMP (0xFA).** These are simpsons `sub_82B78490`/`sub_82B78440`, tdu `sub_826FC0C0`/`sub_826FC070`, svr2009 `sub_825F4140` and nfsmw `sub_826D5988`. [code] Their callers pass 0x70003, 0x70005, 0x70006 and 0x70007 (simpsons `sub_82B786E0`-`sub_82B78728`, tdu `sub_826FC310`-`sub_826FC400`, svr2009 `sub_825F4278`), and the StartIORequestEx form passes 0x70002. Every one is accepted, as before.
- **Not resolved: an XDK asynchronous task**, Fable II `sub_82CBDF08` and Split/Second `sub_888FBF70`. [code] Both bodies are the same. App and id are read from a task descriptor (`*(*(task+12))`, words 0 and 4), and the function is reached only through a pointer. It sends `XMsgInProcessCall` with a 512-byte output, then reads a word from that output (448(r1)). On failure it completes the task's overlapped with `XMsgCompleteIORequest(..., 1627)`. Before this change it read an unwritten word on "success". Now, unless the id has a row, the task completes as failed, through the path the XDK provides for it. Which ids reach it is not known statically. The first run's `not known` log lines will name them.

### 3.4 Why "the reference failed them too" is evidence, and its limit

Every port ran first on ReXGlue (stage 0), where every row above already had the answer it gets now (XSessionLeave
aside). That shows the start-up paths those runs reached survive these answers. It says nothing for paths reached
only since the move onto `any360::sys` [inferred].

## 3.5 What N3 extends, and its limit

N3 replaces a row's handler, or adds rows, in `xam_messages.cpp`. A handler sees the guest memory, the buffer and its length; it returns an X_HRESULT, and the XMsg calls apply the overlapped completion and the last error. A handler cannot leave a request pending and complete it later (a real search or a session create over the network): that needs the overlapped passed through, a change to `Handler`'s signature while it has four users.

## 4. Tests

`sys_object_tests` gains `XamMessageTests`. It covers:
- all 83 (app, id) pairs the 14 titles send with a direct caller, each with its expected answer and title count, through the three calls. Each output buffer is prefilled with 0xEE: the bytes written are checked, and every other byte must stay unchanged;
- table order and lookup;
- a null buffer;
- one log line per unknown app and id;
- overlapped completion: result, extended error, length 0 / 0xFFFFFFFF, untouched fields, the event set;
- the last error after success, failure and an unknown app.

`XamTests`' message case now uses a known id (0xB0014), and `SimpsonsTests`' XMsgSystemProcessCall expects E_FAIL for the unknown XamApp id 0x1234.

## 5. Bench (to run in the coordinator's slot)

`xam_abi_bench` gains 11 rows, each through the PowerPC ABI against the reference's own export with r3 and the
output checked:
- XMsgInProcessCall: NAT type, logon id, service info, friends, invite, unknown Live id, unknown app;
- XMsgStartIORequest: XSessionStart, XSessionLeave, unknown Live id, unknown app.

Expected checks: "=" everywhere except XSessionLeave (r3: 0 against the reference's E_FAIL, chosen in section 1). The bench reports a differing row in its check column without failing, and it is not a suite test. The existing rows that send 0x58001 to XGI and XamApp (an id neither knows) go from "r3 0x80004005/0" to "=".
Results and the comparison table go here and in `docs/perf/README.md` once run (lot C, CPU only).
