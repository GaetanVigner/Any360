# crt-batch1-limits2: the first CRT batch's open rows, second pass

What was left open after 2026-12-18-crt-batch1-limits: _wcsicmp from 1 to 512 elements (with an 8 ns step from 7 to 8
elements), atoi / _atoi64 / strtol (35-49% of a work floor that only read), and the 100x of _wcsicmp at 1024 and
2048 elements against a stable original. The owner's rule: 100x, or within 1.5x of a measured bound, or the measured
reason a row can get neither (docs/perf/README.md).

`xdk_crt_limit_bench` against Crackdown's recompiled code (models by `tools/crt_reference_models.py`), fastest of 7,
pinned to cores 0x0F00 under the lane-A lock, two full runs of the final binary (SHA-256 `8000b46d38f9a8c3`, clang++
-O2 -msse4.1). The batch's lines are in `xdk_crt_limit_bench_run1.txt` / `-run2.txt` (what the index reads),
memcpy_s and memmove_s (unchanged) in `copies-run*.txt` (kept out of the index, as before: their verdicts stay those
of 2026-12-18-crt-batch1), the full outputs in `full-run*.txt`. 0 bytes and 0 allocations a call on every side.
The A/B runs of this step (same bench, filter mode, lane A) are the `ab-*.txt` files.

## _wcsicmp

The 8 ns step: the time of `WcsicmpBlocks` itself, not of a block. Entered from offset 0 it took about 10 ns at every
size up to 128 elements (ab-1, "blocks-from-0"); an entry with k inline blocks was 6-7 ns until the string outgrew
them, then 14-15 ns, wherever k put the hand-over (1 block: 7 -> 8 elements, 2: 15 -> 16, 4: 31 -> 33). Its
prologue saves 7 registers and 6 xmm registers and carries the exception state of `HostHasAvx2()`'s thread-safe
static; every hand-over paid it.

Kept (each against the code before it, same run):

- `CrtWcsicmp` stays small and inline: the first element, the first 16-byte block. From 8 elements on it calls
  `WcsicmpAfterFirst`, built once for AVX2 and once for SSE2: the next three blocks, then the 64-byte AVX2 blocks of
  raw equal nonzero elements, then 16-byte blocks to the end of what both strings have in their pages, then one
  16-byte block that ends at the last whole element of the pages (its elements before the offset left out), where
  before each element up to the page's end went alone. `WcsicmpBlocks` (the old loop) now runs only past a page or a
  plain span's end. Against a697a074's code (ab-5): 0 elements 5.37 -> 5.55, 1-7 1.08-1.18x, 8-31 1.59-1.66x, 33-256
  1.27-1.41x, 512-2048 1.16-1.33x.
- The AVX2 flag read once at start-up (`detail::kWcsicmpAvx2`).
- `SkipEqualElements64` 128 bytes a turn: 1.04-1.08x at 1024-2048 elements in both runs, even elsewhere (ab-4).
- The block that ends at the pages' end: 1.04-1.07x at 512-2048 elements in both runs, even elsewhere (ab-4).

Rejected: the whole loop inline in the entry (16-byte blocks up to 64, 128, 256 or 512 bytes, ab-3 and ab-4): the
entry is then a large function whose prologue every call pays (1-2 ns more at 0-4 elements) and its SSE blocks are
slower than the AVX2 ones it replaces (4-5 ns more at 128-256 elements).

Work floor (new, `WcsicmpWork`): the frame the handler writes (lr at r1 - 8, the back chain at r1 - 96), then both
strings read with the native's own blocks (from 32 elements on an AVX2 host the 64-byte blocks first) to the element
that ends the work, with no plain-span, page or register-window check. It is the native's algorithm without its
checks: what it bounds is the cost of the checks and of the call into the body, not a different algorithm.

## atoi, _atoi64, strtol

- The bench's native side now stores the core's frame with the handler's own code (`detail::StoreGprSave`, which
  `SaveGprLr` calls), the register count a value the compiler cannot fold, as the handler's build gives it. Before
  it stored it through `ppc_model` (about 5 ns more than the handler, ab-1 "frame core v fast").
- The handler's frame: one unrolled body per first register (22 to 31). The loop it had, over a count read at run
  time, took 6.9 ns against 2.2 for the unrolled stores (ab-5 "frame const v runtime"). Unit test `GprSave`
  (every first register, every byte).
- The work floor (`ParseWork`) is now the strtol core's work with no check: the frame, the locale's three words read
  in turn, spaces and sign by the table's classes, base 0's and base 16's prefix, each digit's value with the multiply
  and add checked for overflow, the end pointer stored. Before it only read the bytes and their class words, which the
  host C library's own atoi did not reach either (8.4 ns at 1 digit against a 4.6 ns floor). Like _wcsicmp's, it is
  the native's algorithm without the checks.

Rejected (A/B, both kept out of the code):

- The class table taken from the last call while the locale's three words load, checked against them after the scan
  (a call with another table scans again): 1.00-1.05x through the handler path (ab-5 "atoi nocache v cache"). An
  earlier bench-local version seemed faster (ab-1 "scan v cached"): it timed the scan alone and declined a call whose
  table had changed instead of scanning it again.
- The classes guessed from the C locale's and compared with the table's as the scan goes: 0.55-0.67x (ab-2).

The parsers' native time barely moved in this pass (atoi 1 digit 13.3 -> 13.0 ns, 9 digits 18.3 -> 21.6 on a noisier
run); their share of the bound rose because the bound is now the whole unchecked algorithm. The host C library
(no frame to store) takes 8.4-15.1 ns for atoi and 9.3-17.0 for strtol base 16 on the same strings.

## Results (fastest of the two runs)

| Function | Measure | Title's code (ns) | Any360 (ns) | Speed | Host (ns) | Bound (ns) | Any360 / bound | Verdict |
|---|---|---:|---:|---:|---:|---:|---:|---|
| floor | a call | 3.81 | 1.30 | 2.9x | - | 1.30 (call floor 1.39) | 100% | limit |
| ceil | a call | 3.97 | 1.51 | 2.6x | - | 1.39 (call) | 92% | limit |
| unsigned 64-bit to double | a call | 2.90 | 1.66 | 1.7x | - | 1.40 (call) | 84% | limit |
| isdigit | a call | 2.08 | 1.63 | 1.3x | 0.13 | 1.41 (call) | 87% | limit |
| _wcsicmp | 0 / 1 / 4 / 7 elements | 9.0 / 11.4 / 24.9 / 36.5 | 4.96 / 6.48 / 7.20 / 6.56 | 1.8-5.6x | - | 4.03 (bw) / 5.09 / 5.13 / 5.09 | 81 / 79 / 71 / 78% | limit |
| _wcsicmp | 8 / 15 / 16 elements | 40.7 / 71.3 / 75.0 | 8.68 / 8.64 / 9.38 | 4.7-8.3x | - | 5.50 / 5.49 / 5.90 | 63 / 64 / 63% | open |
| _wcsicmp | 31 elements | 143.2 | 9.74 | 14.7x | - | 6.87 | 71% | limit |
| _wcsicmp | 33 / 64 elements | 152.4 / 282.9 | 12.56 / 12.97 | 12.1 / 21.8x | - | 8.10 / 8.60 | 64 / 66% | open |
| _wcsicmp | 128 / 256 / 512 elements | 551 / 1090 / 2192 | 14.62 / 18.51 / 28.18 | 38 / 59 / 78x | - | 11.11 / 12.65 / 22.32 | 76 / 68 / 79% | limit |
| _wcsicmp | 1024 elements | 4338 | 48.40 | 89.6x | - | 39.76 | 82% | limit |
| _wcsicmp | 2048 elements | 8633 | 84.52 | 102.1x | - | 72.54 | 86% | 100x |
| atoi | 1 / 2 / 4 / 6 / 9 digits | 30.9 / 32.9 / 39.1 / 46.1 / 56.9 | 13.04 / 13.11 / 14.93 / 16.47 / 21.62 | 2.4-2.8x | 8.4 / 9.0 / 10.5 / 12.3 / 15.1 | 6.92 / 7.73 / 9.55 / 11.37 / 13.76 | 53 / 59 / 64 / 69 / 64% | open, except 6 digits |
| _atoi64 | 1 / 2 / 4 / 6 / 9 digits | 29.0 / 30.8 / 36.8 / 40.3 / 52.0 | 12.61 / 12.62 / 14.79 / 16.48 / 18.14 | 2.3-2.9x | - | 5.96 / 7.04 / 8.69 / 10.31 / 12.56 | 47 / 56 / 59 / 63 / 69% | open, except 9 digits |
| strtol (base 16, end pointer) | 1 / 2 / 4 / 6 / 9 digits | 34.9 / 35.9 / 43.1 / 48.9 / 55.0 | 14.34 / 15.94 / 17.59 / 18.84 / 21.60 | 2.3-2.6x | 9.3 / 10.2 / 12.1 / 14.1 / 17.0 | 8.74 / 9.80 / 11.90 / 14.03 / 16.00 | 61 / 61 / 68 / 74 / 74% | open at 1-2 digits |
| strtol (edge strings, bases 0-36) | a call | 47.8 | 28.54 | 1.7x | - | 23.54 | 82% | limit |
| memcpy_s, memmove_s | (copies-run*.txt) | | | | | | | as 2026-12-18-crt-batch1 |

floor's native (1.30 ns) came in under the call floor's fastest (1.39): it sits at the call floor, within the lane's
noise, and its bound is its own time.

## _wcsicmp at 1024 and 2048 elements against a stable original

The title's code at these sizes varies by half from run to run on this lane. Every archived time of it:

| Run | 1024 elements (ns) | 2048 elements (ns) |
|---|---:|---:|
| 2026-12-18-crt-batch1 run 1 / 2 | 4331 / 4302 | 8670 / 8679 |
| 2026-12-18-crt-batch1-limits run 1 / 2 | 6364 / 5913 | 11544 / 11504 |
| this step run 1 / 2 | 4338 / 6606 | 8633 / 14329 |
| median of the six | 5126 | 10091 |
| fastest of the six | 4302 | 8633 |

Against the median, 1024 elements is 106x (48.40 ns), against the fastest 89x, against the median of batch1's and this
step's four 90x: not a 100x that holds whatever the run. Its verdict is the limit (82% of its bound). 2048 elements is
102x against the fastest of the six (84.52 ns), 119x against their median: 100x on any of them.

## Open

The rows still open, with their measured reason (LIMITS.md):

- _wcsicmp 8, 15, 16, 33 and 64 elements, 63-66% of the work floor: the native is 3.1-4.5 ns over it, the checks it
  keeps (both strings' plain spans and page rooms, the first element alone) and the call into its AVX2 or SSE body.
  Inlining more of the body was measured slower on other rows (above).
- atoi 1, 2, 4 and 9 digits, _atoi64 1 to 6 digits, strtol base 16 1 and 2 digits, 47-64%: the native is 5.4-7.9 ns
  over the unchecked core, the checks it keeps (the string's plain span at each byte, the locale words' plain memory,
  the declines) and the frame stored for the register count its build gives at run time. The two ways tried to hide
  the locale words' latency gave nothing (above). The host C library, with no frame to store, is 1.4-1.6x faster than
  the native on these strings and 1.04-1.21x slower than the work floor.
