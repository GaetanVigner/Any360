# Depth write-back on AVX2, second attempt (2026-12-23): not landed

`WriteBackTiled` converts host depth to D24S8 / D24FS8 words 4 values a step (SSSE3). The branch converts 8
(`DepthWords8`, `WriteDepthSpanRunAvx2`), stencil bytes included, which the 2026-12-11 version did not have
([2026-12-11-natives-avx2](../2026-12-11-natives-avx2/)). The code is kept on `origin/depth-write-back-avx2`.

**Not landed: the title it was picked up for never takes this path, and elsewhere it is worth about 0.015 ms a write-back.**

## What Fable II writes back

The inventory gave `WriteBackTiled` 1.76 s of 60 s in Fable II (NVIDIA). `ANY360_WRITE_BACK_BENCH=1` lists write-backs
600-699 of a replay; in Bowerstone all 100 are colour, 4 bytes an element (280x184 x83, 560x360 x9, 256x256 x8). AVX2
only touches depth. The live game was not listed, only this capture.

| capture | write-backs listed | depth among them | depth, SSSE3 | depth, AVX2 |
|---|---:|---:|---:|---:|
| Fable II, Bowerstone | 100 | 0 | - | - |
| Crackdown, city | 100 | 5 (320x184 float24) | 54.6 us | 40.7 us |
| Crackdown, interior | 100 | 4 (320x184 float24) | 53.2 us | 37.9 us |
| Split/Second, race | 100 | 0 | - | - |
| Split/Second car select, Mirror's Edge | under 600 calls, none listed | | | |

Means of 4 or 5 calls, one run each: an order of size, not a precise figure. The interior SSSE3 value is from the
earlier `shapes-interior` run: in the later one every line, colour too, took twice as long.

The earlier version's full bench agrees: 1 to 4 us of CPU a frame on the `gpu` scene, colour-only scenes unchanged.

## Replayed frames, NVIDIA, scale 1

SSSE3 against AVX2 in one binary, median (min-max) of 3 runs for Fable II, one run for the others. Not measured: scale
2, the Radeon.

| capture | GPU ms, SSSE3 | GPU ms, AVX2 | CPU ms running the kicks, SSSE3 | AVX2 |
|---|---:|---:|---:|---:|
| Fable II, Bowerstone | 3.77 (3.75-3.77) | 3.81 (3.80-3.83) | 15.03 (13.75-15.85) | 15.65 (13.77-16.63) |
| Crackdown, city | 2.55 | 2.55 | 13.60 | 13.81 |
| Crackdown, interior | 2.52 | 2.48 | 14.16 | 13.54 |
| Split/Second, race | 7.03 | 7.01 | 49.19 | 49.37 |
| Mirror's Edge | 3.67 | 3.80 | 9.47 | 10.73 |

No gain outside the spread.

## Micro-bench

`gfx_write_back_tests --bench`, 1280x720, SSSE3 against AVX2 in one binary, medians of 9 (3 runs), machine shared with
the Radeon replays:

| depth | SSSE3 | AVX2 |
|---|---:|---:|
| float24 | 0.704 ms | 0.382 ms |
| unorm24 | 0.609 ms | 0.405 ms |
| float24 with stencil | 0.752 ms | 0.438 ms |
| unorm24 with stencil | 0.544 ms | 0.416 ms |

Between the old and new binaries, colour moved too although its code is the same (cold 301.8 -> 195.4 us), so those
runs (`raw/micro-wb-before-*`, `raw/micro-wb-after-*`) are not used for the comparison.

## Checks

`gfx_write_back_tests`: 7000 checks on both paths, 0 failing (stencil at the end of memory, depth at the edges).
`gfx_resolve_cpu_tests`: 2500 random resolves, 0 differ. No replay digest was taken with it.
No game run.

Raw output: `raw/`.

## Verdict: archived, off

No title known today gains from it. What would reopen it: a capture or a game log that writes a large depth surface
back most frames (`ANY360_WRITE_BACK_BENCH=1` prints `depth` lines for calls 600-699). At 1280x720 it would save about
0.2 to 0.3 ms each. For Fable II the colour path is the one to look at: 280x184 takes 25-31 us against 6-8 us for a memcpy of
its bytes.
