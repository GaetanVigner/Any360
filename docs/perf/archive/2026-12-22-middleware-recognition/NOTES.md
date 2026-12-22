# Middleware recognition across the titles (2026-12-22)

A recognition pass for the third-party middleware the 14 titles link (Lua, zlib, Boost, CRIWARE, Havok, Bink and
whatever else has clear evidence), so that it is counted apart from the game's own code and, where several titles
share it, decompiled once. Data and tooling only: no native, no C++ build, no game launched.

## What was added

- `titles/<title>/modules.json`: 58 new ranges in 13 titles (none in simpsons, whose Lua and Havok were already
  ranged), each with its entry in `titles/<title>/library_evidence.json` (window, `proof` regular expression, and an
  `evidence` sentence with the strings, the cross-title matches and the version evidence). `tools/library_ranges.py`
  reproduces every new range from its evidence, in every title. Over all the earlier entries the changed end rule
  (below) moves no range; two earlier ranges were already set by hand apart from their evidence and stay as they were
  (crackdown's D3D runtime from 0x826AC6C8, as its comment says; mirrorsedge's PhysX from 0x82B5F4A0, where its
  evidence window would start the range at 0x82B50B38, inside the zlib 1.1.x range added here: a re-run of that
  title's evidence has to keep PhysX's hand-set start).
- `tools/library_progress.py`: middleware categories `Lua`, `Havok`, `Bink`, `CRI`, `Boost`, `FMOD`, `PhysX`,
  `other middleware` (SpeedTree, Kynapse, Massive, GameSpy), counted per title in `db/library_progress.json` and
  `db/platform_functions.json` under `middleware`, apart from the platform categories (the `all` row and the ported
  percentages are unchanged in meaning). zlib and libpng ranges keep the platform category `libpng / zlib` (kind
  `library`: Any360 has a zlib native, `inflate_fast`). `category_of` now tests the middleware names first ("CRI
  Audio" would otherwise fall under the XDK audio category) and counts ranges of kind `middleware` as well as
  `library`; svr2009's two zlib / libpng ranges of kind `middleware` are therefore now counted in `libpng / zlib`.
- `docs/ROADMAP.md` (tools/native_roadmap.py) shows the middleware functions by title.
- `tools/library_ranges.py` takes several images with their load addresses (`path@0x88000000;...`: Split/Second's
  and Burnout Paradise's XEX DLLs) and, when the function after the last proven one starts beyond the window (the end
  of a code module), ends the range at the last proven function; `-` for the image when none is at hand (nfsmw). `tools/library_scan.py`: `string_references` takes
  the image's base, and `ANY360_LIBRARY_SCAN_CACHE` moves the scan cache out of `out/`.
- `tools/test_library_progress.py`: the new categories, every middleware / library range of every title has a
  category, no two ranges of a title overlap, and the middleware counts of `platform_functions.json` are the
  snapshot's. Passed; `tools/test_inventory_modules.py` passed. Only Python tools and data changed, so
  `layer\sys\test.ps1` was not run.

## Method

1. Strings: the code's references to strings (lis/addi pairs into the decrypted image), matched against each
   middleware's own messages: Lua's lexer, parser, VM and library errors (101 patterns), zlib's inflate messages,
   libpng's, Havok's timer names (`Tt...`, `Lt...`), source paths (`\hk*.cpp`) and version strings, Bink's header
   errors and mutex names, CRI's `E<yymmdd><nn>` error codes and `CriAu*` / `CriSr*` names.
2. Cross-title shape: a function (14 instructions or more, mnemonics only) counts for a middleware when the same
   function sits within 150 functions of that middleware's string-proven code (or its earlier curated range) in at
   least two other titles, is not in any title's platform library range nor in another library's or middleware's
   range (Kynapse sits beside Havok in Crackdown and Fable II; without that exclusion Fable II's Kynapse agents were
   taken for Havok), and occurs at most 3 times in any title.
3. Windows: proven functions clustered with at most 40 unproven functions between them (80 for Lua, Havok and CRI,
   whose copies have long runs of small functions without strings); a window needs 3+ string-proven functions (4 for
   Lua; zlib 2, or 1 with 3 shape matches) or 20+ shape matches at 30% density. Windows were clipped at every existing
   range. The range is then `tools/library_ranges.py`'s: first to last proven function.
4. Reviewed by hand, rejected: Havok class registrations in each title's static-initializer area (crackdown, fable2,
   tdu, simpsons, sonic06, farcry3, splitsecond: short functions mixed with the game's own static constructors),
   Crackdown's ray-cast wrapper (the game's own `HK_TIMER` names), Split/Second's Havok settings and export user data
   (game code naming Havok), Fable II's 0x822279A0 Lua window (Lua core mixed with the game's bindings), one 9-function
   Havok memory window in Fable II. Cut after their last function proven by their own strings or by the other titles'
   Havok: Fable II's largest Havok window at 0x82E630B0 (after it, functions matching only code outside the other
   titles' Havok, then Kynapse's `CFleeAgent` / `CHideAgent` from 0x82E69FD8) and Sonic's first at 0x8289A0C0 (after
   the Havok key check `CLIENT.Ph.SEGA_SONIC_04`). Split: Fable II's zlib around the game's file system (LHVFS,
   0x82B551C0-0x82B57438) that sits between its inflate and inflate_fast.
5. Strings of each range not matching its own library's patterns were listed, range by range, for every new range:
   none is the game's, but for Fable II's zlib (the LHVFS code, split out) and Sonic's CRI range (one function in
   the CRI sound renderer refers to a D3DX message by a lis/addi coincidence). Far Cry 3's Havok `CoverType` sits in
   a Havok reflection function beside `hkpConstraintInstance` and `hasVtable` (the title's class registered with
   Havok's serializer), left in.
6. nfsmw: its decrypted image is not on this machine, so its evidence is shape only: 95 of 306 functions at
   0x82368240 are identical to the Lua 5.0 copies of crackdown, simpsons and sonic06.

Precision over recall: each range runs from its first to its last proven function, so the counts are a floor. The
Havok 5.x / 2010 ranges of Fable II, Split/Second and Far Cry 3 are the least dense (11-20% of their functions proven:
Havok 5 and 2010 share few functions with the 3.x/4.x copies of the other titles); their unproven functions carry no
string of the game, only Havok's own (`ContactMgr`, `<hkpackfile`, `Debug Display`).

The refresh of `db/library_progress.json` also moved counts unrelated to this pass, read anew from the title
repositories: fable2's D3D runtime bound 2 -> 3, crackdown's libpng / zlib 1 verified.

## Title x middleware

Functions are those of the title's ranges (new and earlier ones). Static calls: call sites in the generated code from
outside the middleware's ranges into them (entry functions / calling functions in brackets).

| title | middleware | version | functions | static calls | evidence |
|---|---|---|---:|---:|---|
| sonic06 | Lua | 5.0 | 375 | 1,492 (52 / 467) | Lua messages; `$Lua: Lua 5.0 Copyright (C) 1994-2003`; 42% of its functions identical to other titles' Lua |
| sonic06 | Havok | 3.x (version table 3.0.0, 3.1.0) | 2,147 | 674 (170 / 466) | timer names, `.\error\hkError.cpp`; 66% identical to Crackdown's / TDU's Havok |
| sonic06 | CRI (CRIWARE) | CRI Audio 2.02.11, criHeap 0.84.01, CRI Base 1.00.04 | 541 | 10 (10 / 9) | referenced version strings; `E2006060500A:Can not find specified cue`, `CriAuList`, `CriSrVoiceReg...` |
| sonic06 | zlib | 1.2.3 | 8 | 3 | inflate's messages (1.2 layout); `inflate 1.2.3 Copyright 1995-2005` |
| crackdown | Lua | 5.0.2 | 600 (earlier) | 872 (32 / 358) | earlier range |
| crackdown | Havok | not established (no version table; 2/3 of it identical to sonic06's 3.x) | 2,699 (earlier) | 1,650 (240 / 748) | earlier ranges |
| crackdown | Bink | | 127 (earlier) | 28 | earlier range |
| crackdown | zlib | 1.2.3 | 9 new (+194 libpng 1.0.5 / zlib 1.1.4) | 188 | inflate 1.2.3 at 0x826A9C38, identical to GTA IV's and 8 other titles' |
| simpsons | Lua | 5.0.2 | 883 (earlier) | 1,054 | earlier range |
| simpsons | Havok | 4.1 (version table to 4.1.0-r1) | 6,638 (earlier) | 1,518 | earlier range |
| tdu | Havok | not established (as crackdown's) | 8,156 (earlier) | 921 | earlier ranges |
| tdu | Bink | | 205 (earlier) | 11 | earlier range |
| tdu | zlib | 1.2.3 | 67 | 22 | inflate / inflate_fast messages, `1.2.3` referenced |
| codbo | Bink | | 130 | 45 (19 / 8) | `Not a Bink file.`; 90% identical to the other titles' Bink |
| codbo | zlib | 1.2.3 | 32 | 19 | inflate's messages, `1.2.3` referenced |
| mirrorsedge | Bink | | 107 | 38 | 81% identical |
| mirrorsedge | zlib | 1.2.3 (x2), 1.1.x | 16 + 18 + 28 (+84 libpng 1.0.5 / zlib 1.1.4 earlier) | 91 | inflate messages; the 1.1.x copy is the functions of Fable II's and SvR's libpng / zlib ranges: the zlib 1.1.x that D3DX bundles with libpng 1.0.5, here just outside Mirror's Edge's D3DX range (five other titles count it inside theirs) |
| splitsecond | Havok | 5.5.0 (newest of its version table) | 4,603 | 3,148 (434 / 1,348) | timer names, `hkClass`, packfile XML; source paths under `d:/projects/splitsecond` |
| splitsecond | Bink | | 132 | 29 | 88% identical |
| splitsecond | zlib | 1.2.3 | 70 + 18 + 21 | 91 (with libpng) | inflate messages, `1.2.3` referenced |
| splitsecond | libpng | 1.2.35 | 307 | | libpng messages; `libpng version 1.2.35 - February 14, 2009` |
| svr2009 | Lua | 5.1 | 104 new (+443 earlier) | 942 | Lua 5.1 parser / undump messages |
| svr2009 | zlib | 1.2.3 | 20 new (+237 earlier, kind middleware) | 60 | inflate_fast messages, functions identical to Fable II's / Mirror's Edge's |
| svr2009 | Bink | | 110 (earlier) | 16 | earlier range |
| burnoutparadise | Lua | 5.1 (DEFAULT.XEX), 5.1.3 (BURNOUTUPDATE.XEX) | 551 + 122 + 458 | 602 (103 / 339) | Lua messages only (0% identical to the other titles: another compiler build); `$Lua: Lua 5.1.3` |
| burnoutparadise | zlib | 1.1.3 (each image) | 17 + 17 | 10 | 1.1 layout, `1.1.3` referenced |
| fable2 | Havok | 5.1.0 | 4,885 | 1,372 (244 / 685) | timer names, `..\ExternalLibs\Havok-5_10\Source`, `Havok-5.1.0-r1`, Havok Animation key |
| fable2 | Lua | 5.1.2 | 369 + 439 | 2,668 (131 / 1,685) | Lua messages, `$Lua: Lua 5.1.2` |
| fable2 | Bink | | 104 | 19 | 84% identical |
| fable2 | zlib | 1.2.3 | 17 + 20 (+346 libpng / zlib earlier) | 111 | inflate messages, `1.2.3` referenced |
| farcry3 | Havok | 2010.2.0 | 2,242 | 4,180 (408 / 1,775) | `hk_2010.2.0-r1`, timer names, `System\Error\hkError.cpp` |
| farcry3 | Lua | 5.1 (with Dunia's `__nativedata` / `compatTags`) | 552 | 4,560 (78 / 1,318) | Lua messages, `Lua 5.1` |
| farcry3 | Bink | | 136 | 29 | Bink mutex names, header errors |
| farcry3 | zlib + libpng | zlib 1.2.3 and 1.2.5, libpng 1.2.15 | 31 + 78 + 182 | 54 | `1.2.5`, `1.2.15` referenced |
| forza2 | Lua | 5.1.1 | 310 + 149 + 16 | 7,668 (74 / 3,562) | Lua messages, `$Lua: Lua 5.1.1` |
| forza2 | Bink | | 133 | 24 | 72% identical |
| forza2 | zlib | 1.2.3 | 30 | 10 | inflate messages |
| gta4 | Bink | | 130 | 22 | 64% identical |
| nfsmw | Lua | 5.0 (by shape) | 306 | 826 (35 / 276) | no image: 95 functions identical to crackdown's, simpsons' and sonic06's Lua 5.0 |

Found but not ranged (evidence too thin for a range, or no code reference):
- Boost (sonic06): only RTTI names (`boost::bad_weak_ptr`, `boost::function`, `checked_delete<...KynapseSystem>`):
  header-only templates inlined into the game's code, no out-of-line cluster.
- CRI ADX decoder and CRI File System (sonic06): `criAdxDec/XBOX360 Ver.0.10`, `CRI File System/XBOX360 Ver.0.05.00`
  are in the image but no code refers to them; Sonic's CRI range covers CRI Audio, the sound renderer, criHeap and
  CRI Base.
- zlib 1.2.3 in GTA IV (inflate 0x82803DC0, inflate_fast 0x828087F0: the functions between are not proven).
- libpng 1.0.5 and zlib 1.1.4 inside each title's D3DX range (crackdown, forza2, simpsons, sonic06, splitsecond,
  mirrorsedge): D3DX's own copy (D3DXCreateTextureFromFile reads PNG), counted with D3DX.
- FMOD (forza2, splitsecond; ranged in svr2009), Scaleform GFx (fable2, splitsecond), DemonWare and LZO-Professional
  2.02 (codbo), Quazal Net-Z (splitsecond, farcry3), Kynapse (fable2, sonic06; ranged in crackdown), IJG libjpeg 6b
  (`Copyright (C) 1998, Thomas G. Lane`: crackdown, simpsons, sonic06, fable2, farcry3, forza2, mirrorsedge,
  splitsecond, svr2009; burnout's 1996 build), Ogg Vorbis (farcry3 `Xiph.Org libVorbis I 20070622`), RenderWare Audio
  (burnoutparadise): present by their strings, left for a later pass.
- nfsmw: its decrypted image is not on this machine (its dumper would have to be built), so its other middleware,
  if any, has no string evidence; only its Lua 5.0 copy is proven, by shape.

## New counts per title (db/platform_functions.json after `library_progress.py --refresh`)

| title | middleware functions | libpng / zlib |
|---|---|---:|
| crackdown | Lua 600, Havok 2,699, Bink 127, other 1,875 | 194 -> 203 |
| simpsons | Lua 883, Havok 6,638 | - |
| tdu | Havok 8,156, Bink 205 | 0 -> 67 |
| codbo | Bink 130 | 0 -> 32 |
| mirrorsedge | Bink 107, PhysX 4,831 | 84 -> 146 |
| splitsecond | Havok 4,603, Bink 132 | 0 -> 416 |
| svr2009 | Lua 547, Bink 110, FMOD 1,867, other 1,214 | 0 -> 257 (its two earlier middleware-kind ranges now counted) |
| burnoutparadise | Lua 1,131 | 0 -> 34 |
| fable2 | Lua 808, Havok 4,885, Bink 104 | 346 -> 383 |
| farcry3 | Lua 552, Havok 2,242, Bink 136 | 0 -> 291 |
| forza2 | Lua 475, Bink 133 | 0 -> 30 |
| gta4 | Bink 130 | - |
| sonic06 | Lua 375, Havok 2,147, CRI 541 | 0 -> 8 |
| nfsmw | Lua 306 | - |

## Decompile once: ranking

By how many titles share it: zlib (11), Bink (10), Lua (9), Havok (7), then CRI, FMOD, PhysX and the others (1 each so
far). By static calls into it: Lua (20,684), Havok (13,463), zlib (659), Bink (261), CRI (10).

| middleware | titles | versions | functions (all titles) | static calls | copies alike? |
|---|---:|---|---:|---:|---|
| Lua | 9 | 5.0 line: 5.0 (sonic06), 5.0.2 (crackdown, simpsons), 5.0 by shape (nfsmw); 5.1 line: 5.1 (svr2009, farcry3 with Dunia's own extensions, burnout's launcher), 5.1.1 (forza2), 5.1.2 (fable2), 5.1.3 (burnout's update) | 5,677 | 20,684 | 24-46% of each copy identical to another title's (Burnout's 0%: another compiler build); open source (MIT) |
| Havok | 7 | 3.x (sonic06; crackdown and tdu alike), 4.1 (simpsons), 5.1.0 (fable2), 5.5.0 (splitsecond), 2010.2.0 (farcry3) | 31,370 | 13,463 | 66-78% among the 3.x-era copies, 15-29% for 4.x / 5.x / 2010 |
| zlib (and libpng) | 11 | zlib 1.2.3 nearly everywhere, 1.1.3 (burnout), 1.2.5 (farcry3), 1.1.x beside libpng | 1,867 | 659 | 23-99%; open source; `inflate_fast` already native |
| Bink | 10 | one SDK line (Far Cry 3's build newer) | 1,314 | 261 | 64-90% identical (Far Cry 3's 28%) |
| CRI (CRIWARE) | 1 | CRI Audio 2.02.11 | 541 | 10 | sonic06 only |

Next step, by that ranking: Lua first (most calls, nine titles, two release lines, source available: a native Lua 5.0
and 5.1 built from the reference sources, matched function by function against the titles' copies, with the guest's
lua_State layout kept; the patch versions differ little within a line), then zlib (most titles, small, open, already
started), then Bink (ten titles, nearly identical copies, few calls: one decompiled copy covers all but Far Cry 3).
Havok has the most functions but splits into five versions; its 3.x-era copies (crackdown, tdu, sonic06: two thirds
identical) are the one Havok worth doing once.

Scratch scripts and intermediate data (not in the repository): F:\Crackdown\scratch\middleware (recognition
`scripts/recog3.py`, `final.py`, `gen.py`, `assemble.py`, `write.py`, call counts `calls.py`).
