# The v2 kernel scene: the titles' kernel calls the city never made (2026-12-07)

Any360 0.1.580 + this change (bench v2, `--scene kernel`).

## The scene

Ranking of the calls: Bench v2 coverage, section 0 (the any360::sys exports imported by 5-7 of the 7 ported titles
and never called by the bench, ordered by the call sites in their code). The main thread makes 203 calls a frame,
around the city:

- IRQL and spin locks
- the Xam heap
- object references
- Rtl strings and memory
- sprintf/_vsnprintf
- time
- events / mutant / timer / critical region
- memory queries and physical churn
- controller input

`bench/src/kernel_calls.cpp` holds the calls. Each answer is checked: 112 checks a frame, against known answers and
round trips.

- **Frame unchanged.** The scene's frame and audio are the city's: the command stream 1ccb7ca5dab86db3 and audio
  d690b21f714a3ae8, the same as `expected/city.txt`. `expected/kernel.txt` is checked by the ctest any360_bench_kernel.
- **Timing.** Each group is timed as one batch under one clock pair, so a call of a few ns is not two clock reads.

Two answers follow Any360's own definitions, which differ from NT's. Both are open questions, not bench bugs:
- **RtlCompareMemoryUlong** returns the number of 32-bit words equal to the pattern over the whole block. NT returns
  the bytes that match up to the first difference.
- **NtCancelTimer** writes 1 as the current state when the timer was queued (sys_object_tests pins this). NT writes
  the timer's signal state.

## Measure

Lane A: processors 0-7, NVIDIA, `--scale 2`, uncapped, under the lane lock. 3000 frames, 5 alternating runs a
variant. Files: summary.txt, rank.txt, groups.txt, and the run lines (city-N.txt, kernel-N.txt).

| | city | kernel |
|---|---:|---:|
| FPS (median of runs) | 848.2 | 810.6 |
| 10% low | 644.4 | 637.8 |
| 1% low | 606.7 | 607.1 |
| CPU (% of a core) | 349 | 350 |
| GPU (system) | 19% | 18% |
| private MB | 998 | 999 |
| system calls a frame | 3941 | 4298 |
| host allocations a frame | 44.7 (2793 bytes) | 59.5 (3539 bytes) |
| title main ms a frame | 0.728 | 0.793 |

- **No difference that holds.** Rank test, city against kernel: FPS z +0.94, median z -0.73, 10% low z +0.52, 1% low
  z -0.10.
- **The scene's 203 calls cost 0.023-0.026 ms a frame.** Its cost shows on the main thread (+0.065 ms with the checks)
  and in about 15 more host allocations (746 bytes) a frame.

By group (the median of the 5 runs):

| group | calls a frame | ns a call | ms a frame |
|---|---:|---:|---:|
| IRQL raise/lower | 64 | 11 | 0.001 |
| spin locks | 32 | 17 | 0.001 |
| Xam heap | 16 | 521 | 0.008 |
| object references | 18 | 64 | 0.001 |
| Rtl strings and memory | 16 | 294 | 0.005 |
| sprintf/_vsnprintf | 5 | 818 | 0.004 |
| time | 10 | 52 | 0.001 |
| events, mutant, timer, critical region | 35 | 65 | 0.002 |
| memory queries and physical churn | 4 | 424 | 0.002 |
| controller input | 3 | 147 | 0.000 |

The costly calls are sprintf (about 0.8 us), XamAlloc/XamFree (0.5 us), the multibyte/Unicode conversions and the
physical allocation (0.3-0.4 us). They are where the extra host allocations come from, and the candidates if one of
them shows up in a title's frame.
