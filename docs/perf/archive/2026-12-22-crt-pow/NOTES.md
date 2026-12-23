# pow in every title (2026-12-22)

The XDK C runtime's pow, `CrtPowNative` (layer/xdk/include/any360/xdk/crt_math.h `CrtPow`), checked against the
recompiled code of every title that links it, and timed on one title of each build.

## Builds

| Build | Titles (address) |
|---|---|
| A | Crackdown 0x82AB57F8, Forza 2 0x82415758 |
| A, other registers | Sonic '06 0x826E14C0, Test Drive Unlimited 0x82642460 |
| B | GTA IV 0x829917F0, The Simpsons Game 0x82A3DDA8, Burnout Paradise 0x8885C4B8 (burnoutupdate) |
| C | Black Ops 0x825F9538, Far Cry 3 0x836109E0 |
| D | Split/Second 0x888BD178 (splitsecond1) |
| E | Fable II 0x821FE378, Mirror's Edge 0x82B5A5C0, SvR 2009 0x8257D090 |

The builds differ only in scheduling, register allocation and constant placement (pool-normalized digests of pow
and its seven callees, F:/Crackdown/scratch/fn-handler/pow/groups.py); the callees are the same code in every
build. NFS Most Wanted's pow (0x826B7DB0, 386 instructions, 11 callees) is another build: not bound, not checked.
Sonic's and TDU's pow and log signatures are new in tools/xdk_crt_signatures.json; TDU has no pipeline.json, so
crt_reference_models.py and the limit bench's CMake read its progress.json.

## Checks (check_<title>.txt)

`xdk_crt_limit_bench_<title> <image> 1 check`, lot C, the title's recompiled pow (tools/ppc_model.py) against the
native on the build tools/xdk_crt.py binds: uniform x in (0, 8], x near 1, integer powers, the edges, 58 special
values against each other, 40,000 random bit pairs, 40,000 pairs over every path (negative x with integer and
non-integer y, subnormals, overflow, underflow, |y| past its limit, NaN payloads), and the function entered with
MXCSR's flush-to-zero and denormals-are-zero bits set: the original must leave them clear and give the bits it gives
with them clear. 13 titles: 0 different, 8,717 declined as documented (x = 0 with y not 0, an infinite or NaN
argument: the title's own code runs).

## Timing (xdk_crt_limit_bench_<title>_laneB.txt)

Lane B (lot R lock, cores 0xF000), `xdk_crt_limit_bench_<title> <image> 7 math`, fastest of 7, a chain of calls,
same executable build. Fable II's lot G bench was running on lane A at the time.

| Build (title) | Rows | Original ns | Native ns | Speed | Bound ns | Native / bound | Host UCRT ns |
|---|---|---|---|---|---|---|---|
| A (Crackdown) | uniform | 94.93 | 53.56 | 1.77x | 37.19 | 69% | - |
| A' (Sonic '06) | uniform / near 1 / integer | 96.13 / 110.90 / 83.01 | 58.01 / 58.21 / 40.46 | 1.66x / 1.91x / 2.05x | 39.39 / 39.39 / 12.64 | 68% / 68% / 31% | 23.7 / 23.7 / 20.9 |
| B (GTA IV) | uniform / near 1 / integer | 98.86 / 112.01 / 89.21 | 58.49 / 57.98 / 40.80 | 1.69x / 1.93x / 2.19x | 37.43 / 37.43 / 11.59 | 64% / 65% / 28% | 24.0 / 23.9 / 20.6 |
| C (Black Ops) | uniform / near 1 / integer | 102.63 / 115.49 / 88.41 | 58.52 / 58.80 / 40.73 | 1.75x / 1.96x / 2.17x | 40.78 / 40.78 / 12.89 | 70% / 69% / 32% | 24.0 / 24.1 / 20.9 |
| D (Split/Second) | uniform / near 1 / integer | 102.58 / 118.25 / 89.12 | 58.34 / 58.62 / 41.22 | 1.76x / 2.02x / 2.16x | 41.07 / 41.07 / 12.69 | 70% / 70% / 31% | 24.0 / 24.1 / 20.8 |
| E (Fable II) | uniform / near 1 / integer | 106.32 / 120.39 / 91.11 | 59.07 / 58.84 / 40.74 | 1.80x / 2.05x / 2.24x | 39.06 / 39.06 / 12.08 | 66% / 66% / 30% | 24.0 / 24.0 / 21.2 |

0 B and 0 allocations a call in every run. The host's C library differs from the title in 29.9% (uniform), 28.3%
(near 1) and 13.0% (integer powers) of its results, so it is not what the binding runs.

## Limit

The bound is the dependency chain's operation latencies the bench counts (log path: its divide, multiplies, adds,
fmas and conversions; integer powers: 4 bit operations, 6 multiplies, 2 conversions) plus the call floor. 100x is out
of reach on every build: at most 2.4-3.1x the original on the log path and 6.6-7.7x on integer powers.

By docs/perf/README.md's rule (within 1.5x of the bound), the log path is at its limit on builds A, A', C and D
(68-70% of the bound) and open on B and E (64-66%); integer powers are open on every build (28-32%). Not measured yet where the rest goes; candidates to measure: the per-call guest checks
(`PowPlain`: 15-27 plain-memory tests) and byte-swapped constant loads from the guest's tables, the argument stores,
and on integer powers the squaring loop's branches on random exponents 1..8, which the bound does not count.

Crackdown's file holds its other math rows (sin, cos, asin, acos) too, timed on lane B in the same run: they are
the same executable's measures and index from this folder.
