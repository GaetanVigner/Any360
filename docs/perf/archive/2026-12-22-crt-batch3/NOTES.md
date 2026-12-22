# crt-batch3: wcsstr in one pass, long strings on AVX2 lines, merged builds recognised

## What was picked, and why

The open rows of the second batch (docs/perf/archive/2026-12-22-crt-batch2/LIMITS.md), in the order the batch was
given:

1. wcsstr, open at every length and slower than the host's wcsstr (16.89 against 3.07 ns at 16 elements): it found
   the needle's terminator, then the string's, before it searched.
2. The long strings: strlen (the build that reads words) from 256 bytes (the host's memchr, about 30 B/ns), wcschr
   from 64 elements and strchr from 256 bytes (one aligned 16-byte block a step, about 17 B/ns), against bounds of
   64-115 B/ns.
3. The asin / acos cores of Test Drive Unlimited and Black Ops, not recognised: the recompiled code merges each core
   with the function after it (a register save helper), so the function's digest is not the core's.
4. Then: the newer sin / cos / atan2 / log builds, Mirror's Edge's ASCII `_wcsicmp` and `_fpclass`. Mirror's Edge's
   `_wcsicmp` is done (below); the others are left for the next batch (see "Left for later").

## What was written

- `crt.h`: one scan on the guest's aligned blocks for strlen, strchr and wcschr (`ScanAligned16` for SSE2,
  `ScanAligned64` for AVX2, picked once at start by `HostHasAvx2()`; `ANY360_HOST_SIMD=sse` forces SSE2). Both start
  with the aligned 16-byte block holding the string's first byte (its bytes before the string dropped), as the second
  batch's strchr did; AVX2 then reads one 16-byte and one 32-byte block up to the next 64-byte line, then whole lines:
  two 32-byte loads, the compares, an or and one `vptest` a line, the stopping byte found from the two masks only in
  the line that stops. Each block holds a byte of the string and lies inside one cache line, so the scan reads no line,
  page or plain span past the line of the byte that stops it (the guest's alignment is the host's: the guest base is
  64 KB aligned, and every plain span ends on a 64-byte boundary). What stops each scan is a small policy
  (`ZeroByteStops`, `ByteStops`, `ElementStops`); the AVX2 and SSE2 bodies are noinline (`ScanZeroBytesAvx2`...), so
  the entry stays small. The blocks up to the end of the 64-byte line after the first one's run inline before the
  noinline call (`ScanFrom`): the short strings (to 64-128 bytes) pay no call.
- `CrtStrlen` (the strlen that reads words runs it) is that scan, no longer the host's memchr; `CrtStrchr` and
  `CrtWcschr` (even strings) go from their first block to the same scan. wcschr answers from the first element before
  the parity test (the character or 0 there).
- `CrtWcsstr` reads the string once. Each aligned block gives the places where the string ends and the places where
  the needle's first element is followed by its second (read from the same block, the next block's first element
  taken as a candidate for the block's last place); the needle is compared at each such place element by element, as
  the title's code compares it, and the first zero element of the string ends the search. The needle's second element
  is read only when it lies in the first one's page; an empty needle returns the string, an empty string 0, before
  anything else. AVX2 tests whole 64-byte lines (the next-element shift across the two 32-byte halves by
  `vperm2i128` / `vpalignr`); SSE2 16-byte blocks. A string at an odd address (its elements across the guest's aligned blocks) is read in
  those blocks one byte on, whose lanes are then its elements: one unaligned 16-byte block up to the first such
  aligned block, then AVX2 lines up to the page's last line (each of these blocks reads the next block's first byte,
  so the last line of a page is left to the unaligned 16-byte blocks that stay inside it), element by element past
  them (wcschr's odd path is the same). It declines a search
  that reaches past a plain span (the string's before it ends, the needle's before it ends at a place). The search
  past the first element is noinline (`WcsstrFind`): inlined, its frame cost the empty string 4 ns.
- Mirror's Edge's `_wcsicmp` (0x829E3F60, 49 instructions; Fable II has the same at 0x83002710): the operations of
  Crackdown's, its null-string path in another order (errno stored before the arguments of `_invalid_parameter` are
  set). `CrtWcsicmp` gives the same results; a null string is declined in both. It is a kind of its own,
  `_wcsicmp_unchecked` (`CrtWcsicmpUncheckedNative`), gated by `any360_xdk_unchecked` until its in-game check, so the
  `_wcsicmp` bound by default stays the one checked in game.
- `tools/xdk_crt.py`: a function whose first instructions are a known build of a gated kind, closed on themselves
  (no branch of theirs leaves them, the last is `blr`, `bctr` or an unconditional `b`), is that build
  (`closed_prefix`): the recompiler merged the build with the code after it. Only the gated kinds are bound that way,
  so the kinds on by default bind exactly the functions they bound before. Test Drive Unlimited's core (0x82641280)
  is Crackdown's 61 instructions and Black Ops' (0x825F90C0) Mirror's Edge's 62, each followed by a vector register
  save helper; the cut also binds Test Drive Unlimited's wcschr and wcsstr, Black Ops', Fable II's and Split/Second's
  unsigned 64-bit to double, Forza 2's memcpy_s and memmove_s and Burnout Paradise's memmove_s (all gated). A merged
  copy is only reached from its entry: each helper after it is a function of its own that the titles call directly.
- `tools/crt_reference_models.py`: Black Ops' asin / acos core and Mirror's Edge's `_wcsicmp` (its `_errno` and
  `_invalid_parameter` stubbed, as `crt_names.json` gives them for the other titles), so the bench checks them
  against the recompiled code (`xdk_crt_limit_bench_codbo_check`).
- `xdk_crt_limit_bench`: a 60-second watchdog a case (it prints the case and exits 3 past it) and at most 50 repeats;
  each case prints its name before it runs; each row also gives each side's passes (average, median, 10% and 1% lows
  of the passes, process CPU% while they ran); cold rows for the long scans (44 MB of strings, shuffled); the second
  batch's natives copied into the bench (`batch2::`) and run on the same calls; a work floor for the scans (below).

## The bound of a long scan

The bench's bound is the larger of the call floor and the bandwidth floor: the bytes the call reads, read once by the
host's widest loads (`memchr` / AVX2 over the whole string, no stop test). A scan that must not read a line past the
one that stops it cannot reach that: it must test each line before it reads the next. The work floor of the scan rows
(`LinesFloor`, the bench's "work floor" line) is that least scan: the lines from the string's to the terminator's,
two AVX2 loads, compares, an or and a `vptest` a line, the first line's bytes before the string dropped, no guest
address, span or match to find. A row is at its limit when it is within 1.5x of the larger of the two floors.

## The odd addresses

Up to the second batch a wide string at an odd address ran element by element past unaligned 16-byte blocks. The
guest's aligned blocks read one byte on hold the string's elements in their lanes, but each such block reads the
first byte of the block after it: so the AVX2 lines stop before each page's last line (`OddPageCut`), whose
elements the unaligned blocks that stay inside the page read. The scan reaches the first such aligned block with one
unaligned 16-byte block (inside the page and the span). The bench times even and odd addresses as rows of their own
("odd address"), each against the second batch's native on the same calls; the work floor of an odd row reads the
same lines one byte on.

## The bound path of the smallest natives

The in-game benches of 0.1.1019 gave three natives under 1x: Forza 2's unsigned 64-bit to double (8.7 -> 10.0 ns,
67M calls), its character class (8.8 -> 9.6 ns) and asin / acos core (36.0 -> 39.2 ns), Far Cry 3's first two (12.1
-> 12.6 and 9.7 -> 10.4 ns), and Fable II's strchr (36.8 -> 60.7 ns, its loss in the calls of "size 0"). On those
the work is a few instructions; what the bench measured was the path around them.

- `host_xdk_bind_bench` (new): the bound functions a title calls (`ANY360_XDK_BIND`'s shape, the handler in the
  native mode) against stand-ins of their own code written as ReXGlue writes those builds (the memory reached as
  `REX_RAW_ADDR` reaches it), both called through a pointer, compiled as the titles compile their code
  (`-march=x86-64-v3 -ffp-contract=off`: `std::fma` is the instruction, as in the titles); then the bench mode's two
  sides as the game's log reports them. strchr warm and cold (each call's two lines flushed). Every case has an
  iteration cap and a 60-second abort.
- The bench mode timed its replacement through a `std::function` over a switch of the kinds (`RunCrtSlow`) or a
  switch of every pure function (`Pure`), the function's own code through a plain pointer: the replacement side
  carried an indirect call, a jump table and a large function's code. It now times what the native mode runs, called
  as the own code is: `Sides::direct` (`CrtStep<...>`, the handler's step then its own code on a decline) and
  `PureDirect` (one small function a pure kind). The `std::function` stays for the verify mode.
- `Ticks()` (TSC) is fenced (`lfence` before and after `rdtsc`). Unfenced, a cold load's latency lands on whichever
  side retires after the read of the clock: on a cold empty string, the replacement (0.26x in the bind bench's
  bench mode before; Fable II's "size 0"). The clock's own cost, taken off every call, is measured fenced too.
- The bench's sizes of strchr, strrchr and strstr: a call that finds nothing is counted at the string's length, not
  at 0 (Fable II's "size 0" was every call that found nothing, of any length, and the ones found at the first byte).
- strchr answers from the first byte before any block (an empty string, or the character there).
- The handlers reach the slow modes by a tail call to an out-of-line `SlowCall<F>` / `CrtSlowCall<F>` (their own
  arguments, all in registers): the native path of a small handler no longer builds a frame for the five-argument
  `RunSlow` / `RunCrtSlow` call it never makes.
- The unsigned 64-bit to double helper: one test of the stack pointer for the usual stacks (below 0x7F000000), the
  shift computed once (r5 given by the kernel), not twice. The character class: one test for a class word in the
  title's image (0x80000000-0xDFFFFFFF), the full plain-memory test otherwise.
- With `any360_xdk_unchecked` off, a gated kind's binding runs its own code behind the mode and the setting's
  tests; the bind bench times that row too (below 1x by construction: the binding is pure cost there).

The other `Run*Slow` paths (memcpy, memset... `RunSlow`'s copies, `RunCrtMathSlow`) still time the replacement
through their own switch: their small classes carry the same cost (Forza 2's memcpy of 0 bytes, 18.0 -> 18.8 ns),
left for the next pass on the binding.

mbtowc (Fable II's 82CB81C8, 1.0x on 0.1.983 and 0.6x on 0.1.1019 over 36 calls): its kernel did not change between
the two versions; the bind bench times it warm and cold through the binding (below).

## pow in Fable II and Forza 2

Fable II's pow (sub_821FE378, 104 call sites, 5.4 s of the Bowerstone profile) was not bound: tools/xdk_crt.py did
not know pow at all (Crackdown's was bound by its own sources). It now recognises pow by its instructions (three
builds: Crackdown's, Forza 2's, Fable II's) and reads its build from them: the table at its first lis / addi, the
ten pool constants in the order every build first loads them.

Two places differ between the builds, both found by the check against each title's recompiled code
(`xdk_crt_limit_bench_fable2_check` / `_forza2_check`, 208 different before):

- Fable II keeps 128 (the integer path's largest y) in the pool, not at table + 336: `CrtPowBuild::integer_limit`
  (0: table + 336). The integer test's 0.5 is not loaded by Fable II's pow: `half` 0 means the value 0.5.
- The log pow calls near 1 (log2 of x when x is within a sixteenth of 1) keeps its constants elsewhere in each
  build: Crackdown's at table + 344 to + 479, Forza 2's 8 bytes on, Fable II's mostly in the pool in another order.
  `CrtPowBuild::log` (`CrtPowLogBuild`) names its twelve constants by address (all 0: Crackdown's places). The three
  logs are known builds (their own signatures in tools/xdk_crt_signatures.json, kind `pow_log`), each naming the role
  of each distinct load in order; a pow whose log is no known build is not bound.

`xdk_crt_math_tests` runs the integer, log and general paths through a build that keeps 128 and the log's constants
in the pool (the table's places for them overwritten). The pow rows of the limit bench run on each title's image.

## A bug found on the way

`OddPageCut` (the end of the AVX2 lines of an odd wide string, before its page's last line) took `last_line -
(string - 1)` without checking that the block was below that line: a string starting in a page's last line got a cut
far past the page, and the AVX2 head read faulted on the next page (wcschr at 0x11FE1 in the tests, AVX2 only). It
now returns `at` (no lines) when the block is in that line. Found by the odd-address tests of this batch, before any
binding used it.

## Left for later

- The newer sin / cos / atan2 / log builds and `_fpclass`: not reached in this batch.
- `_output_l` (the printf family): its own batch.
- The other `Run*Slow` paths still time the replacement through a switch (above).
- pow in the other titles (Mirror's Edge, SvR 2009, GTA IV, Far Cry 3, The Simpsons, Burnout Paradise,
  Split/Second, Black Ops): their pow and log builds are learned (branch crt-batch3-dropped) but not checked
  against their recompiled code; pow's lane timing.
- The gates of 0.1.1032 (strchr, mbtowc, the character class) are reverted only where the bind bench shows >= 1x
  on lanes; an in-game re-bench of Forza 2, Far Cry 3 and Fable II is for their port sessions.

## Results

The machine's lanes were held by other sessions' suites when the binding's fixes were ready; they went out first with
an unlocked run of the bind bench (`host_xdk_bind_bench-unlocked.txt`, 200000 calls a case, the machine busy with
builds) and the gates of 0.1.1032 left as they were. Through the binding, every kind is at or over its own code:
u64 to double 1.07x, the character class 1.13x, asin / acos 1.63-1.95x, strchr 1.03-12.8x (0 to 200 bytes, warm and
cold; the empty string cold 1.03x), mbtowc 1.08x warm, 1.01x cold. The bench mode's rows of the smallest kinds sit
at 0.94-1.06x: the clock's own cost (about 20 ns fenced) is most of each side there. The lane runs, the limit bench
and the gates follow.

The bind bench on the lanes (5 runs alternating A and B, 500000 calls a case, medians), with the handlers reading
through the call's base:

| kind | through the ABI, A / B | gate |
|---|---|---|
| unsigned 64-bit to double | 0.95x / 0.95x | kept (bench mode 1.10x) |
| character class | 0.89x / 1.00x | kept |
| strchr, 0 to 200 bytes warm and cold | 1.00-15x on both lanes (0 bytes warm 1.02x, 1 byte cold 1.00x) | lifted |
| mbtowc | warm 1.07x, cold 0.99x / 1.00x | kept |
| asin / acos core | 1.11-2.0x | (not gated) |

pow in Fable II and Forza 2: `xdk_crt_limit_bench_fable2_check` and `_forza2_check` compare 24,600 pairs each (the
edges of every path and a uniform range) with the titles' recompiled pow: 0 different once the log's constants are
read from their own places (208 different before). Not timed on the lanes: the machine's lanes were held when the
handler was wound down.
