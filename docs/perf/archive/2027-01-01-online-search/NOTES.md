# Directory-backed session search: design (for review, no code yet)

Messages: XSessionSearch 0xB0016, XSessionSearchByID 0xB001B, XSessionSearchEx 0xB001C, XSessionSearchByIds 0xB0060.
Sources are recompiled title functions ("title sub_ADDR"). "Public XDK" marks a fact taken from the XDK's public
declarations that no title code read here confirms.

## 1. Message buffers (what XAM receives)

All values big-endian.

### XSessionSearch, 32 bytes
| at | size | field |
|---|---|---|
| +0 | 4 | procedure index |
| +4 | 4 | user index |
| +8 | 4 | result count asked for |
| +12 | 2 | property count |
| +14 | 2 | context count |
| +16 | 4 | properties address |
| +20 | 4 | contexts address |
| +24 | 4 | results size (the value of *pcbResults) |
| +28 | 4 | results address |

Sources: Fable2 sub_82CF96A0, Forza2 sub_82754720, NFSMW sub_82848898, Simpsons sub_82672790, TDU sub_8263B420.
Also found, not dumped: BP sub_888873F8 / sub_827B78D0, FarCry3 sub_83C61FD0, Mirror's Edge sub_82B581B0.

### XSessionSearchEx, 36 bytes
Same as XSessionSearch, plus +32 = number of users.
Sources: Crackdown sub_8292B0B8 (caller sub_82420D50), CODBO sub_825414E0, GTA4 sub_829C5DD8, NFSMW sub_82848988,
Simpsons sub_82672880, SplitSecond sub_888BADE8, SvR sub_8277BB40, TDU sub_8263B510.

### XSessionSearchByID, 20 bytes
| at | size | field |
|---|---|---|
| +0 | 4 | user index |
| +4 | 8 | XNKID |
| +12 | 4 | results size |
| +16 | 4 | results address |

Sources: BP sub_888874E8 / sub_827B79C0, CODBO sub_825415C8, Crackdown sub_8292B1A8, Fable2 sub_82CF9780,
FarCry3 sub_83C620B8, Mirror's Edge sub_82B58290, NFSMW sub_82848A80, Simpsons sub_82672970, SvR sub_8277BC28,
TDU sub_8263B600.

### XSessionSearchByIds
No wrapper loads 0xB0060 in the 13 titles scanned (lis 11 + ori 96 search), and xam-messages-31.md does not list it.
Proposal: no function, the row stays Accept. Its buffer layout is unknown.

### Title id
No buffer carries it. `Directory::Search` needs it, so:
`Search(Guest, buffer, length, uint32_t title_id, const Directory&)`, and the same for `SearchEx`.
The lead passes `Xam::TitleId(g)` (xam.cpp).

## 2. Result buffer

```
+0  XSESSION_SEARCHRESULT_HEADER { u32 count; u32 results (guest address) }
+8  XSESSION_SEARCHRESULT[count], 92 bytes each, contiguous
    then the variable data the records point to
```

### XSESSION_SEARCHRESULT (92 bytes)
| at | size | field | source |
|---|---|---|---|
| +0 | 60 | XSESSION_INFO (XNKID 8, XNADDR 36, XNKEY 16) | memcpy of 60: Crackdown sub_82420F20, sub_8241E8A0; ME sub_8275FDC8; TDU sub_826A32A8 |
| +60 | 4 | open public slots | CODBO sub_82477B40, GTA4 sub_8297CA48, ME sub_8275FDC8, TDU sub_826A32A8 / sub_826A3340 |
| +64 | 4 | open private slots | same |
| +68 | 4 | filled public slots | same |
| +72 | 4 | filled private slots | same |
| +76 | 4 | property count | Crackdown sub_82420F20, ME sub_8275FBB0, GTA4 sub_8297BF28 / sub_8297C910 |
| +80 | 4 | context count | Crackdown sub_82420F20, ME sub_8275FBB0, GTA4 sub_8297BF28 |
| +84 | 4 | properties address | same as +76 |
| +88 | 4 | contexts address | same as +80 |

Stride 92: every consumer above. On the slots, the code proves the pairing: the titles add +60 to +68 and +64 to +72
(two totals), and ME takes a result only if +60 or +64 is above 0 (open). Which pair is public and which private is
public XDK.

### XUSER_PROPERTY (24 bytes)
| at | size | field | source |
|---|---|---|---|
| +0 | 4 | property id (top nibble = data type) | id compare: Crackdown sub_82420F20; GTA4 sub_8297C910, sub_82977C60 |
| +4 | 4 | padding, write 0 | stride 24: Crackdown sub_82420F20, sub_82421D38; GTA4; ME |
| +8 | 1 | XUSER_DATA type | `lbz 0(data)`, data = property+8: ME sub_8275A830 |
| +9 | 7 | padding, write 0 | |
| +16 | 8 | value (INT32/FLOAT in the first 4 bytes, INT64/DOUBLE/DATETIME all 8) | ME sub_8275A830 |
| +16 / +20 | 4 + 4 | string or binary: cbData, pbData | ME sub_8275A830, sub_8275FBB0; GTA4 sub_8297C910 |

Type numbers (1 INT32, 2 INT64, 3 DOUBLE, 4 UNICODE, 5 FLOAT, 6 BINARY, 7 DATETIME) are public XDK. ME switches on
1..7, but I did not decode its jump table.

### XUSER_CONTEXT (8 bytes)
+0 id, +4 value. Crackdown sub_82420F20, ME sub_8275FBB0, GTA4 sub_8297BF28.

## 3. What the callers read

| message | caller of the result | reads |
|---|---|---|
| SearchByID (traced) | Crackdown sub_82421AD8, the state after sub_82421760 | count, results pointer, stride 92, info (via sub_8241E8A0) |
| SearchEx (traced) | Crackdown sub_82420F20, the state after sub_82420D50 | count, pointer, info, contexts, properties (matched by id) |
| SearchEx (by elimination: GTA4's only search wrapper) | GTA4 sub_8297CA48 | count (capped by its own array), pointer, property 0x40008109 (host name, UNICODE, up to 16), info, four slots, properties and contexts |
| likely Search (not traced; same code range as the caller sub_8275F880) | ME sub_8275FDC8 + sub_8275FBB0 | count, pointer, +60/+64 (skips a result with both 0), all four slots, info, contexts, properties; string 0x40008109 through pbData, cbData not read |
| not traced (ByID or Ex) | CODBO sub_82477B40 | count (its table holds 50), pointer, four slots, record |
| likely Search (not traced; same code range as sub_826A30D0) | TDU sub_826A32A8, sub_826A3340 | index < count, info (0..59), four slots |

No slot read is tied by a traced path to Search or ByID.

Direct call sites (`sub_X(ctx`): Search: ME sub_8275F880, TDU sub_826A30D0 and sub_829A8588, NFSMW sub_8282CF00 and
sub_82826D18. SearchEx: GTA4 sub_8297CC20, CODBO sub_824776C8. SearchByID: ME sub_8227B698, sub_8275C9B8,
sub_829D8B08; TDU sub_826A1408; CODBO sub_82476670; Simpsons sub_82424B68, sub_822D0628. No direct caller was found for
NFSMW ByID and Ex, TDU Ex, Simpsons Search and Ex, which matches their absence from xam-messages-31.md (probably
linked but unused; an indirect call would not show).

The consumers of BP, Fable2, FarCry3, Forza2, NFSMW, Simpsons, SplitSecond and SvR are not read. Titles trust the count,
so count and pointers must always be exact.

## 4. Buffer size and insufficient buffer

Wrapper check before sending:

| wrapper | sends only if size is at least | writes back with 122 |
|---|---|---|
| ByID, all but NFSMW | 1334 (8 + 1326) | 1334 |
| Search / Ex, all but NFSMW | count x 1326 + 8 | the same |
| ByID, NFSMW sub_82848A80 | 100 (8 + 92) | 180 |
| Search / Ex, NFSMW sub_82848898, sub_82848988 | count x 92 + 8 | count x 588 + 8 |

- A too-small or null results buffer never reaches XAM through these wrappers.
- 1326 is the wrapper's per-result budget: 92 for the record, which leaves 1234 for properties, contexts and strings.
  How XAM divides the 1234 is unknown. The 588 is the older XDK's figure.
- XAM's HRESULT 0x80155207 makes the wrapper return 122 and write the same size back. Any other failure gives 1627.
  When the console answers 0x80155207 is unknown.
- Crackdown sub_82420D50 starts SearchEx with 16384 bytes and count 50, gets 122 and 66308 from the wrapper, and
  retries.
- Crackdown sub_82420D50 and sub_82421760 resend on every 122, at the same or a doubled size, with no exit. A
  0x80155207 from us would leave the title looping; this is why rule 3 never returns it.
- Zeroing before sending: wrappers zero count and pointer, except NFSMW's three (Search, Ex, ByID), which zero the
  count only. The db/system_calls.json note on 0xB0016 ("zeroes the results header first") does not hold for NFSMW.

Proposed rule (never read or write past the size the caller passed, never assume 1326):
1. Fetch the adverts without the count cap, apply the filters (section 6), keep the directory's order.
2. Take results while count < the count asked (1 for ByID). A result is written whole (record, properties, contexts,
   blobs, string terminators) if it fits in what is left. Otherwise, for all three messages, it is written as a record
   with property and context counts 0 and pointers 0 if the record alone fits, and one line is logged. NFSMW's three
   wrappers all allow 92 bytes a result, so omitting would hide every advert that has a property. Reviewer's choice:
   strip (proposed) or omit (keeps GTA4's host name always present). Stripping is decided per result, and the space
   for the remaining records (92 each) is reserved first, so a large result cannot push later ones out.
3. Always success. 0x80155207 is not returned.
4. Size under 8 or address 0: nothing written (as the empty answer does).

The record array is contiguous, so choose the results in a first pass, then write.

## 5. Mapping from online::Advert

| record | Advert |
|---|---|
| +0..59 | info, byte for byte |
| +60, +64, +68, +72 | open_public, open_private, filled_public, filled_private |
| +76, +84 | properties.size(), address of the array (0 when empty) |
| +80, +88 | contexts.size(), address of the array (0 when empty) |
| property +0, +8 | id, data.type |
| property +16 (8 bytes) | data.value (types other than 4 and 6) |
| property +16, +20 | types 4, 6: blob.size(), address of the copied blob |
| after a type 4 blob | a wide NUL (2 bytes) inside the buffer, counted in the fit, even when the blob is empty (pbData then points at it) |
| context +0, +4 | id, value |
| not written | title_id (filter only), flags, host_xuid |

Variable data after the array, per result in order: properties (8-byte aligned), contexts, blobs (2-byte aligned).
XAM's own order is unknown; the titles follow the pointers.

Header: {count, count ? results + 8 : 0}. Empty directory: {0, 0}, identical to today's EmptySearch functions, which
the directory versions then replace.

Selection:
- Search / Ex: `directory.Search(title_id, UINT32_MAX)`, then filter, then cap at the count asked and what fits.
- ByID: `directory.Find(XNKID)`. MemoryDirectory::Find returns any title's advert and full sessions too.

Assumption: search copies `info` verbatim, XNADDR included; keeping a real address out of it is the publisher's job.

## 6. Open questions

1. Filters: the procedure index and the requested properties and contexts define the title's matchmaking query (its
   game config), which is not read here. Proposal: return every open advert of the title, log once. Alternative: drop
   adverts whose context with the same id has another value; this can hide games the console would list.
2. SearchEx's number of users: proposal: keep only adverts with open_public + open_private >= users. This is the
   public meaning of the argument; no title code shows it.
3. ByID and title: should another title's session be refused? It needs a title_id parameter on SearchById.
   Proposal: yes, add it.
4. ByID on a full session: does the console return it? Proposal: yes (what Find does today).
5. Does cbData count the terminator? Mirror's Edge sub_8275FBB0 passes pbData of 0x40008109 to sub_822B7F48 without
   reading cbData, so a NUL is required (section 5); GTA4 bounds its copy by cbData and stops at a NUL. Whether
   sub_822B7F48 accepts a null pbData was not checked. The publisher must keep the title's cbData and bytes unchanged.
6. Which properties does the console put in a result (all the session's, or those the query's return list names)?
   Unknown. Proposal: all the advert's.
7. Strip or omit a result whose data does not fit (rule 2), for all three messages.

## Decisions after review (2027-01-01)

- No search filter: same title only, one log line with the procedure index and the ids asked for (a query may
  compare with "near" or "at least"; equality would hide good games). Follow-up: the title's XDBF may hold the
  matchmaking queries.
- XSessionSearchEx keeps sessions with open public + open private slots >= the users asked for.
- XSessionSearchByID refuses another title's session and gives a full one.
- cbData as in the advert; a wide NUL always written after a string blob, inside the space counted.
- All the advert's properties and contexts. A result that does not fit whole is sent as its bare 92-byte record; the
  records of all chosen results are placed first. Never 0x80155207 (Crackdown sub_82420D50 and sub_82421760 resend on
  every 122 with no exit).
- The directory refuses an advert whose XNADDR holds an address: ina, inaOnline, wPortOnline and abEnet must be zero
  (abEnet is derived from the address in lan mode). abOnline is the transport's random or key-derived identifier,
  never anything derived from an address (owner: no IP published).
- Adverts are untrusted: validated once in Publish (at most 256 kept, the oldest dropped; 64 properties, 64 contexts,
  1024 bytes a binary value; known types matching the id's top nibble; sizes summed in 64 bits). Strings at most
  32 bytes of UTF-16 with the NUL (GTA IV sub_8297CA48 copies into 16 characters; Mirror's Edge sub_822B7F48 reads
  pbData without a null check), refused beyond rather than cut.
- The whole layout is computed before the first write; the directory's lock is not held while guest memory is
  written (Search and Find return copies).

Open: full sessions are listed by XSessionSearch; Fable 2 declares its gamertag property 64 bytes (the 32-byte cap
would refuse it); Crackdown's property setter is not read; slot counts are not capped; a flood can push real sessions
out of the 256; nothing publishes adverts yet (the transport design does).

## Second review (2027-01-01)

- Each slot count is capped at 255, Any360's own limit: titles add open and filled counts in 32 bits, so a hostile
  advert could wrap the total.
- The 32-byte string cap is proven for 0x40008109 only and applied to every string for now; Fable II's 64-byte gamertag
  (0x40008002) is the known exception to settle.
- The friends and stats parts moved to their own lots. Full sessions stay listed (contract uncertain).
- For the transport design: only the running title's adverts enter the directory, with a quota per peer; an update of
  an XNKID must come from the peer that first advertised it; adverts expire when their host stops renewing them.

## Bench (2027-01-01, xam_abi_bench, fastest of 5, 50 adverts of the title published)

The original is the reference runtime's XMsgStartIORequest, which answers E_INVALIDARG without doing the work, so
"speed" compares against a call that writes nothing.

| call | original ns | Any360 ns, adverts copied | Any360 ns, adverts shared | B/call | allocs |
|---|---|---|---|---|---|
| XSessionSearch, empty directory | 137 / 100 | 197 | 135 | 225 | 3 |
| XSessionSearchByID | 132 / 99 | 42 | 43 | 0 | 0 |
| XSessionSearchEx, 0 results | 178 / 162 | 8360 (33363 B, 164 allocs) | 257 | 225 | 3 |
| XSessionSearchEx, 1 result | 116 / 103 | 7430 (33407 B, 166 allocs) | 249 | 285 | 6 |
| XSessionSearchEx, 50 results | 102 / 103 | 10830 (35563 B, 215 allocs) | 3639 | 5465 | 65 |

The first build copied every advert of the title on each search; the directory now keeps published adverts
immutable and shared (std::shared_ptr<const Advert>), filters by open slots under its lock and returns references.
The 3 allocations left are the log line built for the query; one more a result with string or binary values.
Raw outputs: xam_abi_bench_copies.txt, xam_abi_bench_shared.txt.

## Default paths (2027-01-01, second pass)

The query's log line is built only for the first query of each procedure, so a search of an empty directory no longer
allocates. The original (the reference runtime) refuses these messages with E_INVALIDARG without doing the work, so
its row is not the cost of the work; the rows stay open for a console or title reference.

| call | original ns | land24 (before the lot) | this lot, first build | final | B/call | allocs |
|---|---|---|---|---|---|---|
| XSessionSearch, empty directory | 101 | 11 | 197 | 26 | 0 | 0 |
| XSessionSearchByID | 101 | 11 | 42 | 38 | 0 | 0 |
| XSessionSearchEx, 50 adverts, 0 results | 101 | - | 8360 | 64 | 0 | 0 |
| XSessionSearchEx, 1 result | 101 | - | 7430 | 130 | 60 | 3 |
| XSessionSearchEx, 50 results | 101 | - | 10830 | 3296 | 5240 | 62 |

land24 answered every search with no session (11 ns); the directory's answer costs 15 to 27 ns more with no advert.
Raw outputs: xam_abi_bench_land24.txt, xam_abi_bench_final.txt.
