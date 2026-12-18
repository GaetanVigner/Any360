# crt-batch1-limits: the first CRT batch against 100x or its limit

The owner's rule for every function of the batch (docs/perf/README.md): 100x faster than the title's own code, or a
proof that it sits within 1.5x of its lower bound. This step measures the batch against bounds that hold, makes
floor, ceil and _wcsicmp faster, and leaves open (not done) the rows that reach neither.

`xdk_crt_limit_bench` against Crackdown's recompiled code (models by `tools/crt_reference_models.py`), fastest of 7,
pinned to cores 0x0F00 under the lane-A lock, two runs of the final binary (`xdk_crt_limit_bench_run1.txt`, `-run2.txt`;
SHA-256 `7d661e35f084d6af`, clang++ -O2 -msse4.1). Each run is the batch's lines one after the other
(`xdk_crt_limit_bench <image> 7 <part of a name>`, then `host`). 0 bytes and 0 allocations a call on every side.
memcpy_s and memmove_s, unchanged, were timed again in the same runs (`copies-run1.txt`, `-run2.txt`, kept out of the
index: their verdicts stay those of 2026-12-18-crt-batch1, where they were measured on a quieter lane: this run's
memcpy_s of 1 byte, 6.3 ns against 5.2 then, is the lane's noise on an unchanged path).

## What changed

- floor and ceil round with SSE4.1's `roundsd` (`detail::RoundBySse41`), the titles' own instruction set (their
  recompiled code builds with -msse4.1): x itself for a NaN (roundsd would quiet a signalling one), +0 for a ceil of
  (-1, 0). One body for every file that includes crt.h (a target attribute, no #if on the including file's flags).
  The fctidz / fcfid path (`detail::RoundThroughInteger`) stays as the function's own steps, checked against it.
  The bench builds with -msse4.1, as the titles' bindings do.
- _wcsicmp: the first element on its own (an empty or differing string ends there), then one 16-byte block inline;
  past that one loop over the bytes both strings have in their pages: 64-byte AVX2 blocks of raw equal, nonzero
  elements (`detail::SkipEqualElements64`, behind `HostHasAvx2()`), then 16-byte blocks that lower the elements only
  where the raw ones differ, the flagged element resolving the result; an element no block covers goes alone. Before,
  the 16-byte blocks lowered every element, and each element at a page end went back through every stage.
- The bench: a "work floor" for the strtol core's lines (below), an argument that times only the lines whose name holds
  a given text (`host` for the host C library's), the batch's u64 line without a bandwidth floor (the generic 8-byte
  fill kernel took 4.4 ns, above the native's 1.7: not a floor).
- Tests: `xdk_crt_tests_sse` (the same tests with ANY360_HOST_SIMD=sse: the 16-byte paths alone); _wcsicmp strings of
  2050-2350 elements across a 4 KB page of the host, the difference (or none, or a fold) before, on or after it, and
  the 700-element strings with one case flipped; floor and ceil through both bodies against the model.

Rejected: a branch-free prefix for the strtol core (the leading spaces read from the class table four bytes at a
time, the sign by a select). Timed beside the kept scan on the same strings: 7.6 -> 10.7 ns at 1 digit, slower on
every line (its loads come before the branch they were to remove).

## Bounds

- floor, ceil, isdigit, unsigned 64-bit to double: the call floor (an empty function through the same call), their
  work a handful of operations and at most one 8-byte store.
- _wcsicmp: the bandwidth floor, the fastest of the AVX2, rep and host C library kernels reading the bytes the call
  reads (both strings to the terminator).
- atoi, _atoi64, strtol base 16: the work floor, a kernel through the same call that does the least any
  implementation must: the core's frame stored big-endian (r23 or r24 to r31, lr, the back chain), the locale's info,
  byte width and table words read in turn, and for the fewest characters any of the line's strings takes (its digits,
  the "0x", the byte that ends them) the byte and its class word read and summed. No check and no branch on the
  characters. The generic bandwidth kernel is not a floor at these sizes (it took more than the native on the u64
  line) and is not used for them.
- strtol's edge strings: the call floor only (lengths and bases differ call to call).

## Results (fastest of the two runs)

| Function | Measure | Title's code (ns) | Any360 (ns) | Speed | Host (ns) | Bound (ns) | Any360 / bound | Verdict |
|---|---|---:|---:|---:|---:|---:|---:|---|
| floor | a call | 3.53 | 1.23 | 2.9x | - | 1.23 (call) | 100% | limit |
| ceil | a call | 3.54 | 1.43 | 2.5x | - | 1.20 (call) | 84% | limit |
| unsigned 64-bit to double | a call | 2.93 | 1.70 | 1.7x | - | 1.20 (call) | 71% | limit |
| isdigit | a call | 2.11 | 1.44 | 1.5x | 0.13 | 1.21 (call) | 84% | limit |
| _wcsicmp | 0 elements | 7.87 | 4.56 | 1.7x | - | 3.82 | 84% | limit |
| _wcsicmp | 1 / 4 / 7 elements | 11.7 / 24.7 / 41.3 | 6.97 / 6.97 / 6.95 | 1.7 / 3.5 / 5.9x | - | 3.5 / 4.3 / 3.7 | 50 / 62 / 53% | open |
| _wcsicmp | 8 / 16 / 33 elements | 41.6 / 75.8 / 167.6 | 14.0 / 15.5 / 16.5 | 3.0 / 4.9 / 10.2x | - | 3.7 / 4.0 / 4.0 | 24-26% | open |
| _wcsicmp | 64 / 128 / 256 elements | 367 / 630 / 1158 | 17.1 / 19.5 / 23.6 | 22 / 32 / 49x | - | 5.2 / 8.0 / 8.7 | 30 / 41 / 37% | open |
| _wcsicmp | 512 / 1024 / 2048 elements | 2995 / 5913 / 11504 | 38.2 / 54.4 / 96.7 | 78 / 109 / 119x | - | 19.0 / 30.0 / 59.6 | 50 / 55 / 62% | open / 100x / 100x |
| atoi | 1 / 4 / 9 digits | 29.6 / 38.1 / 53.0 | 13.3 / 14.9 / 18.3 | 2.2 / 2.6 / 2.9x | 9.5 / 11.8 / 15.1 | 4.6 / 6.6 / 9.0 (work) | 35 / 45 / 49% | open |
| _atoi64 | 1 / 4 / 9 digits | 28.4 / 37.1 / 50.0 | 12.8 / 14.8 / 18.9 | 2.2 / 2.5 / 2.7x | - | 4.7 / 6.5 / 9.0 (work) | 37 / 44 / 48% | open |
| strtol (base 16, end pointer) | 1 / 4 / 9 digits | 33.6 / 41.5 / 55.4 | 15.2 / 17.9 / 21.1 | 2.2 / 2.3 / 2.6x | 9.0 / 12.3 / 16.4 | 5.9 / 7.5 / 10.2 (work) | 39 / 42 / 48% | open |
| strtol (edge strings, bases 0-36) | a call | 48.0 | 29.4 | 1.6x | - | 1.2 (call) | 4% | open |

_wcsicmp before this step (2026-12-18-crt-batch1): 2048 elements 8670 -> 314 ns, 1024 4331 -> 168, 256 1090 -> 50.6,
64 278 -> 23.4, 8 39.4 -> 15.4, 0 8.0 -> 4.6. floor 4.20 -> 2.47 and ceil 4.00 -> 2.42 before.

The title's code at 512-2048 elements took 30-38% longer in these two runs than in 2026-12-18-crt-batch1's (2165 /
4331 / 8670 ns then): the 100x of 1024 and 2048 elements stands on these runs' own original; on the earlier runs'
it would be 80x and 90x.

## Open (not done)

- _wcsicmp from 1 element up: a step of about 8 ns from 7 to 8 elements (6.95 -> 14.0), the hand-over from the inline
  block to `WcsicmpBlocks`; it was there before this step (9.7 -> 15.4) and survives the new single loop. Not yet
  explained (the call's own prologue spills six vector registers, which is not 8 ns). Long strings: 96.7 ns at 2048
  elements against a 59.6 ns read of the same bytes.
- atoi, _atoi64, strtol: 35-49% of the work floor. Splitting the native line (a run before this one, noisier): the
  scan alone 7-14 ns, the frame the bench writes for the native about the same as the work floor's. Strings without
  spaces or sign did not scan faster, so the time is not the mispredicted prefix; where it goes inside the scan is the
  next step. The host C library's atoi and strtol are 1.3-1.7x faster than the native on the same strings.
