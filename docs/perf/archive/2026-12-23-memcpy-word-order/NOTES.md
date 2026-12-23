# memcpy, the forward copy, memmove and XMemCpy: the source read in the original's pieces (2026-12-23)

## The bug

The XDK's copies read their source in whole, naturally aligned pieces, from the first byte to the last (memmove's
backward copy from the last to the first):

- memcpy, both builds: CoD BO 825F8A40 (290 instructions, the same in Fable II, GTA IV, Far Cry 3, Burnout Paradise,
  Mirror's Edge, Split/Second and SvR 2009) and Crackdown 82ABDF90 (264, also Forza 2 and Sonic '06).
  - The destination is aligned to 8 first.
  - When the source agrees with it mod 8, every aligned doubleword is copied with `ld`/`std`.
  - When they differ by 4 mod 8, it copies with `lwz`/`stw`. Otherwise it copies bytes.
  - The 290 build adds a single `lwz` for a 4-byte head or tail.
  - There is no `dcbz`.
- The forward copy and memmove's backward copy align the destination to 4, then copy with `lwz`/`stw` when the source
  is aligned too, else with bytes.
- XMemCpy reads aligned 16-byte vectors (`lvx`, with `lvsl`/`vperm` when the two are not mutually aligned).

Since the first natives (2026-11-10, commits 5bca821f and 877e1fec, first tagged in v0.1.568), crt.h's `detail::Move`
and XMemCpy have copied differently:

- At 128 bytes or less, `Move` read the two ends of the range first, with loads that overlap.
- Above that, both used the host's `memmove`. With ERMS, that is `rep movsb` from 8 KB to 1.5 MB. Otherwise it loads
  the first and last 32 bytes up front and stores them last.

When another thread writes the source during the copy, the result can hold an aligned doubleword whose two parts come
from two different values of it. The title's own code never gives that.

This was found by reading vcruntime's `memmove` and the titles' code, not in game. The in-game verify cannot tell it
from an ordinary race (`2026-12-23-memcpy-verify-source`). It holds for every title that binds memcpy, the forward
copy, memmove, memcpy_s, memmove_s or XMemCpy.

## The race test (`xdk_memcpy_race_tests_<title>`, lot R, 2 jobs)

One thread rewrites the source's aligned doublewords in a loop. Each doubleword holds a counter byte eight times. The
other thread copies with:

- the title's own recompiled memcpy;
- the copy before this change;
- `MoveAscending`;
- `MoveDescending`.

After each copy it counts the destination's doublewords whose bytes differ. It counts words instead when the two
differ by 4 mod 8, because the title copies words there. Raw output: `xdk_memcpy_race_tests_codbo.txt`,
`xdk_memcpy_race_tests_svr2009.txt`.

| case (CoD BO build) | title's code | before | now |
| --- | --- | --- | --- |
| 262,160 bytes, 8 mod 16 apart | 0 in 696 copies | **4,078 torn** | 0 |
| 100 bytes, aligned | 0 in 427,184 | **45,685** | 0 |
| 100 bytes, 8 apart | 0 in 423,159 | **41,936** | 0 |
| 124 bytes | 0 in 424,618 | **18,089** | 0 |
| 4,100 bytes, 8 apart | 0 in 43,235 | **14,405** | 0 |
| both logged copies (14,864 and 262,160 at their offsets), 24, 40, 1,000 bytes, 4 mod 8 apart | 0 | 0 | 0 |

SvR 2009's build gives the same pattern: 3,783 torn at 262,160 bytes, 42,014 / 31,741 at 100, 14,600 at 124, and
18,357 at 4,100. The title's code and the new copies give 0 everywhere.

The tears show on this machine (7800X3D, vcruntime 14.51). They do not explain the logged differences of either
title:

- SvR 2009's two copies: destination 0xA3A3E0A0, sources 0xADD8D120 and 0xADD8EB00, 0 mod 16 apart.
- Black Ops' copies: 0x300D84E0 from 0x83F00200, 0 mod 16 apart.

At 0 mod 16 apart the old copy tore nothing in the race test (the two "logged copy" rows).

SvR's caller of the 262,160-byte copy is not found by reading. None of the 1,013 direct call sites of 8257B820 loads
0x40010 as a constant, so the size is computed. The verify's lines now carry the caller's address (lr), which names
it on the next run with the verify.

## The fix (crt.h: `MoveAscending`, `MoveDescending`)

Source pieces:

- One direction, each piece loaded once and stored once.
- Byte, halfword, word, then a doubleword, up to the source's 16-byte alignment.
- Then aligned 16-byte vectors, four at a time.
- Then a doubleword, a word, a halfword and a byte.

Each load is naturally aligned on the source, through a volatile access so that the compiler neither merges nor splits
it.

Stores:

| source and destination | stores |
| --- | --- |
| agree mod 16 | aligned 16-byte |
| differ by 8 | two aligned doublewords |
| otherwise | unaligned 16-byte |

The guarantee it rests on:

- Aligned loads and stores up to 8 bytes are single accesses on x86-64.
- Aligned 16-byte loads and stores (`movdqa`) are single accesses on CPUs with AVX: Intel SDM vol. 3A §9.1.1, and AMD
  APM vol. 2 §7.3.2.
- 32-byte accesses carry no such guarantee, so none is used.

What the original gives, and what this gives:

- Source agrees with the destination mod 8: every aligned doubleword is read whole, ascending. The original gives the
  same.
- They differ by 4 mod 8: every aligned word is read whole. That is the original's guarantee too.
- Any other difference: the original copies bytes and promises nothing beyond a byte. This copy still reads
  aligned pieces.
- memmove's backward copy (`MoveDescending`) reads descending, as the original, with the same pieces. It is safe for
  a destination above an overlapping source, because each piece is loaded before it is stored.
- XMemCpy: aligned 16-byte source vectors, as `lvx`.

Not kept: when the two differ by 4 mod 8, the destination gets unaligned 16-byte stores. The original stores words
there, so a thread reading the destination during the copy could see more mixing than with the original.

Correctness, all under lot R:

- `xdk_memcpy_builds_tests_codbo` and `xdk_memcpy_builds_tests_svr2009`: 601,587 calls each, 0 failing, through the
  ABI against the titles' code.
- `xdk_crt_limit_bench_*_check` for the 12 titles: all pass. These compare memcpy, the forward copy, memmove,
  memcpy_s, memmove_s and XMemCpy with each title's own code.
- `xdk_crt_tests`: 7,197,242 checks, 0 failing.
- `xdk_xapi_tests`: 1,815,301 checks, 0 failing.
- `host_xdk_crt_tests`: 833,861 checks, 0 failing.

## Natives that copied through the same path

| native | what it used | needs the fix | done here |
| --- | --- | --- | --- |
| memcpy (`CrtMemcpy`) | `Move` | yes | `MoveAscending` |
| forward copy (`CrtCopyForward`) | `Move` | yes (the original copies words) | `MoveAscending` |
| memmove (`CrtMemmove`), destination below | memcpy | yes | `MoveAscending` |
| memmove, destination above | `Move` | yes (the original copies words, descending) | `MoveDescending` |
| memcpy_s / memmove_s | memcpy / memmove | yes | through them |
| XMemCpy | host `memmove` | yes (the original reads 16-byte vectors) | `MoveAscending` |

Outside crt.h:

- The kernel's own copies in `layer/sys` (RtlCopyString's `memmove`, crypt.cpp) are Any360's system calls, not a
  title's code. They are not affected.
- zlib's window copy (zlib.h) copies inside its own window, which no other thread writes.

## Benchmark

`xdk_memcpy_word_order_bench_<title>` times three versions: the title's code, before, and now.

- Size by size: xdk_crt_bench's sizes plus 14,864 and 262,160, at varied alignments and 16-byte aligned.
- The three titles' mixes: varied, and rounded to 8.
- memmove's backward copy and XMemCpy: before and now.

Run in the suite slot: see "Run on lane A" below.

## The destination side (branch memcpy-destination-words)

A thread reading the destination during a copy must not see a piece half-written where the title's code writes it
whole. What the titles' code writes, read from the instructions (Black Ops' memcpy 825F8A40, SvR 2009's memmove
8257DDC0):

- memcpy: bytes up to the destination's 8-byte alignment, except one `lwz`/`stw` word when the destination is 4 mod 8.
  Then by the source's alignment: doublewords (`ld`/`std`) at 0 mod 8 apart, words (`lwz`/`stw`) at 4 mod 8, and
  otherwise bytes below 128 and, from 128, bytes up to the destination's 128-byte alignment then each destination word
  built from four `lbz` and stored with one `stw`. A last piece of exactly 4 bytes is one `stw` when the destination is
  word-aligned. So the destination's aligned words are written whole at every alignment in long copies.
- memmove's backward copy: bytes down to the destination's word alignment, then words (`lwz`/`stw` from an aligned
  source, else each built from four `lbz` and stored with one `stw`), then bytes.
- XMemCpy (xapi_reference.h): the head up to the destination's 16-byte alignment, then aligned 16-byte vectors
  (`stvx`) read from aligned source vectors (`lvx`, `vperm` when misaligned).

What crt.h now does (every store aligned on the destination and covering its piece whole):

| apart (mod 8) | source read | destination written |
|---|---|---|
| 0 (0 mod 16) | aligned pieces, aligned 16-byte vectors | the same pieces, aligned 16-byte stores |
| 0 (8 mod 16) | aligned pieces, aligned 16-byte vectors | the same pieces, two aligned doubleword stores a vector |
| 4 | bytes, then aligned words, each loaded once | bytes up to a word, a word up to a doubleword, then one aligned 8-byte store of two source words, a last word, bytes |
| 1, 2, 3, 5, 6, 7 | unaligned pieces (the title reads bytes there) | pieces aligned on the destination: 1, 2, 4, 8, aligned 16-byte stores, 8, 4, 2, 1 |

Both directions have the same forms (MoveApart4Ascending/Descending, MoveOnDestAscending/Descending). The 4 mod 8
copy was the gap of the first fix (unaligned 16-byte stores there); closing it costs the vectors there: two word
loads and one doubleword store per 8 bytes (the word-order bench's "4 mod 8" rows give the price).

Let go to the title's code (point 3): XMemCpy from 16 bytes with source and destination 1 to 3 mod 4 apart. The
function keeps both sides whole there (aligned `lvx` and `stvx`); crt.h's copy for that alignment reads the source
unaligned, so no proof covers the source side. XMemCpyAccepts declines those calls; the natives that copy inside
are not affected: the XAudio mix copies 16-byte-aligned sample blocks only (it checks `& 15`), DrawVerticesUP copies
through CrtMemcpy, which keeps every alignment (memcpy reads bytes there, so an unaligned source read is what the title
does too).

Destination-side race test (xdk_memcpy_race_tests, second part): one thread copies two sources in turn (all 0x11, all
0x22), a reader counts destination doublewords (words when not 0 mod 8 apart) wholly inside the copy that are neither.
Copiers: the title's memcpy, MoveAscending, MoveDescending, XMemCpy (when it takes the call); cases at 0 and 8 mod 16,
0 mod 8 from odd addresses, 4 mod 8 (13 to 262,160 bytes), odd and 2 mod 4. Fails if the title shows 0 mixed and a copy
of crt.h does not. The title's memmove and XMemCpy are not modelled in that program: their stores are compared by
reading above.

## All six copies beside the title's functions (xdk_copy_race_tests_<title>)

memcpy, the forward copy, memmove (destination below and above), memcpy_s, memmove_s (both) and XMemCpy, each beside
the title's recompiled function (tools/crt_reference_models.py, as xdk_crt_limit_bench), ours through the entry a bind
reaches (CrtMemcpy, CrtCopyForward, CrtMemmove, CrtMemcpyS, CrtMemmoveS, XMemCpy: Accepts included). Source side
(a writer of the source's doublewords) and destination side (a reader of the destination's doublewords, words when not
0 mod 8 apart). Cases: 0 and 8 mod 16, 0 mod 8 from odd addresses, 4 mod 8 (13, 117, 14,864 bytes), odd, 2 mod 4,
from 13 to 14,864 bytes. Fails where the title shows no torn or half-written piece and ours does.

- Crackdown (xdk_copy_race_tests_crackdown): all six originals (memcpy 82ABDF90, forward copy 82ABE3B0, memmove
  82AB5F10, memcpy_s 82AB61F0, memmove_s 82AB62C8, XMemCpy 827427F0).
- SvR 2009 (xdk_copy_race_tests_svr2009): memmove 8257DDC0 (it jumps to its memcpy 8257B820 below the source) and
  XMemCpy 8224BE28; its limit bench gains the two (memmove destination above, XMemCpy) against the natives.

The natives that copy inside are covered by these cases: DrawVerticesUP copies through CrtMemcpy (the memcpy rows),
the XAudio mix through XMemCpy (the XMemCpy rows, 0 mod 16).

## Run on lane A (2026-12-23 23:22-23:28, commit a92bfa84, the suite slot)

Built and run in one slot: the correctness tests one at a time (23 of 23 passed), the benches alone, then the full
suite. Outputs here: copy_race_tests_crackdown.txt, copy_race_tests_svr2009.txt, word_order_bench_codbo.txt,
word_order_bench_svr2009.txt, limit_bench_<title>_<function>.txt.

### Races: the six copies beside the title's functions

Cases a copy, per side; "torn" counts the cases with at least one torn or half-written piece read. Both programs print
0 cases where the title's function showed none and ours did.

| title | copy | side | cases | title shows torn pieces | ours shows torn pieces | ours declined (title's code) | ours torn where the title was not |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| Crackdown | memcpy | source | 10 | 6 | 3 | 0 | 0 |
| Crackdown | memcpy | destination | 10 | 6 | 0 | 0 | 0 |
| Crackdown | forward copy | source | 10 | 7 | 3 | 0 | 0 |
| Crackdown | forward copy | destination | 10 | 4 | 0 | 0 | 0 |
| Crackdown | memmove | source | 20 | 12 | 6 | 0 | 0 |
| Crackdown | memmove | destination | 20 | 10 | 0 | 0 | 0 |
| Crackdown | memcpy_s | source | 10 | 5 | 3 | 0 | 0 |
| Crackdown | memcpy_s | destination | 10 | 6 | 0 | 0 | 0 |
| Crackdown | memmove_s | source | 20 | 13 | 6 | 0 | 0 |
| Crackdown | memmove_s | destination | 20 | 10 | 0 | 0 | 0 |
| Crackdown | XMemCpy | source | 9 | 3 | 0 | 3 | 0 |
| Crackdown | XMemCpy | destination | 9 | 8 | 0 | 3 | 0 |
| SvR 2009 | memmove | source | 20 | 10 | 6 | 0 | 0 |
| SvR 2009 | memmove | destination | 20 | 7 | 0 | 0 | 0 |
| SvR 2009 | XMemCpy | source | 9 | 3 | 0 | 3 | 0 |
| SvR 2009 | XMemCpy | destination | 9 | 8 | 0 | 3 | 0 |

- Destination side: ours shows no torn piece in any case, the title's code does in most.
- Source side: ours shows torn pieces only where the title's code does too: source and destination an odd number or
  2 mod 4 bytes apart, where the title itself reads byte by byte or in pieces that cross a writer's doublewords.
- XMemCpy from 16 bytes 1 to 3 mod 4 apart is declined (the title's code runs it): 3 cases a side on each title.

### Speed

The word-order bench, 5 runs, the three titles' mixes (ns a call, the mean of the three; on both titles' memcpy):

| build | mix | title's code | before (torn) | now | now vs title | now vs before |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Black Ops (825F8A40) | varied | 108.91 | 5.84 | 21.93 | 4.97x | 0.27x |
| Black Ops (825F8A40) | rounded to 8 | 43.90 | 5.53 | 13.42 | 3.27x | 0.41x |
| SvR 2009 (8257B820) | varied | 107.59 | 5.69 | 21.50 | 5.00x | 0.26x |
| SvR 2009 (8257B820) | rounded to 8 | 43.37 | 5.61 | 13.27 | 3.27x | 0.42x |

- 0 memcpy rows and mixes slower than the title's code on either build; 0 B and 0 allocations a call over
  1,220,689,920 timed calls.
- Against the old copy, 0.26-0.42x: the price of whole destination words and of reading the source in the title's
  aligned pieces.

The limit bench (5 runs) on the copies the word-order bench does not time against the title's own code:

| title | function | sizes | title's code -> native, slowest row | fastest row |
| --- | --- | ---: | ---: | ---: |
| Crackdown | XMemCpy | 16-1048576 (12) | 2.93x (262144 B: 25992.77 -> 8877.25 ns) | 6.21x (16 B) |
| Crackdown | memcpy (plain forward copy) | 1-1048576 (14) | 1.26x (1 B: 5.55 -> 4.40 ns) | 25.28x (4096 B) |
| Crackdown | memcpy_s | 1-1048576 (14) | 3.23x (1 B: 18.83 -> 5.84 ns) | 27.40x (4096 B) |
| Crackdown | memmove (destination above) | 1-1048576 (14) | 2.25x (1 B: 13.77 -> 6.12 ns) | 8.85x (65536 B) |
| Crackdown | memmove_s (destination above) | 1-1048576 (14) | 2.54x (4 B: 18.81 -> 7.40 ns) | 9.08x (1048576 B) |
| SvR 2009 | XMemCpy | 16-1048576 (12) | 2.89x (16384 B: 1612.04 -> 558.24 ns) | 5.36x (128 B) |
| SvR 2009 | memmove (destination above) | 1-1048576 (14) | 2.00x (1 B: 13.93 -> 6.98 ns) | 8.68x (262144 B) |

Every row is at least as fast as the title's code (0 slower); every call compared, 0 different.
The earlier 22:27 run of the word-order bench (commit 35b92ec6, before the destination side) is kept as
bench_codbo.txt and bench_svr2009.txt: 5.3x and 3.6x the title, 0.3x and 0.5x the old copy. It did not time the
title's own memmove and XMemCpy.
