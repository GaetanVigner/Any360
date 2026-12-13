# C runtime natives: 100x or limit

`xdk_crt_limit_bench` (new) times each C runtime native against Crackdown's recompiled code on the same inputs
(`F:/Crackdown/re/image.bin`, models from `tools/crt_reference_models.py`), fastest of 7 runs, pinned to cores
0x0F00 under the lane-A machine lock. Host bandwidth is measured in the same process with the same pinning.

Files:
- `xdk_crt_limit_bench.txt`: this step (the perf index reads it).
- `before-xdk_crt_limit_bench.txt`: the same bench built against origin/main's `crt.h` (named so the index skips it).
- Binaries (SHA-256, first 16 digits; each built whole from source by clang++, no object reuse): before `2929fe2142adf70d`, after `cdc297461b0621d5`.
- `before-after.txt`: both side by side (`ref`, `bef`, `aft`, speed over the reference, bound, reachable).
- `xdk_crt_tests.txt` (2,531,093 checks, 0 failing), `xdk_crt_limit_bench_check.txt.log` (natives against the
  models on random inputs: 0 different). `xdk_crt_math_tests` is unchanged: `crt_math.h` is main's.

## Bound per row

- Strings and bulk ops: bound = max(call floor, bandwidth floor).
  - The call floor is an empty function through the same `std::function` the natives go through.
  - The bandwidth floor is the fastest of three host kernels on the bytes the call must read and write: AVX2 loops,
    `rep movsb`/`stosb`, and the host `memmove`/`memset`.
- Scalar helpers (`tolower`, `_isnan`, `_add_exp`...): the call floor.
- Math (`sin`, `cos`, `asin`, `atan2`, `pow`): a dependent chain of calls. The bound is the latency of the bit-exact
  instruction sequence (bit ops, mul, fma, div, sqrt, add counts per path) plus the call floor.
- reachable = reference / bound. A row with reachable < 100x is proven: no implementation can be 100x faster than
  the title's code.

## Result

- 174 rows over 32 functions. 165 rows have reachable < 100x (limit proven).
- Proven for every row (24 functions): memcpy, forward copy, memmove, memset, XMemCpy, XMemSet, wcscmp, wcslen,
  strlen, wcscpy, wcsncpy, the 8 scalar helpers, sin, cos, asin, atan2, pow.
- Open: 9 rows, 8 functions, all at 2048 bytes except strstr at 256. Their reachable is 105-430x, and the native is
  2.9-8.9x above its bound:

  | Row | Reference (ns) | Any360 (ns) | Bound (ns) | Reachable |
  |---|---|---|---|---|
  | _stricmp 2048 | 3519 | 135 | 26.3 | 134x |
  | strcmp 2048 | 3376 | 75 | 25.9 | 130x |
  | strchr 2048 | 2958 | 93 | 18.1 | 164x |
  | strrchr 2048 | 2528 | 124 | 18.0 | 141x |
  | strncmp 2048 | 3807 | 87 | 26.0 | 147x |
  | strstr 256 / 2048 | 1054 / 8099 | 21 / 159 | 5.2 / 17.8 | 199x / 418x |
  | strncpy 2048 | 4101 | 89 | 35.7 | 115x |
  | strncat 2048 | 4566 | 109 | 37.1 | 123x |

  The next step for these rows is AVX2 dispatch of the 16-byte scans (and a two-way search for strstr).

## What changed in crt.h

- The string scans read 16-byte SSE2 blocks inside the string's plain span and the block's 4 KB page. The byte
  that stops the scan is handled by the byte-at-a-time code, so results are bit-exact.
- Each read function has an inline head (two SSE blocks, or bytes when the 32 bytes do not fit a page) and a
  `noinline` tail with at most 4 arguments, reached by a tail call. A 5th argument goes on the Win64 stack and
  blocks the tail call.
- The entries of wcscmp, wcslen, strcmp, strchr, strrchr and the strncat plan are `always_inline`. Without it they
  grew past the compiler's inline limit, and the 1-4 byte rows paid a call: +1-1.5 ns.
- strncpy/wcsncpy past 32 bytes (16 elements): find the terminator, then host memcpy + memset, out of line.
- strncat: main's byte loop for the first 32 bytes, then an out-of-line plan with memchr on the spans.

## Before / after (cores 0x0F00, ns a call)

- 2048 bytes: wcscmp 1777 -> 140, wcslen 1088 -> 119, strcmp 644 -> 75, strchr 638 -> 93, strrchr 639 -> 124,
  _stricmp 658 -> 135, strncat 1021 -> 109, strncpy 447 -> 89, strncmp 845 -> 87, wcscpy 1137 -> 163.
- 16 bytes: strcmp 6.5 -> 3.3, strchr 6.6 -> 2.7, strrchr 6.6 -> 2.7, wcscmp 15.4 -> 9.6, wcslen 9.7 -> 5.7.
- Still slower than main: strncat at 1 byte (5.8 -> 7.0 ns) and wcscpy at 1 element (4.0 -> 5.7 ns, 0.9x the
  reference's 5.2). Both rows are proven (reachable 1.5x), but wcscpy's short path is the next thing to fix.
  - Rows whose code did not change move 1-2 ns between builds (code layout). Example: strncpy 16 measured 7.5,
    9.7, 8.9 across three builds, while the same exe repeats within 0.2 ns. Read 1-2 ns moves at 1-16 bytes as
    layout, not code.

## Caveats

- The call floor is not a true lower bound for a native the compiler inlines into its caller: main's strchr at
  1 byte (1.7 ns) runs under it (3.7 ns). Rows where the native beats the bound (asin 115-123%, small memset and
  XMemSet) are still proven: their reachable uses the bound, which is under 100x of the reference either way. With
  bound = min(bound, native) they stay under 100x too.
- FMA3 dispatch for the math was tried. No gain: the math is already at 77-115% of the latency bound. It also broke
  the sign of NaN in asin, so it was dropped.
- Allocations: 0 B and 0 allocations a call over 5.9e9 timed calls.
