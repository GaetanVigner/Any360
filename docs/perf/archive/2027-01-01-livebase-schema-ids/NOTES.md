# Live web-call ids built from each title's schema (app 0xFC, id = 0x50000 | record index)

Static reading only (2027-01-01). Nothing built, nothing launched, no repository file written.

## Corrections to `unknown-livebase.md`

- **Crackdown does not send 0x5005E.** `sub_8292A320` looks up four keys (0xD01, 0xC01, 0xE01, 0xE11) into the same stack slot; the send reads the slot after the **last** one, so the id is `0x50000 | record(0xE11)` = **0x50009** (XStorageDownloadToMemory). The first three records are only used to size and marshal the nested types. Record 0x5E (`/stfd/resolvename`) is never sent on its own.
- **XUserFindUsers is 0x5000E in codbo and farcry3, not 0x5006E.** 0x5006E came from Crackdown's record index; each title's schema has its own indices.
- The same id means different functions in different titles (older schemas in nfsmw/tdu especially). **Dispatch on the title's schema record (or its key), never on the id alone.**
- The 16-bit pair value is the *record index*; the *key* (called "ordinal" earlier) is the stable identity.

## How the tables were found

1. Each title's XEX was unpacked by a local unpacker script (basic and LZX compression), not kept in the repository. The Crackdown result is byte-identical to the project's existing decrypted image; TDU's nearly so; Simpsons used its existing image.
2. The schema blob is found by its header (u16 at +36 = 44, +42 = 24). Layout: 44-byte header; `n` pairs {u16 key, u16 record}; `n` records of 24 bytes (request/response descriptor length and offset, max request/response bytes, service, URL index); descriptors; u32 bounds table (header +20); u16 URL offsets; strings. Exactly one blob per title (BurnoutParadise: identical in both modules; Split/Second: in `splitsecond1.dll`, none in `default.xex`/`skipper.dll`; codbo: `default_mp.xex` has a byte-identical blob).
3. The lookup function is found by shape (bsearch of the pairs, element size 4, returns pair+2). Its callers give the keys (`li r3,K`); the send is the `XMsgStartIORequest` / `XMsgInProcessCall` with app 0xFC and `r4 = 0x50000 | [stack slot]`; the key is the last lookup that wrote that slot. "sites" are direct `bl`/`b` callers of the wrapper, followed through tiny thunks.
4. The LZX-unpacked images have no reference copy; what validates them is that each schema blob parses fully and its descriptors decode to their exact length.
5. Checks: no lookup call with an unresolved key, no dynamic 0xFC send without a key, no 0xFC send with a constant id in 0x50000-0x57FFF, in any title. Wrappers without a caller have no function-pointer reference in the image outside `.pdata`, nor a `lis`/`addi` of their address in code: they are XDK library code linked but unused.

## Reading the argument and result shapes

Decoded from the record's descriptor with the grammar of Crackdown's interpreter (`sub_8292C4D0`); every record decodes to its exact length except a few (`not decoded`; key 0x8 has no usable request descriptor). `aN` = index N in the XDK wrapper's 16-byte argument table; `u8/u16/u32/u64` scalars; `{...}` struct; `union{a | b}`; `x[N]` array of the fixed count N taken from the schema's constant table; `x[vK]` array whose count is counter K; `->vK(max M)` marks the field that declares counter K, with its upper limit; `str` = string (converted to UTF-8, code page 65001, when marshalled); `(not sent)` = the argument-index byte has bit 0x20, so the value is read but not serialized. Not decoded: the selector and condition words. Checked against XDK signatures for 0xB (matches the seven wrapper entries found earlier) and 0xA03.

Function names: URL strings are certain; XDK names are deduced from URL, argument shape and wrapper sequence (no symbol names exist).

## Not settled

- Wire format of each message: the shapes are the marshalled argument types, not the guest buffer layout Any360 receives. The 40-byte block given to `XMsgStartIORequest` points at the XAlloc'd marshalled request (header written by 0x58004-style logon data); its layout was not decoded.
- What the title reads back from each response buffer, and what a console without Live answers.
- `default_mp.xex` of codbo is not recompiled: its call sites are unknown (same schema).
- One generic task sender (fable2 `sub_82CBDF08`, splitsecond `sub_888FBF70`) takes app and message from a structure; it was not traced back. It is not on the schema path.
- Only one level of callers is listed. Most have a `bl` caller or sit in a function-pointer table; crackdown `sub_8269E3F0`, simpsons `sub_82267D18` and tdu `sub_826A6060` have neither (reached by a way not seen here, or unused).
- Whether any console run ever logged a 0x500xx id: no log with one was found in the places looked at.


## Ids actually sent (a caller exists in the recompiled code)

| id | function (key) | titles | sites: wrapper <- callers |
|---|---|---|---|
| 0x50002 | XInviteSend (user, XUID list, text; stores a file first) (0x583) | burnoutparadise, codbo, crackdown, farcry3, gta4, mirrorsedge, nfsmw, simpsons, svr2009, tdu | burnoutparadise: sub_825F3378 sub_886C1618 <- sub_8247DC30 sub_824F6518 sub_88529A50 sub_885BAC20; codbo: sub_8253F088 <- sub_824846A8; crackdown: sub_82929AE0 <- sub_82417CE0; farcry3: sub_83C60B78 <- sub_82DFCFA0; gta4: sub_829C48D0 <- sub_82986A58; mirrorsedge: sub_82B57328 <- sub_82764C70; nfsmw: sub_8280E0B0 <- sub_82827A00; simpsons: sub_8266FF18 <- sub_822675C8 sub_82267D18; svr2009: sub_825F1190 <- sub_8266BE40; tdu: sub_8263BC20 <- sub_826A6060 |
| 0x50008 | XStorageDelete (resolve + remove file) (0xE15) | fable2, svr2009 | fable2: sub_82CFA1B0 <- sub_8230B488; svr2009: sub_825F1490 <- sub_82670AC8 |
| 0x50009 | XStorageDownloadToMemory (resolve + signature check + read file) (0xE11) | codbo, crackdown, fable2, forza2, gta4, svr2009 | codbo: sub_8253F8B0 <- sub_82480770; crackdown: sub_8292A320 <- sub_824397C8 sub_8269E3F0 sub_827184D8; fable2: sub_82CFA410 <- sub_8238E348; forza2: sub_823E3DC0 <- sub_824DF018 sub_824DF0C8; gta4: sub_829C4BD8 <- sub_826719E8; svr2009: sub_825F16F0 <- sub_82671A90 |
| 0x5000A | XStorageEnumerate (resolve + enumerate files) (0xE14) | fable2, svr2009 | fable2: sub_82CFA6E8 <- sub_8238E7D8; svr2009: sub_825F19C8 <- sub_82671238 |
| 0x5000B | XStringVerify (/msgserver/vetstring2) (0x801) | tdu | tdu: sub_8263CED0 <- sub_829A2538 |
| 0x5000B | XStorageUploadFromMemory (resolve + write file) (0xE13) | crackdown, forza2, gta4, svr2009 | crackdown: sub_8292A600 <- sub_82439AB8; forza2: sub_823E40A0 <- sub_824DED58 sub_824DEDF8; gta4: sub_829C4EB8 <- sub_82671B60; svr2009: sub_825F1C50 <- sub_826720A0 |
| 0x5000C | XStringVerify (/msgserver/vetstring2) (0x801) | burnoutparadise, codbo, farcry3, mirrorsedge, simpsons, svr2009 | burnoutparadise: sub_825F3800 sub_886C1AA0 <- sub_825109D8 sub_885E1850; codbo: sub_8253FB90 <- sub_821F4860 sub_82359990; farcry3: sub_83C60E68 <- sub_82F847B8; mirrorsedge: sub_82B57628 <- sub_8275B6C0 sub_829DC678; simpsons: sub_82671400 <- sub_82269438; svr2009: sub_825F1EE0 <- sub_823CD690 sub_8266CF40 |
| 0x5000D | XUserEstimateRankForRating (/xstats) (0x704) | forza2 | forza2: sub_823E4338 <- sub_824E0920 |
| 0x5000D | XStringVerify (/msgserver/vetstring2) (0x801) | nfsmw | nfsmw: sub_8280F900 <- sub_8282D258 |
| 0x5000E | XAccountGetUserInfo (/xuacs/XeGetUserInfo) (0x604) | burnoutparadise, mirrorsedge, simpsons | burnoutparadise: sub_825F3A40 sub_886C1CE0 <- sub_824F1918 sub_885BCEF0; mirrorsedge: sub_82B57860 <- sub_829D0618; simpsons: sub_82671820 <- sub_822AB4F0 sub_82420380 |
| 0x5000E | XUserFindUsers (/xpnfront) (0xA03) | codbo, farcry3 | codbo: sub_8253FDD0 <- sub_82473E70 sub_82484950; farcry3: sub_83C610A8 <- sub_8340AFA8 |
| 0x5000F | XAccountGetUserInfo (/xuacs/XeGetUserInfo) (0x604) | farcry3 | farcry3: sub_83C612F0 <- sub_82ECA270 |
| 0x50037 | Live query service search (/xqry/search) (0x305) | tdu | tdu: sub_8275C5E0 <- sub_826A3D00 |
| 0x50079 | XAccountGetUserInfo (/xuacs/XeGetUserInfo) (0x604) | nfsmw | nfsmw: sub_82840E20 <- sub_828192C0 |


The per-title record tables (every record, key x title, argument and result shapes, sites) were handed to the
Integration handler as a JSON list for the database (2760 entries); they are not repeated here.
