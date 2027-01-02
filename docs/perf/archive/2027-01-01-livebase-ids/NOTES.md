# Seven unnamed XLiveBase messages (app 0xFC)

Source: titles' recompiled code only (plus Crackdown's decrypted XEX image). Nothing built or run; static reading, 2027-01-01.
Addresses are the `sub_<addr>` functions of each title's recompiled code. Names are the most likely XDK functions; the database rows keep "XLiveBase message (0x...)".

| id | Most likely XDK function | How sure |
|---|---|---|
| 0x58009 | XContentGetMarketplaceCounts | high |
| 0x58017 | not one XDK function: helper sent inside a family of Live web calls (XUserFindUsers among them) | family high; the message itself unknown |
| 0x58019 | XPresenceCreateEnumerator | high |
| 0x5801E | XPresenceSubscribe | high |
| 0x58032 | XStorage...GetProgress (DownloadToMemory / UploadFromMemory) | high for the family; one body for several names |
| 0x58035 | XStorageBuildServerPath and ...ByXuid | very high |
| 0x58044 | XPresenceUnsubscribe | high |

No import name or string names any of them; the names come from argument shapes, caller behaviour and neighbours.

## Common to all

- A direct `XMsgInProcessCall` fail: the wrappers of 19/1E/44 turn every failure into 1627 (0x65B); 32 and 35 pass 87 (and 35 also 122) and turn the rest into 1627. Except for those two codes the title cannot see which HRESULT came back.
- Async (`XMsgStartIORequest`, 09): Any360 `Xam::MsgStartIORequest` (xam.cpp:123) completes a non-null overlapped with the message result and returns 997; without overlapped the wrapper sees E_FAIL and returns 1627.
- What a real console with no Live account answers: **unknown from title code** for every id, except that 0x58009 is not sent at all (its wrapper checks first).

## 0x58009 : XContentGetMarketplaceCounts (high)

Wrappers: crackdown `sub_8292B808`; burnoutparadise `sub_825F2FE8` and `sub_886C1288` (two copies); mirrorsedge `sub_82B58BD8`; svr2009 `sub_825F2180`. Two variants differing only in register use (51 instructions).

Wrapper arguments `(user, categories, cbResults, pResults, pOverlapped)`:
- cbResults < 8 returns 122; pResults null returns 87; `pResults[0..7]` zeroed.
- `XamUserGetSigninState(user) != 2` returns **1245 (ERROR_NOT_LOGGED_ON) without sending**.
- `XMsgStartIORequest(0xFC, 0x58009, overlapped, buffer, 16)`.

| Offset | Content |
|---|---|
| +0 | user index |
| +4 | `XNetLogonGetTitleID(9)` |
| +8 | content categories |
| +12 | pResults (guest pointer; 8 bytes written) |

Return: send < 0 gives 1627; else 997 with overlapped; without, GetLastError ? 1627 : 0.

Callers: crackdown `sub_82438090` (categories -1, cb 8; after completion `result[0] > 0` sets a byte: "new offers"). burnoutparadise `sub_883758D0`, `sub_822E0750` (-1, 8); `sub_88425718` (16, 8). mirrorsedge `sub_82762A40` (-1, 8). svr2009 `sub_82409A68` (cb 8). Failure: the flag is not set, the step is skipped.

Evidence for the name: user, category mask -1, 8-byte result of two DWORDs (new offers, total offers), overlapped: the XDK signature `(dwUserIndex, dwContentCategories, cbResults, XOFFERING_CONTENTAVAILABLE_RESULT*, XOVERLAPPED*)`.

Serverless: **never reached today**, because `Xam::UserGetSigninState` returns 1 (xam.h:121). If state 2 is ever reported: success with both DWORDs 0 is a real answer (no marketplace content); the overlapped is completed by `MsgStartIORequest`.

## 0x58017 : per-request word of a Live web-call family (message unidentified)

Wrappers that send it: codbo `sub_8253FDD0`, farcry3 `sub_83C610A8` (identical, 145 normalised instructions); nfsmw and tdu link 22 each (e.g. tdu `sub_8275EC18`, `sub_8275FFE0`; nfsmw `sub_8283C1A0`), for which no direct `bl`/`b` caller was found.

The message: `XMsgInProcessCall(0xFC, 0x58017, buffer, 0)`. The title treats the buffer as **one u32 output at +0**, then appends that word to the web request. The word after it on the stack holds the expected response size; nothing shows the handler reads it.

Wrapper order: schema lookup `(service key)` -> size calculation -> `XamAlloc` -> **0x58017** -> marshal (with a request number such as 1065, the response size, the 0x58017 word) -> `XMsgStartIORequest(0xFC, 0x50000 | schema record index, overlapped, 40-byte block)`. Failure of any step returns 1627 and stores the HRESULT at overlapped+24.

The codbo / farcry3 wrapper itself is **XUserFindUsers** (high): `(XUID user, count, FIND_USER_INFO* users, cbResults, pResults, overlapped)`, 24-byte entries (XUID + 16-byte gamertag), cbResults = 24n+8. Callers: codbo `sub_82473E70` (array of friends' XUIDs, cb 24n+8), `sub_82484950` (n=1, cb 32); farcry3 `sub_8340AFA8` (stride 24, cb n*24+8). Request number 1065, schema key 0xA03 (0x5000E in codbo and farcry3, from their own record index; 0x5006E was Crackdown's index, corrected by the schema list). On failure they release their task and go on without names.

Unknown: what the word is (possibly a sequence number; unconfirmed).

Today: E_FAIL, the wrapper returns 1627 before the final message. Serverless: keep it; answering success only reaches 0x500xx, which no table names.

## 0x58019 / 0x5801E / 0x58044 : XPresence (high)

Neighbour: 0x58037 XPresenceInitialize (table row). Common marshalling (crackdown helpers `sub_8292B520`, `sub_8292B5A8`, `sub_8292B648`, appender `sub_82929820`):

`XMsgInProcessCall(0xFC, id, block, args)`
- `block`: XamAlloc'd marshalled request (header includes the 0x58004 logon id), freed right after the call.
- `args` (param2 is **not a length**): 16-byte entries `{u32 type = 4; u32 pad; u64 guest pointer}`, u32 entry count at +512.

Failure: 1627 and the raw HRESULT through SetLastError; success: 0. No signin check in the wrappers.

### 0x58019 : XPresenceCreateEnumerator

Wrappers: crackdown `sub_82929DE8`, simpsons `sub_82670458`, burnoutparadise `sub_825F3680` / `sub_886C1920`, codbo `sub_8253F378`, nfsmw `sub_8280E3B8`, tdu `sub_8263BF28` (all 96 normalised instructions).

| Entry | Points to |
|---|---|
| 0 | DWORD user index |
| 1 | DWORD peer count |
| 2 | XUID array (the array itself) |
| 3 | DWORD starting index |
| 4 | DWORD peers to return |
| 5 | DWORD* buffer size (out) |
| 6 | HANDLE* enumerator (out) |

Callers:
- simpsons `sub_82268480`: on 0 calls `XamEnumerate(handle, buffer, 16400, &count)` (`sub_82432C90`) then closes the handle (`sub_82432CC8`).
- burnoutparadise `sub_82312C58` / `sub_883B1A60`: chunks of at most 100 peers, enumerate into `base + start*164`, `164*n` bytes: **164 bytes per entry** (100 x 164 = 16400).
- codbo `sub_824824B0`: on 0 enumerates with an overlapped (997 expected); else releases its task.
- crackdown `sub_82437940`: accepts 0 or 18; otherwise clears a flag and returns to state 0.

Serverless: a real answer is possible: an enumerator (empty, or from `online::Friends`), size = peersToReturn x 164, both outputs written. **Never return success without writing them** (the titles use the handle). The 164-byte entry layout was not decoded.

### 0x5801E : XPresenceSubscribe

Wrappers: crackdown `sub_8292A0A0`, simpsons `sub_82670710`, codbo `sub_8253F630`, nfsmw `sub_8280E670`, tdu `sub_8263C1E0` (80 instructions).
Entries: 0 &user, 1 &count, 2 XUID array. No output.

Callers: crackdown `sub_82437678` (queue of XUIDs, one per call, only while the subscribed list is below **400**; on 0 removes it from the queue and records it; on failure moves it to the back of the queue). simpsons `sub_82268970` (count 1, result ignored). codbo `sub_82473F88`, `sub_824741C8`, `sub_824825A8` (first one: result not checked).

### 0x58044 : XPresenceUnsubscribe

Wrappers: crackdown `sub_8292A1E0`, simpsons `sub_82670850`, codbo `sub_8253F770`. Same three entries.
Callers: crackdown `sub_82437678` (second queue; on 0 removes the XUID from the subscribed list; on failure requeues). simpsons `sub_82268A68` (after dropping the entry from its list). codbo `sub_824742F0` (count 1).

Same descriptor as 0x5801E in Crackdown's schema (ordinals 0xD and 0xE).

Serverless (both): success with nothing done is a real answer; the subscribed XUIDs then are whatever `XPresenceCreateEnumerator` reports. Today E_FAIL makes Crackdown keep the XUID queued.

## 0x58032 : XStorage...GetProgress (high for the family)

Wrappers: forza2 `sub_823E4648`, nfsmw `sub_8280FE80`, tdu `sub_8263A880`, svr2009 `sub_8277C050`.
`XMsgInProcessCall(0xFC, 0x58032, buffer, 0)`; returns 0, 87 or 1627.

| Offset | Content |
|---|---|
| +0 | XOVERLAPPED* of the operation |
| +4 | DWORD* percent complete (out) |
| +8 | pointer, 0 in every caller seen (numerator) |
| +12 | pointer, 0 in every caller seen (denominator) |

Callers: svr2009 `sub_82672190` through thunk `sub_8277BEB8` (passes its overlapped at object+48 while its first word is 997; stores the percent, 100 once done). forza2 `sub_824DE718` / `sub_824DE760` through `sub_82753F80` (percent preset to 100, returned whatever the result). nfsmw `sub_82810250/58/60/68` and tdu `sub_8263AC60/68/70/78`: four thunks onto one body (several XDK names folded together), callers of the thunks not found.

Evidence: overlapped, percent, two optional ULONGLONG*: `XStorageUploadFromMemoryGetProgress` / `XStorageDownloadToMemoryGetProgress`; the thunks sit next to XStorageBuildServerPath in forza2 and svr2009.

Serverless: no storage operation is ever pending today, so keep the answer. With real storage: write the percent and return success. Forza shows 100 on failure.

## 0x58035 : XStorageBuildServerPath / ...ByXuid (very high)

Wrappers: by user: codbo `sub_82541830`, fable2 `sub_82CFAFF0`, crackdown `sub_8292B8D8`, gta4 `sub_829C5150`, svr2009 `sub_8277BEC0`. By XUID (user = 254): crackdown `sub_8292B990`, forza2 `sub_82753F88`, svr2009 `sub_8277BF58`.
`XMsgInProcessCall(0xFC, 0x58035, buffer, 0)`; returns 0, 87, 122 or 1627.

| Offset | Content |
|---|---|
| +0 | u32 user index, or 254 (XUSER_INDEX_NONE) |
| +4 | not written |
| +8 | u64 XUID (ByXuid), else 0 |
| +16 | facility: 1 game clip, 2 per title, 3 per user and title |
| +20 | facility info pointer |
| +24 | facility info size |
| +28 | item name (UTF-16) |
| +32 | server path buffer (out, UTF-16) |
| +36 | DWORD* path length in characters (in/out) |

Callers:
- crackdown `sub_8269E3F0` (2 sites, facility 2, length 1024, then a download `sub_8292A320`; on failure skips it), `sub_827184D8` (facility 2; on failure state 4, returns -3), `sub_82439670` (ByXuid, facility 3; on 122 doubles the length and retries; other failure returns 0).
- codbo `sub_82480770`: **requires signin state 2 first**, so not sent under Any360 today; facility 2, failure is logged by the title.
- gta4 `sub_826719E8`, `sub_82671B60` (facility 3, then the storage call).
- svr2009 `sub_82671830` (both forms; failure goes to its error state). Also `sub_82671E70`, `sub_82671040`, `sub_82670900` call `sub_8277BEC0`.
- fable2 `sub_8238E7D8` (facilities 3, 2, 1 with a 4-byte info; failure returns 0x80004005).
- forza2 `sub_824DE848`, `sub_824DE7E0` (facility 1, info size 4).

Serverless: Any360 could write a path and its length (122 when too small). The console's path format is not in the title code seen, so it is **unknown**. The string is a server path handed to the next XStorage call, not a file the title opens: crackdown's `sub_8292A320` then sends `XMsgStartIORequest(0xFC, 0x50009)` (`0x50000 |` the schema record of key 0xE11, XStorageDownloadToMemory; corrected by the schema list: key 0xD01, `/stfd/resolvename`, is only a nested type), which Any360 answers with E_FAIL and one log line. **Serving 0x58035 alone only moves the failure there.**

## Supporting evidence: Crackdown's Live schema

Blob at 0x82B99260, size 0x5263 (globals 0x82B9E4C8 / 0x82B9E4C4), loaded by `sub_8292B400` after `XNetStartup`/`WSAStartup`.
- 44-byte header; 191 pairs `{u16 ordinal, u16 record}` at +44; 24-byte records at +808; URL offset table at +17600 (113 entries, entry 0 empty), strings from +17826. Record u16[11] is the URL index.
- Checks: ordinals 0x300-0x307 are `/xqry/*`, 0x100-0x105 `/xmatch/*`, 0xE01-0xE04 `/stfd/*`, 0xF00-0xF02 `/XArb/*`.
- Ordinals 0xB, 0xD, 0xE (used by 19/1E/44) have URL 0, so the schema does **not** name the seven ids; `/xpnfront/xpresence.srf` is in the URL list.
- Any message `0x500xx` built from this schema (0x50009 storage download in Crackdown, 0x5000E XUserFindUsers in codbo and farcry3, ...; the per-title list is in ../2027-01-01-livebase-schema-ids/) is a dynamic id that no grep for constants finds and that the 31-message list does not contain.
