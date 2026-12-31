# Local sessions behind the XGI session messages

`XSessionCreate`, `Delete`, `Join`, `Leave`, `Start`, `End`, `Modify` and `GetDetails` (app 0xFB) answered success with
nothing behind them, and `GetDetails` wrote nothing. `any360::sys::Sessions` keeps them: 32 sessions of 32 members, no
allocation.

## What the titles' code shows

- +0 of each message is the session object's pointer. The XDK wrapper turns any negative result into 1627; with an
  overlapped it answers 997.
- Crackdown, GTA IV and TDU (parts of their code read) compare no specific failure code after these messages: success
  or 997, then an extended error that is nonzero, or negative for TDU. `E_FAIL` (0x80004005) is seen as a failure by
  every check read.
- GTA IV 82985758 reads `eState` at +40 of `XSESSION_LOCAL_DETAILS` without checking the return value.

## Inferred, in no source here

A join being all or nothing; the slots counted per private flag; only user 0 being a local member; a modify keeping the
host and peer network flags; what a host's create writes (key, address, nonce). A session leaves the table, its key
forgotten, when its object's memory is freed.

Where the console's answer is not known the call succeeds with one log line, as before this change: a start of a
session already in game, an end of one not in game, a join of a user not signed in. A start after an end is taken as a
new round. `E_FAIL` answers an unknown object, a full table and a full session.

A joiner's `XSESSION_INFO` and nonce are read and never written: an invite or a search would provide them, and both are
stubs, so no title reaches that path with real data.

The 8 messages stay `stub` in the database.

## Measured, 2026-12-31 (lot G)

`xam_abi_bench 9 XSession` (xam_abi_bench_run1.txt), ns a call through `XMsgStartIORequest`, 0 bytes, 0 allocations:

| row | reference | Any360 |
|---|---|---|
| Create + Delete | 211.0 | 65.5 |
| Create + Start + End + Delete | 414.1 | 111.2 |
| GetDetails | 104.4 | 26.7 |
| Modify | 104.8 | 33.7 |
| Join + Leave | 209.6 | 57.2 |
| Start, session not known (refused) | 103.3 | 31.2 |
| Leave, session not known (refused) | 103.7 | 20.7 |

The reference answers `E_INVALIDARG` to these calls (no overlapped), so its time is that of a refusal, not of the same
work. Run 1 is the first version; runs 2 and 3 are the version with the free hook:

| row | run 2 | run 3 |
|---|---|---|
| Create + Delete | 83.3 | 81.4 |
| Create + Start + End + Delete | 115.5 | 127.4 |
| GetDetails | 25.1 | 24.9 |
| Modify | 19.3 | 19.2 |
| Join + Leave | 109.0 | 51.9 |
| Start, session not known (refused) | 28.3 | 52.9 |
| Leave, session not known (refused) | 20.2 | 19.8 |

Join + Leave and the refused Start differ by up to 2.1x between runs 2 and 3; the cause is not known. Open: no limit
proof.
