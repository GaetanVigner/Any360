# Statistics messages over a local store

Static reading of the titles' recompiled code; nothing built or run yet (builds frozen until landing 23).

## Property ids in, column ids out

XSessionWriteStats carries 32-bit property ids; XUserReadStats specs ask for 16-bit column ids. The mapping is each
title's SPA metadata entry `XVC2`, decoded from the 12 titles' images; where a title also carries its `XSRC` XML,
every column matched it.

- Header: `'XVC2'`, version, size, u16 layout count. Each layout: {u16 columns, u16 extras, 8 bytes}, 32-byte records
  (property +4, column +12, flags +16), then an `XPBM` block (length = u32 at +8, plus 4). Then a u16 view count and
  16 bytes a view (id +0, layout index u16 +8; the word at +4 is 0, 16, 32 or 48, meaning unknown).
- Flags, low 4 bits: 1 last, 3 sum, 9 min, 0xB max. Reserved columns: 0xFFFF rank (0x10008001), 0xFFFD gamertag
  (0x40008002), 0xFFFE rating (a property the title chooses).

## Layouts

- XUserReadStats, 28 bytes (Crackdown sub_827447F0, Black Ops sub_824CF710): title id +0 (0: the running title),
  XUID count +4, XUIDs +8, spec count +12, specs +16 (136 bytes: view id, column count, u16 column ids from +8),
  results size +20, results +24. Results {view count, views}; view 16 bytes {id, total rows, row count, rows}; row 48
  bytes {xuid, rank +8, rating i64 +16, gamertag[16] +24, column count +40, columns +44}; column 24 bytes {id,
  XUSER_DATA +8}. Strides confirmed by two readers (Crackdown sub_8242A910, Black Ops sub_82477E90). A column a row
  lacks: type 0xFF, value 0 (Crackdown sub_82434FB0 returns null for it; Black Ops reads 0.0).
- XSessionWriteStats, 24 bytes (Crackdown sub_8292B330): session +0, xuid +8, view count +16, views +20; view 12 bytes
  {id, property count, properties}; property 24 bytes {id, XUSER_DATA +8}.
- XUserResetStatsView, 8 bytes (Black Ops sub_824CF690, NFS sub_8262CFA8): user, view id.
- XSessionModifySkill, 24 bytes (Black Ops sub_82541738, Mirror's Edge sub_82B58AE0): session, XUID count, XUIDs; no
  values. Not sent today: its wrappers need system version 0x200ED800.

## Decisions

- No world ranking: every row read back has rank 0 (Crackdown 8242AA0C treats 0 as unranked), the rank column 0xFFFF
  answers type 0xFF, and a view's total is the number of rows returned.
- Contract "uncertain" for all four: what a console with no Live answers is not known.
- The title's views are parsed once per title id from its SPA; with no SPA XSessionWriteStats keeps nothing (one log
  line). FlushStats stays Accept, ArbitrationRegister keeps no registrant.
- The in-memory store keeps at most 4096 rows and nothing between launches; a write's read-merge-write is serialized.

Open: whether the console answers a row for an XUID with no stats; remote players' gamertags unless the title writes
the gamertag property; NFS's registrant count (sub_82827A00, 184(r31)); the XVC2 word at +4.

## Review (2027-01-01)

- Off by default: with no stats store set (the default) the four messages give the former answers (XUserReadStats each
  view with no rows, the other three success, the same log lines), since what a console without Live answers is not
  known and every title accepts "no rows" today. Setting a store turns them on. It becomes the default in a second
  phase, once rows are kept between launches and a title has been seen with it.
- Nothing is kept between launches: the in-memory store starts empty at every launch.
- XSessionWriteStats reads the whole message from guest memory first (only the properties a view column takes, the
  last of each id), then takes the merge lock for the read-merge-write only.
- A title's views are cached only once its SPA was found: a write before the XEX header is known keeps nothing but
  does not settle the title's views for the run.
- XUserReadStats writes a wide NUL after each string value, inside the size, and bounds the size to what is left
  below 4 GB, as the searches do; at most 256 views.
- The bench sets an in-memory store, so its XUserReadStats rows time the store's answer.

## Bench (2027-01-01, xam_abi_bench, fastest of 5, in-memory store set)

| call | original ns | Any360 ns | B/call | allocs |
|---|---|---|---|---|
| XUserReadStats, no XUID | 101 | 54 | 56 | 1 |
| XUserReadStats, 1 row of 4 columns | 119 | 384 | 356 | 8 |
| XUserReadStats, 8 rows of 4 columns | 165 | 1631 | 3812 | 25 |

The original answers E_INVALIDARG without doing the work. The rows cost is the copy MemoryStats::Read makes of each
row (gamertag and columns). Raw output: xam_abi_bench.txt.

Possible work, not done (no real source yet, nothing calls it often): rows shared by MemoryStats, as the directory
shares adverts, instead of copied on each read.
