# 2026-12-23: zlib 1.2.3's inflate_fast native, twelve copies in ten titles

`any360/xdk/zlib_123.h`, one native with a build parameter (`InflateFast123Build`), its model
(`zlib_123_reference.h`), its binding (`ZlibInflateFast123`, `ANY360_XDK_BIND_ZLIB_INFLATE_FAST_123`; each title's line:
docs/NATIVE_FUNCTIONS.md). No game run was made: every figure here is from the titles' recompiled code run off the
game, on a Ryzen 7 7800X3D, lane B.

**Not bound while the empty call is under 1x**: a call that meets the end of its block at once and writes nothing takes
about 37 ns against the title's 34 (0.92x), on all twelve builds. No port adds its line until that is settled.

## The twelve copies

| Title | inflate_fast | instructions | called by inflate | registers kept | messages (far / distance / literal) | what else is its own |
|---|---|---:|---|---|---|---|
| Crackdown | 826AB8D0 | 310 | 826A9C38 | r16-r31 | 820E85FC / 820E85E4 / 820E85C8 | |
| Fable II | 82B59D28 | 298 | 82B53A40 | r16-r31 | 820F9D10 / 820F9CF8 / 820F9CDC | leaves no table entry below r1 |
| Far Cry 3 | 8368ABE8 | 281 | 83686EC0 | r17-r31 | 82177C70 / 8216E168 / 8216E14C | |
| Far Cry 3, zlib 1.2.5 | 83C391B8 | 286 | 83C34700 | r16-r31 | 83E6861C / 83E6863C / 83E68654 | bad mode 29; `sane` (state + 7104) |
| Forza 2 | 82802458 | 280 | 827FEE40 | r17-r31 | 8215C2FC / 8202DEC0 / 8202DEA4 | |
| GTA IV | 828087F0 | 310 | 82803DC0 | r16-r31 | 8207AAB4 / 8207AA9C / 8207AA80 | table entries: value, operation, bits |
| Mirror's Edge | 827FDF40 | 306 | 827F0788 | r16-r31 | 821CC41C / 821CC404 / 821CC3E8 | |
| Sonic '06 | 826DD850 | 280 | 826DC180 | r17-r31 | 82054D24 / 82054D0C / 82054CF0 | the instructions of Forza 2's |
| Split/Second | 8888A498 | 278 | 88885630 | r16-r31 | 88E9BAE4 / 88E9BB04 / 88E9BB1C | |
| Split/Second | 88D9F778 | 276 | 88D7FFE0 | r16-r31 | 881B15B8 / 881498D0 / 881498B4 | the first one's instructions, two registers swapped |
| SvR 2009 | 8246EE60 | 306 | 82455618 | r16-r31 | 8205BCF0 / 8205BCD8 / 8205BCBC | |
| Test Drive Unlimited | 8260C7A0 | 282 | 82608478 | r17-r31 | 82BA1860 / 82BA1880 / 82BA1898 | |

The rest is the same in all: the values written, the refill rule (two bytes under 15 bits), the exit (whole unused bytes
given back), mode 11 at the end of a block and 27 after a bad code (29 in zlib 1.2.5), the last table entry read left as
a word at r1 - 144 (but Fable II's), the registers and the return address below r1. Nothing is returned; inflate()
loads all it uses again from the stream and the state. The brief's "operation, bits, value" holds for eleven of the
twelve: GTA IV's entries are value, operation, bits. These differences are `InflateFast123Build`'s eight values.

## Proof

- `xdk_zlib_123_tests`: native against model over the whole guest memory, in the four forms the builds have: blocks that
  end, blocks that run on into random bytes, distances too far back, tables with corrupted entries, every distance of 1
  to 40, 14 states it declines (nothing written). 0 different.
- `xdk_zlib_123_builds_tests_<title>_<address>`, twelve: native against the title's own recompiled function, the stack
  below r1 and r12 included: 2,993 calls alone; then the title's own whole inflate() with its own inflate_fast against
  the same inflate() with the native: 260 streams a title (stored, fixed, dynamic, mixed; whole, in parts, one output
  buffer used again, output running up to its own input; a fifth corrupted), the stream, state, window, stack, output
  and return code compared after each call. 0 different, none declined.
- `host_xdk_zlib_123_verify_tests`: the binding in native mode, a declined call, and the verify mode, which reports 0
  with a stand-in that does the same and 1 when it writes one byte otherwise in the output, the stream, the message,
  the state, the saved registers or the return address.
- Nothing is handed back mid-way, unlike the 1.1.4 native: the native has a plain loop that does what the PowerPC does
  step by step, errors included, so it finishes every call it takes.

What the tests could not show: where the function itself would not end or would leave the tests' memory (corrupted
tables only) the call is not compared. Crackdown's and Mirror's Edge's inflateInit2_ take no window bits and Fable II's
refuses negative ones; the tests make a raw stream there by clearing the state's `wrap`, as a raw init leaves it.

## Times

ns a call, the title's recompiled code -> Any360's, the best of two runs (`xdk_zlib_123_bench_<title>_<address>_run<N>.txt`,
which also have 64 and 4,096 symbols and the lower bound); 0 bytes in 0 allocations a call on every row.

| Title, copy | 8 symbols, mostly literals | 512, mostly literals | 512, half matches | 512, mostly matches | 512, half matches, ns a byte | speed, all 12 shapes |
|---|---:|---:|---:|---:|---:|---:|
| Crackdown 826AB8D0 | 151 -> 102 | 7277 -> 1788 | 16250 -> 2588 | 28402 -> 3875 | 1.48 -> 0.24 | 1.5x to 7.3x |
| Fable II 82B59D28 | 136 -> 103 | 6306 -> 1789 | 15726 -> 2579 | 27419 -> 3870 | 1.43 -> 0.23 | 1.3x to 7.1x |
| Far Cry 3 8368ABE8 | 151 -> 102 | 7232 -> 1783 | 16750 -> 2630 | 29305 -> 3900 | 1.52 -> 0.24 | 1.5x to 7.5x |
| Far Cry 3 83C391B8 | 147 -> 104 | 6929 -> 1782 | 15063 -> 2555 | 27834 -> 3887 | 1.37 -> 0.23 | 1.4x to 7.2x |
| Forza 2 82802458 | 152 -> 102 | 7312 -> 1766 | 16776 -> 2581 | 28032 -> 3872 | 1.53 -> 0.23 | 1.5x to 7.2x |
| GTA IV 828087F0 | 154 -> 104 | 7310 -> 1708 | 16342 -> 2564 | 29345 -> 3924 | 1.49 -> 0.23 | 1.5x to 7.5x |
| Mirror's Edge 827FDF40 | 153 -> 102 | 7379 -> 1752 | 16753 -> 2610 | 28434 -> 3838 | 1.52 -> 0.24 | 1.5x to 7.4x |
| Sonic '06 826DD850 | 152 -> 102 | 7284 -> 1770 | 16562 -> 2588 | 28337 -> 3850 | 1.51 -> 0.24 | 1.5x to 7.4x |
| Split/Second 8888A498 | 142 -> 101 | 6699 -> 1770 | 15199 -> 2602 | 25418 -> 3880 | 1.38 -> 0.24 | 1.4x to 6.6x |
| Split/Second 88D9F778 | 144 -> 103 | 6897 -> 1794 | 15148 -> 2605 | 25912 -> 3916 | 1.38 -> 0.24 | 1.4x to 6.6x |
| SvR 2009 8246EE60 | 153 -> 101 | 7269 -> 1784 | 16376 -> 2608 | 27766 -> 3886 | 1.49 -> 0.24 | 1.5x to 7.1x |
| Test Drive Unlimited 8260C7A0 | 153 -> 104 | 7361 -> 1797 | 16595 -> 2602 | 28478 -> 3902 | 1.51 -> 0.24 | 1.5x to 7.3x |

Slowest single run of all: 1.32x (Fable II, 8 symbols, mostly literals). One shape is slower than
the original on all twelve builds: a call that meets the end of its block at once and writes nothing, about 34 -> 37 ns
(0.92x); calls of 1 and 2 symbols are 1.03x to 1.8x (a later bench, its raw files not here yet).

### What was kept, what was not

The native inside Forza 2's inflate() on its real files, ns a byte written, streams of 64 KB and more in one call
(`literals_a_refill.txt`, two rounds, and a first one of the same day):

| Literals taken before the next refill | first round | round 1 | round 2 |
|---|---:|---:|---:|
| 1 | 1.78 | 1.75 | 1.83 |
| 2 (kept) | 1.69 | 1.64 | 1.77 |
| 3 (the first version) | 1.75 | 1.75 | 1.88 |

Two are ahead each time, by 3% to 6%. Under 64 KB the three are within the noise (something else ran on the machine in
round 2).

Copies in blocks of 16 bytes kept: a byte at a time the calls of 64 symbols and more take 1.1x to 2.0x as long
(`copy_a_byte_at_a_time.txt`; both sides of that measure took three literals a refill).

### The empty call (0.92x)

A call that meets the end of its block at once happens when inflate()'s input or room runs out exactly there and a later
call goes on. In Forza 2's 270 sample streams, with the native:

| Input a call of inflate() | calls of inflate_fast | empty | share of the time |
|---|---:|---:|---:|
| the whole stream | 474 | 0 | 0% |
| 32 KB | 680 | 0 | 0% |
| 4 KB | 2,512 | 0 | 0% |

**Provisional**: the counter has not yet been checked against a stream built to have an empty call. The sample is Forza 2's
files only, and says nothing of play.

Entry paths tried for it, medians of Fable II and Forza 2 (the title's code: 35.0 ns):

- the plain loop inlined in the native: slower on every shape (8 symbols, mostly literals: 103 -> 174 ns). Rejected.
- the state's values passed to the plain loop, not read twice: exact on both titles, the empty call 37.5 -> 36.9 ns, still
  under 1x; calls of 64 symbols and more 5% to 9% slower (first reading, lot C cores). Rejected.
- the end of the block answered before the output's and the window's checks: not measured yet. A first run failed to
  compile and timed the variant above in its place; its figures are not used. (`entry_paths_first_reading.txt`, those lines
  marked INVALID.)

## Could a host library do the whole inflate() instead?

Asked first, before the hand-written loop was optimised. `inflate_libraries.cpp` runs Forza 2's own inflate(), the same
with the native, and the libraries, on the same calls.

What the repository and the ReXGlue SDK have: miniz 1.15 (`sdl3/src/video/miniz.h`, public domain), stb_image's decoder
(public domain) and `any360::sys::Inflate`; the last two only take a whole stream. zlib is not there; zlib 1.3 was
measured from a DLL already on the machine, as a yardstick. Nothing was added.

**zlib-ng and libdeflate were not timed.** Neither is vendored and neither was found on the machine; a download needs the
owner's agreement. So there is no speed figure for them here.

- libdeflate (MIT) takes whole streams only: it cannot serve the callers that give or take a stream in parts.
- zlib-ng (zlib licence) could be faster than zlib 1.3, which was not measured. It has the same problem as zlib 1.3: it
  keeps its state outside guest memory.

Speed, ns a byte written (best of two runs), 270 raw streams from Forza 2's 755 .zip files:

| Streams, calls | original | with Any360's inflate_fast | zlib 1.3 | miniz 1.15 | any360::sys::Inflate | stb_image |
|---|---:|---:|---:|---:|---:|---:|
| under 4 KB, one call | 12.11 | 9.71 | 4.04 | 4.56 | 4.88 | 4.42 |
| under 4 KB, 4 KB of input a call | 12.18 | 9.80 | 4.05 | 4.53 | - | - |
| under 4 KB, 8 bytes of output a call | 27.51 | 27.37 | 6.58 | 5.23 | - | - |
| 4 to 64 KB, one call | 4.52 | 2.02 | 1.97 | 2.05 | 2.67 | 1.73 |
| 4 to 64 KB, 4 KB of input a call | 4.94 | 2.18 | 2.04 | 2.07 | - | - |
| 4 to 64 KB, 8 bytes of output a call | 19.86 | 19.93 | 3.75 | 2.71 | - | - |
| 64 KB and more, one call | 4.42 | 1.70 | 1.63 | 1.72 | 2.46 | 1.82 |
| 64 KB and more, 4 KB of input a call | 5.59 | 2.26 | 2.11 | 2.09 | - | - |

A library's time has its init, its allocation and its end in it; the title's own has inflate() alone, without
inflateInit2_. It matters under 4 KB only, and there in the libraries' favour if corrected.

`inflate_libraries.cpp` is kept to be read: it was built by hand beside the title's harness (a timed copy of
`xdk_zlib_123_inflate.h`, SDL3's miniz with one declaration added, stb_image, zlib1.dll), and is in no target.

Allocations a stream: none for the original and the native (the title's allocator gives its state and window); 7,152 B
(39,920 B with a window) in 1 to 2 for zlib 1.3; 43,792 B in 1 for miniz.

Equality, call by call against Forza 2's own inflate() (`inflate_libraries_equal.txt`, 250 streams a row):

- **zlib 1.3**: the return code, the input used, the output count and the bytes are equal after every call on valid
  streams, whole, in parts and 8 bytes at a time (524,849 calls), msg and data_type too. Two points fail. `adler`
  differs on every raw stream (1.2.3's reset sets it to 1, zlib 1.3 leaves it), on none with a header; the one caller
  seen to read it (Crackdown 0x8253D358) opens its stream with a header, so no caller seen would notice. On corrupted streams taken 8 bytes of output a call, 5 of 250 get their error from
  another call than the original's.
- **miniz 1.15**: equal on valid streams given whole. In parts it reads input ahead: 96 of 250 valid streams stop at a
  call whose avail_in is not the original's, 250 of 250 at 8 bytes of output a call. On corrupted streams the return
  code, the counts and msg differ. data_type differs from the original's too.

What no library can give, whichever it is:

- the guest's own state. inflate() keeps mode, bit buffer, tables and window in guest memory; a library keeps its own,
  so guest memory differs after every call, and the window is not asked of the title's allocator. A stream could not go
  back to the title's code half-way (a declined call, a save state, inflateReset by the title's code);
- its life. The library's state would have to follow the guest stream's address: freed without inflateEnd, copied, or
  reused by another stream, it would leak or be taken for the wrong one.

A call that takes a whole stream has none of that. Six of the call sites read are init, one inflate(Z_FINISH), end
(Crackdown 1, Test Drive Unlimited 1, Forza 2 2, Mirror's Edge 1, Far Cry 3 1). How much of the data goes through them
was not measured (it takes game runs). The others go in parts: 4 KB to 32 KB of input at a time, some one byte at a
time, 8 bytes of output at a time in one of Forza 2's, over its own input in one of Crackdown's.

What callers read after a call: the return code, next_in, avail_in, next_out, avail_out, total_out, msg and, in
Crackdown, adler. None seen reads data_type or the window; none calls inflateSync, inflateCopy or inflateSetDictionary.

**The hand-written inflate_fast is kept**: from 4 KB a stream it brings the title's own inflate() within 2% to 7% of
zlib 1.3, with no state of its own, no allocation, and every byte of guest memory as the title leaves it.

## Where the code comes from

- **zlib 1.3**: no code copied, no source read. It was only run, as a DLL that comes with Git (`zlib1.dll`, zlib licence),
  and its results and times compared. The DLL is not in the repository.
- **The native and its model** (`zlib_123.h`, `zlib_123_reference.h`): written from the titles' PowerPC code. No zlib source
  file was opened.
- **The tests' table builder** (`InflateTable` in `xdk_zlib_123_streams.h`): follows zlib 1.2.3's `inflate_table`
  (inftrees.c, Copyright (C) 1995-2005 Mark Adler, zlib licence) step by step, written from memory of it, not from a
  file. It is marked there as an altered form. Tests only: nothing a title links has it.
- **miniz 1.15 and stb_image** (public domain): compiled from the copies in SDL3 and the ReXGlue SDK for the comparison
  only, not added.

## Would the whole inflate() be worth a later step?

With the native, ns a byte inside inflate_fast and outside it (headers, table building, stored blocks, the last bytes):

| Streams, one call | inside | outside |
|---|---:|---:|
| under 4 KB | 1.43 | 8.27 |
| 4 to 64 KB | 1.40 | 0.63 |
| 64 KB and more | 1.44 | 0.23 |

A load of 100 MB of large streams takes about 442 ms in the title's code, 170 ms with the native, 163 ms with zlib 1.3
whole: 7 ms more to win. Not worth it for loads. Two cases would gain: streams under 4 KB (9.7 ns a byte against 4.0; the
time is the table building, inflate_table, which could be a native of its own) and callers that ask for a few bytes at
a time, which never reach inflate_fast (27 and 20 ns a byte against 6.6 and 3.8). Forza 2's files hold 132,240
streams, about 4,700 of them under 4 KB. In play it does not count: Fable II spends 6.5 ms in zlib in 60 s (its port's figure).
