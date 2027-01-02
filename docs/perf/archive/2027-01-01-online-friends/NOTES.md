# Friends and invite messages over a friends source

Static reading of the titles' recompiled code; nothing built or run yet (builds frozen until landing 23).

## State

`online::Online().friends` is null by default: XFriendsCreateEnumerator (0x58020) and XInviteGetAcceptedInfo (0x58023)
answer E_FAIL with nothing written, as before, with the same log lines. Setting a `Friends` source turns them on. The
only source is `MemoryFriends` (tests, bench); no transport yet.

## Layouts

- Both messages: `buffer` is the marshalled Live request (not read), `length` the address of the argument list: 16 bytes
  an argument (type 4 at +0, address as 64 bits at +8), the count at +512.
- 0x58020 arguments: user, starting index, friends to return, buffer size out, handle out (Fable II sub_82CF9F20).
  Answer: size = friends asked * 196, the handle of an enumerator.
- XONLINE_FRIEND, 196 bytes: XUID +0, gamertag +8, state flags +24, XNKID +28, title id +36, the rest 0. Read by Fable
  II (821B3B68..821B3B80: +0, +8, +36), Far Cry 3 (sub_82E034E8: +0, +28; sub_82E04490: +24) and Split/Second
  (sub_88619938: +0). Far Cry 3's sub_82E04490 skips an entry with flag 0x80000000 or 0x40000000, so a source must not
  set them for a plain friend.
- 0x58023: XINVITE_INFO, 84 bytes: invitee XUID +0, inviter XUID +8, title id +16, XSESSION_INFO +20, from game invite
  +80.
- `MemoryFriends` limits (Any360's own): 100 friends a user, gamertags cut to 15 characters, an invite whose XNADDR
  carries an address refused.

## 0x58007: the stack service record is never read

Crackdown sub_82AA0920, Burnout Paradise sub_82759848 and SvR 2009 sub_825FED20 are the same code. The record is r1+120,
passed as the out argument at the call (82AA09D8, 8275991C, 825FEDF4). No load of r1+120 .. r1+143 follows on any path,
no callee gets a pointer into that range (the other pointers are r1+96, 100, 104, 108, 112, 144 and 2224), and the
frame is dropped at return. The wrappers answer 0, 1243, 1229 or 1627, never negative, and the caller tests `< 0`
(82AA09E0, 82759924, 825FEDFC): it always continues, whatever the message answered. Burnout Paradise's second copy of
the caller (sub_88827990) passes the same r1+120 and tests `< 0` the same way. Closed for these callers: keep
0x80151802 and write nothing.

Other callers of the same wrappers:

- SvR 2009 sub_8266B7D8 (8266B880) and sub_82677EB0 (82677ECC) take any non-zero answer as a failure.
- Burnout Paradise sub_824F2C30 (824F31B4) and sub_885BE200 (885BE6FC), a direct query: non-zero answers -1.
- Burnout Paradise sub_824F1868 (824F1898) and sub_885BCE40 (885BCE70) ignore the answer. They pass as the record an
  entry of a table of their object (stride 12, +20), whose first word is the service id. sub_885BE200 copies such an
  entry out (885BE6CC..885BE6E8) when the object's bytes +394 and +396 are set. Open: what sets the two bytes and who
  reads the copy. Writing nothing leaves the entry as the title made it.

## Empty friends list: E_FAIL or success with no item

Every wrapper turns a failed message into 1627 (0x65B). With success and no item, XEnumerate through an overlapped
completes with ERROR_NO_MORE_FILES (extended error 0x80070012).

- Fable II (sub_822FA2A0, called at 822FA328). E_FAIL: sub_822FCB10(16, 1627) keeps both at +24 / +28 (their readers
  not followed) and sets the state at +156 back to 1 (jump table case 4 at 822FCC9C). The state machine sub_821B3360
  then goes 1, 2, and asks again once the time at +112 is 20000 past the one at +324 (821B39B8..821B39D0): it cycles and
  never reaches state 8. No UI call on the traced path (only the codes of cases 8-11 and 14-20 reach sub_822FC840).
  Success, empty: 821B3A20..821B3A2C tests the extended error for 18, closes the handle and goes to state 8 (ready).
  Success is handled better.
- Forza 2 (sub_824E7430, called at 824E748C). E_FAIL: returns 0 (824E7494), which its only caller chain ignores
  (sub_824E7C48 with r5 = 1). Success, empty: the completion sub_824E7B28 drops a result whose error (+12) is not 0.
  Neither shows anything; no preference.
- Split/Second (sub_886195E0, called at 8861967C). E_FAIL: returns at 88619684; the user's state stays 0, which the
  poller sub_8861C3B0 never looks at again (a later call of sub_88619738 retries). Success, empty: state 1, then
  sub_88619938 counts 0 friends and sets state 2 (done), the state refreshed on the friend notifications 0x04000002 and
  0x04000003. Success is handled better. No error UI seen on either path.
- Far Cry 3 (sub_82DF8500, called at 82DF8558). E_FAIL: returns 1 (82DF8580) at once; success: returns 0 while the
  enumeration is pending. The method is reached through a vtable (820BBC30) and the code consuming its return value and
  the completion was not found: which is better, and whether E_FAIL shows an error, is not settled.

Kept: E_FAIL for a list with no friend to return. The trace favours success with no item for Fable II and Split/Second
and shows no difference for Forza 2; Far Cry 3 is open.

## Open points

- Far Cry 3's consumer of sub_82DF8500 (above).
- Burnout Paradise's cached service entries (0x58007, above).
- Whether these paths are reached with the local sign-in state Any360 reports (not traced for each title).
- The console's status for an empty list, for no accepted invite, and for a console with no Live.
- `InviteGetAcceptedInfo` reads the invite, writes it, then clears it in a second call: an invite accepted between the
  two is lost. A `Friends` source fed from another thread needs a take-once call.
- Fields of XONLINE_FRIEND past +36 are written 0.
- Bench rows (XFriendsCreateEnumerator, 0 and 50 friends, the latter with the handle's close) not run.

## Review (2027-01-01)

- Empty list: with a friends source set and no friend from the starting index, XFriendsCreateEnumerator succeeds with
  a handle on no item (its first XamEnumerate gives 0 items and ERROR_NO_MORE_FILES, with or without an overlapped).
  The titles' own code favours it (Fable II reaches its ready state 8 only then; Split/Second counts 0 and goes on).
  Contract still uncertain: Far Cry 3's consumer is not found and no console source settles it. With no source (the
  default) nothing changes: E_FAIL, so Fable II still cycles in state 1 today, a point for phase 2.
- Taking the invite: a second XInviteGetAcceptedInfo for the same invite fails; the console's answer to it is
  unknown. No title traced so far is known to call it twice for one invite (not searched across all titles).
- 0x58007: no zeroing. Burnout Paradise sub_824F1868 and sub_885BCE40 ignore the answer and pass a persistent table
  entry whose first word is the service id; zeroing the record would erase it.
- Far Cry 3 (sub_82E04490) skips friends whose state has 0x80000000 or 0x40000000: a friends source must not set them
  for a plain friend.
- No source becomes the default, and nothing touches the network, without the owner's own yes.

## Bench (2027-01-01, xam_abi_bench, fastest of 5)

| call | original ns | Any360 ns | B/call | allocs |
|---|---|---|---|---|
| XFriendsCreateEnumerator, no source (default) | 5 | 9 | 0 | 0 |
| XFriendsCreateEnumerator, source with 0 friends | - | 97 | 0 | 0 |
| XFriendsCreateEnumerator, 50 friends, then the handle closed | - | 2291 | 17160 | 62 |

The 50-friend row builds one 196-byte item a friend for the enumerator. Raw output: xam_abi_bench.txt.

## Default path (2027-01-01, second pass)

The console's parts are a global read inline (no function-local static), the friends source tested first.

| call | original ns | land24 (before the lot) | this lot, first build | final |
|---|---|---|---|---|
| XFriendsCreateEnumerator, no source | 5.0 | 7.3 | 8.9 | 7.9 |

The gap to the original predates the lot (the message table's dispatch); the 0.5 ns left against land24 is within the
run-to-run spread of these rows (the original's own row moved 5.2 to 5.0 between the two runs). Raw outputs:
xam_abi_bench_land24.txt, xam_abi_bench_final.txt.

Possible work, not done (no real source yet, nothing calls them often): items built into one flat buffer instead of one
vector a friend; in the stats lot, rows shared by MemoryStats instead of copied on each read.
