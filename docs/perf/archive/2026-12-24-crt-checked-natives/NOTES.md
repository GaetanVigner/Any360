# 2026-12-24: CRT handlers checked in game, run without any360_xdk_unchecked

floor, ceil, unsigned 64-bit to double, memcpy_s, memmove_s, the asin / acos core, exp and the character classes now run
natively by default
(`ANY360_XDK_CRT_HANDLER(..., true)`, `ANY360_XDK_CRT_BUILD_HANDLER(..., true)` for the natives that take a build).
A merged form of Mirror's Edge's asin / acos build (Black Ops 0x825F90C0, the only one) has no in-game check: the
binder binds it to `CrtAsinAcosMergedNative`, still behind `any360_xdk_unchecked` (tools/xdk_crt_signatures.json
`merged_handler`). The merged form of Crackdown's build (Sonic '06, Test Drive Unlimited) was checked in TDU's run. Each checked handler names its verify in `docs/coverage/verified_handlers.json`, and
`tools/test_checked_handlers.py` fails on a checked handler without one.

## The verifies (any360_xdk_verify, 0 different in every run)

| handler | title, Any360 version | calls | build |
|---|---|---|---|
| floor | Crackdown 0.1.1204 | 948,999 | Crackdown's |
| floor | Fable II 0.1.1204 | 3,241,535 | Mirror's Edge's |
| floor | Split/Second 0.1.1153 | 897,647 | Mirror's Edge's |
| ceil | Fable II 0.1.1204 | 24,383 | Mirror's Edge's |
| ceil | Split/Second 0.1.1153 | 430,926 | Mirror's Edge's |
| unsigned 64-bit to double | Crackdown 0.1.1204 | 468,595 | Crackdown's |
| unsigned 64-bit to double | Fable II 0.1.1204 | 309,956 | Crackdown's |
| unsigned 64-bit to double | Split/Second 0.1.1153 | 5,055,362 | Crackdown's |
| unsigned 64-bit to double | SvR 2009 0.1.1204 | 102,100 | 10 instructions |
| unsigned 64-bit to double | Test Drive Unlimited 0.1.1171 | 115,427 | 10 instructions |
| memcpy_s | Crackdown 0.1.1204 | 1,917,687 | one build |
| memmove_s | Crackdown 0.1.1204 | 10,110,138 | one build |
| floor / ceil / unsigned 64-bit to double | Mirror's Edge 0.1.1204 | 3,274,431 / 197,538 / 159,763 | Mirror's Edge's / Mirror's Edge's / 10 instructions |
| asin / acos core | Crackdown 0.1.1204 | 328,815 | Crackdown's |
| asin / acos core | Test Drive Unlimited 0.1.1171 | 3,346,952 | Crackdown's, merged |
| asin / acos core | Fable II, SvR 2009, Mirror's Edge 0.1.1204; Split/Second 0.1.1153 | 166,377; 2,050,643; 42,823; 4,255,653 | Mirror's Edge's |
| exp | Fable II, SvR 2009, Mirror's Edge 0.1.1204; Split/Second 0.1.1153 | 3,918,354; 28,798; 728,194; 931,974 | Mirror's Edge's (the only build) |
| character class | Mirror's Edge 0.1.1204 | 35,753 | masks 0x103 0x107 0x157 0x4 0x8 0x80 |
| character class | The Simpsons Game 0.1.1224 | 131,388 | ten masks bound (0x103 0x2 0x4 0x80 0x8 0x10 0x107 0x157 0x117 0x20), one count for all |

0.1.1204 (f5b986a0) and main at 0.1.1221 have the same code for these natives: `git diff f5b986a0 origin/main --
layer` changes only layer/sys/native.json. The natives' code has not changed since 0.1.1153 (445cbd19) or
0.1.1171 (2dd66600) either. Far Cry 3's 0.1.1019 run is not counted: unsigned 64-bit to double has changed since
then (it now also gives r5). Group 1224 (5e820529) changes memmove_s only in the copy race test's build: an external
call of the model aborts. memmove_s's native and its model are unchanged.

The floor and ceil builds differ from Crackdown's only in their lis displacements: the same two constants, read from
each image (2026-12-22-crt-batch2). Crackdown's and Mirror's Edge's builds run the same native.

## The benches (each archived run, against the title's recompiled code through its ABI)

| function | build | original ns | native ns | speed | archive |
|---|---|---|---|---|---|
| floor | Crackdown's | 4.0 | 1.3 | 3.05x | 2026-12-18-crt-batch1-limits2 |
| floor | Mirror's Edge's | 3.5 | 1.2 | 2.85x | 2026-12-22-crt-batch2 |
| floor | Mirror's Edge's (Fable II) | 3.9 | 1.2 | 3.12x | 2026-12-22-fable2-recognised |
| ceil | Crackdown's | 4.0 | 1.5 | 2.63x | 2026-12-18-crt-batch1-limits2 |
| ceil | Mirror's Edge's | 3.5 | 1.4 | 2.45x | 2026-12-22-crt-batch2 |
| ceil | Mirror's Edge's (Fable II) | 3.9 | 1.4 | 2.72x | 2026-12-22-fable2-recognised |
| unsigned 64-bit to double | Crackdown's | 2.9 | 1.7 | 1.75x | 2026-12-18-crt-batch1-limits2 |
| unsigned 64-bit to double | 10 instructions | 2.9 | 1.7 | 1.76x | 2026-12-22-crt-batch2 |
| memcpy_s | 1 / 4 / 8 / 16 / 32 / 64 B | 16.9 / 25.7 / 32.9 / 37.6 / 49.4 / 78.0 | 5.2 / 5.1 / 5.5 / 5.2 / 5.5 / 6.3 | 3.3-12.3x | 2026-12-18-crt-batch1 |
| memcpy_s | 128 B - 1 MiB | 128 - 557,595 | 8.2 - 20,181 | 15.6-41.0x | 2026-12-18-crt-batch1 |
| memmove_s (destination above) | 1 B - 1 MiB | 18.1 - 279,824 | 4.6 - 14,588 | 3.8-19.2x | 2026-12-18-crt-batch1 |

| acos (the asin / acos core) | Crackdown's, \|x\| at most 0.5 / above | 16.2 / 18.8 | 11.4 / 12.3 | 1.42x / 1.53x | 2026-12-22-crt-pow |
| asin (the core) | Crackdown's, \|x\| at most 0.5 / above | 17.1 / 19.5 | 11.4 / 12.3 | 1.50x / 1.58x | 2026-12-22-crt-pow |
| exp | Mirror's Edge's, x in [-20, 20] | 28.8 | 17.6 | 1.64x | 2026-12-22-crt-batch2 |

0 bytes and 0 allocations a call for each.

Timed on 2026-12-24, 09:51 to 10:03 (`bench/`, one bench at a time, the machine lock's lane A held; other programs ran
beside them):

| function | case | original ns | native ns | speed |
|---|---|---|---|---|
| memmove_s, separate buffers (Crackdown) | 1 / 4 / 8 / 16 B | 17.8 / 26.4 / 31.8 / 40.5 | 7.9 / 8.7 / 8.6 / 8.5 | 2.26x / 3.04x / 3.72x / 4.78x |
| memmove_s, separate buffers (Crackdown) | 32 / 64 / 128 / 256 B | 57.5 / 83.2 / 152.8 / 215.7 | 9.1 / 10.7 / 11.6 / 12.6 | 6.31x / 7.75x / 13.2x / 17.1x |
| memmove_s, separate buffers (Crackdown) | 1 KiB - 1 MiB | 708 - 713,823 | 30.3 - 24,055 | 21.8-29.7x |
| acos, Mirror's Edge's build | \|x\| at most 0.5 / above | 24.0 / 19.2 | 13.5 / 12.5 | 1.78x / 1.54x |
| acos, Black Ops' merged build (not switched on) | \|x\| at most 0.5 / above | 17.2 / 20.4 | 11.7 / 11.9 | 1.47x / 1.71x |
| exp, Mirror's Edge's build | x in [-20, 20] | 29.2 | 17.8 | 1.64x |

Through the bound function a title calls (`host_xdk_bind_bench`, stand-ins of the title's code): character class 1.19x,
asin / acos 2.04x and 1.98x. The 10-instruction unsigned 64-bit to double is at parity there: 0.97x, 1.09x, 1.73x and
0.92x over four runs (2.8 to 3.1 ns native). On the titles' own code, Crackdown's build is 1.78x in this run and the
10-instruction build 1.76x in 2026-12-22-crt-batch2.
A call these natives refuse (memcpy_s / memmove_s on a null pointer or a count larger than the destination, a stack that
is not plain memory) runs the title's code after the check, as every checked CRT native does.

## Not switched on

- Black Ops' merged asin / acos (CrtAsinAcosMergedNative): no check of a merged Mirror's Edge build.
- mbtowc, _wcsicmp (unchecked binding), wcschr, wcsstr, strlen (words), CreateTexture, the fibers: too few verified
  calls; strtol / _strtoi64 64-bit builds: none verified.

## Character class, asin / acos, exp: each title's build (`title_builds.json`, read by tools/xdk_crt.py's signatures)

- Character class: one build of the code in every title (Crackdown 0x82ABF4B8's signature). Each title's own data
  is its locale table address and the class mask, which the native reads from the title. Verified with 0 different:
  Crackdown, SvR 2009, Fable II (57 calls), Split/Second, Test Drive Unlimited and Far Cry 3. The masks 0x117 and
  0x157 (Mirror's Edge, NFS Most Wanted, The Simpsons Game, TDU) were bound only in TDU's verified run.
- asin / acos: two builds. Crackdown's (61 instructions) is used by Crackdown, Forza 2, and Sonic '06 and TDU
  (merged), and was verified in Crackdown and TDU (merged). Mirror's Edge's (62) is used by Black Ops (merged),
  Fable II, Far Cry 3, Mirror's Edge, Split/Second and SvR 2009, and was verified in Fable II, SvR 2009 and
  Split/Second.
- exp: one build (Mirror's Edge's, 55 instructions), used by Black Ops, Fable II, Far Cry 3, Mirror's Edge,
  Split/Second (two) and SvR 2009. Verified in Fable II, Split/Second and SvR 2009.

## Unproven binds (titles/<title>/progress.json "unproven", kept in db/library_progress.json)

- The Simpsons Game: its ten ring binds behind simpsons_ring_natives. Five are natives bound in no other title:
  D3D_AddCallsToPrimaryBuffer, D3D_KickOff, D3D_BlockOnFence, D3D_RingMakeSpace, D3D_BlockUntilIdle.
- Burnout Paradise: strchr 0x8278F150, toupper 0x82790458 (not in the published port's binds), and the XMA submits
  0x825E2290 and 0x886B0530. Its route never calls them.

## Character class: every input on every title's own table

Mirror's Edge's verify on 0.1.1204 counts 35,753 character class calls, 0 different. It binds masks 0x103, 0x107,
0x157, 0x4, 0x8 and 0x80; the count is not split by mask. The masks 0x117 and 0x157 are also bound in NFS Most
Wanted, The Simpsons Game and TDU. For them, `xdk_crt_limit_bench_<title> <image> 1 check` now runs every
character class function each title binds: crt_reference_models.py models them from tools/xdk_crt.py's
recognition into ANY360_CRT_REF_CTYPES. Each runs against the native on the title's own table, over -512..511
(the 256 of a byte, -1 and past either end) with the register's upper half zero, the sign's or random, then random
16-bit characters. This covers 0x117 and 0x157 in NFS Most Wanted and The Simpsons Game, and 0x157 in Mirror's Edge.
TDU has no image here. The switch (its own commit) stands only if every one of those checks gives 0 different.

## The group's first check run (2026-12-24 05:21): two fixes to the checks, no fix to a native

- XMemCpy (edge sizes), the checks of Crackdown, SvR 2009 and Far Cry 3: 3029 different each. Every printed one is
  r3 ~0 on the native side, a decline. The "size" in those lines is the bench's seed: seed 2 is 16 to 31 bytes. Above
  16 bytes, `XMemCpyAccepts` declines a destination and a source 1 to 3 apart mod 4; its binding then runs the
  title's code. That rule dates from the first XMemCpy native, not from main's word-order change (xapi.h is the same
  at group-1224's old base 65be0601 and at 9ebb883e). The edge calls draw random addresses, so about three calls in
  four fell under it. The check now runs the title's code for exactly the calls `XMemCpyAccepts` declines, as the
  binding does, and compares every byte of the others. The next run shows whether a byte difference with an equal r3
  hid among the unprinted ones.
- Character class "every character", Burnout Paradise 0x82793750 and Split/Second 0x980CF9A8: segfaults. The
  reference side reads first, and it read the locale at an address outside the image the check loads. Burnout
  Paradise's 0x82892CE8 is in default.xex; the check loads burnoutupdate_image.bin at 0x88000000. Split/Second's
  0x9812A538 is in skipper; the check loads splitsecond1_image.bin. Those modules' images are not loaded. Neither the
  title's code nor ours read outside the table: there is no table there. `crt_reference_models.py` now keeps only the
  functions whose locale (+200) and class table (-1024 to +128 KiB, every character the check passes) lie in the
  loaded image. Left out: Burnout Paradise's 4 in default.xex (masks 0x4, 0x8, 0x80, 0x107) and Split/Second's 2 in
  skipper (0x4, 0x80). The same code is checked on the same masks in the loaded modules, on their own tables.
