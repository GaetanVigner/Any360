# 2026-12-11: AVX2 / FMA paths in the runtime natives (workstream 1 of the modern-hardware features)

The runtime's natives used 128-bit vectors only. This step adds 256-bit paths, picked at run time by CPUID, where
a micro-bench shows a gain, and closes the rest with the reason. N100 and Steam Deck have AVX2 and FMA3; no AVX-512
path was written (no candidate reached the 1.2x screen at 256 bits that a wider vector would double).

## Dispatch

`any360/xdk/host_simd.h`: AVX2 and FMA read once (CPUID leaves 1 and 7, XGETBV for the YMM state), `HostSimd`
kAuto / kSse / kAvx2 so a test forces each path, `ANY360_HOST_SIMD=sse` keeps every native on 128 bits (to compare
on a host such as the N100 without another build).

## Profile: which natives matter

From titles/crackdown/HOT_FUNCTIONS.md (Crackdown's city, ms of a core a second) and the bench's renderer counters
(docs/perf/gpu-functions.md, data path rows):

| native | cost | vectors before | verdict |
|---|---|---|---|
| XMA decode (FFmpeg WMA Pro + Any360's Convert) | 17 ms/s (Crackdown), 0.25 ms a frame (bench xma) | FFmpeg's asm capped at SSE4.2 (sys-xma-simd-cap); Convert SSSE3 | closed: FFmpeg's AVX paths lost on lane A (that archive); Convert is under 1% of a frame's decode (2026-11-19-xma-output-conversion: ~0.5 us gained by SSE over scalar out of 7-10 us), AVX2 would save tens of ns a frame |
| XAudioReverb | 12.5 ms/s | generated leaf, scalar | closed: a serial filter chain (each sample's delay lines read the last), generated from the title's code for bits; no lane to widen |
| XAudioMixRamp | 8.5 ms/s | AVX + FMA, 128-bit | **done here** (below) |
| texture untile / swap (`LoadLevel`) | 0.08-0.16 ms a frame | SSSE3 | tried, dropped (below) |
| texture hash | 0.02-0.04 ms a frame | already AVX2 (gpu-fn-texcache) | nothing to add |
| resolve write-back, depth | 0.05-0.11 ms a frame for all write-backs | SSSE3 | **done here**, after gpu-fn-writeback (below) |
| crt math (sin, cos, asin, atan2, pow) | under 1 ms/s | scalar FMA chains | closed: dependent chains, the bits require the same operation order |
| libpng filter row | load time only (none after the city shows) | SSE2 Paeth | closed: Sub / Average / Paeth are byte-to-byte chains, and it runs at load only |
| crypt blocks | load / sign checks | SHA-NI, BMI2 | owned by fx-xecrypt |
| crt strings / memory | | AVX2 in fx-crt-avx2 | owned by fx-crt |

## XAudioMixRamp, 256-bit (landed in this step)

`MixRampKernelAvx2`: the gains as [g0 g1] and [g2 g3], each 32-byte load two guest vectors, the same `vfmadd213ps`
and `vaddps` per element as the 128-bit kernel (operand order kept: the same NaN wins), the same registers left
(v0-v13, v29-v31 from the halves). Bit-exact by construction and checked: `xdk_xaudio_tests` runs every case (every
count up to 200 and long ones, unaligned addresses, special values, overlaps, declines) on both paths against the
model: 28307 checks, 0 failing (15355 with `ANY360_HOST_SIMD=sse`).

`xdk_xaudio_bench_run1-3.txt` (`xdk_xaudio_bench_locked.ps1`: under the machine lock, lane A, cores 0x0F00; 3
processes, 5 repeats each: 15 timings a size; medians, best in brackets):

| samples | title's code (model) ns | 128-bit ns | 256-bit ns | 256 / 128 | 256-bit against the title | bytes / allocations a call | process private MB (peak) |
|---:|---:|---:|---:|---:|---:|---|---:|
| 64 | 190.9 | 20.1 (19.1) | 18.3 (17.2) | 1.10x | 10x | 0 / 0 | 1.7 |
| 256 | 675.0 | 44.3 (41.8) | 35.1 (33.0) | 1.26x | 19x | 0 / 0 | 1.7 |
| 512 | 1383.0 | 77.3 (71.9) | 56.3 (54.2) | 1.37x | 25x | 0 / 0 | 1.7 |
| 1024 | 2600.4 | 138.1 (130.1) | 100.9 (94.1) | 1.37x | 26x | 0 / 0 | 1.7 |

The title's code column is the reference model (the recompiled statements); the 256-bit against the title column
uses each run's own replacement line (kAuto: the 256-bit path on this host). 0.00 B in 0 allocations over 701,905 timed
calls a process; the private memory peak is the whole bench process's, sampled every 50 ms.

Full bench: not run for this native. The bench title's scenes drive XAudio through any360::sys's render driver, not
the XDK library whose mix this replaces, so no scene runs XAudioMixRamp and an A/B there would only measure noise.
It is to be benched in a scene once the bench title exercises the XDK's XAudio mix.

Limit (why not 100x): a 256-sample call reads 2 KB and writes 1 KB; at this core's one 32-byte store a cycle the
stores alone take 32 cycles (~6.5 ns at 5 GHz); 100x of the 128-bit kernel (0.4 ns) is under two cycles, below that
floor. In game the call costs about 850 ns (HOT_FUNCTIONS: 8.5 ms/s over 10 K calls/s) against the kernel's ~35 ns:
the rest is the accept checks and the mix buffers' cache misses, which no vector width changes. A frame-rate A/B
cannot see 0.1 ms/s; the bench title does not call XDK natives, so its scenes do not run this code.

## Texture untile, AVX2 (tried, dropped)

`texture_untile_avx2_dropped.diff`, `texture_untile_avx2_screen.txt`: two tiled 16-byte groups joined into one
32-byte shuffle and store, and linear rows 32 bytes a step. Bit-exact (46,500 levels against the oracle on each path),
but: tiled levels 0-10% hot and nothing with the source just written by another thread (the case in the renderer),
already at the gather floor (gpu-fn-texcache's limit proof); linear rows 1.34x hot, nothing into write-combined
staging. Under the 1.2x screen where it matters: not kept.

## Resolve write-back, depth, AVX2 (landed after gpu-fn-writeback)

`DepthWords8`: DepthWords4's integer and IEEE operations on eight values; whole depth spans go two 16-byte groups a
step. The row loop is a template on the path (`WriteBackRows<kAvx2Depth>`), so the SSSE3 instantiation is the code
that was there. Rebased on 41d6beb6 (gpu-fn-writeback on main); base = 41d6beb6, after = the branch. Everything is
in `writeback/`.

Bit-exact against the reference on every case, each path: `tests-avx2.txt` (6592 checks, 0 failing: SSSE3 and AVX2),
`tests-sse.txt` (`ANY360_HOST_SIMD=sse`, 3296 checks, 0 failing).

Micro-bench (`micro/`, lane A cores 0x0F00 under the lock, 3 runs each, medians):

| case | before | after | |
|---|---:|---:|---:|
| 1280x720 depth, cold | 353 µs | 282 µs | 1.25x |
| 1280x720 depth, warm | 334 µs | 261 µs | 1.28x |
| 1280x720 float24 depth, SSSE3 against AVX2 in one build | 0.353 ms | 0.267 ms | 1.32x |
| 1280x720 colour, cold / warm | 148 / 98 µs | 144 / 100 µs | same code |
| 512x128 colour, cold / warm | 8.7 / 6.6 µs | 10.0 / 6.6 µs | same code; cold spread 8.7-10.8 both sides |

Bytes and allocations: none (the write-back takes the caller's buffers); process MB in the tables below.

Full bench (`full/`, `fullbench.ps1`): 13 v2 scenes, 5 alternating launches a variant, `--scale 2`, uncapped,
`-Lane AB` (lane A NVIDIA 0x0F00, lane B Radeon 0x5000). Tables `full/table-A.md`, `full/table-B.md`: FPS, median,
10%/1% lows, CPU%, GPU%, MB, write-back CPU and GPU ms a frame. Only the `gpu` scene has a depth write-back (one a
frame); there write-back CPU a frame 71.8 -> 69.8 µs (A), 73.8 -> 71.4 µs (B). Colour-only scenes: write-back CPU
equal (city 29.4 / 30.0 A, 30.6 / 30.0 B). FPS: lane B within 1% on every scene but gpu (-2.9%); lane A moves both
ways by up to 9% (lows to 21%) from launch to launch, in both directions across scenes the change does not reach.
The gpu scene rerun alone (`gpu-recheck/`, 10 alternating launches each lane): A FPS +1.2%, 10% low +1.3%, 1% low
+10.0%, write-back CPU 74.1 -> 72.9 µs; B FPS +0.3%, lows +0.9% / +1.9%, write-back CPU 80.2 -> 76.5 µs. No low
worse. Checks: the same before and after (the ones listed as failed compare `--scale 2` runs with files recorded at 1x,
as in the gpu-fn-writeback archive); wrong values 0.

First version (`full-shared-loop/`): the AVX2 branch inside the one SSSE3 loop. Write-back CPU a frame rose 2-4 µs on
every scene, colour-only ones included (city 25.4 -> 27.8 µs on A): the shared loop's code got worse. Hence the
template.

Limit: LIMITS.md. 1280x720 depth warm is 261 µs against 116 µs for a memcpy of its bytes (2.25x the byte bound, was
2.87x); 100x is under the byte bound.

## Not verified

- The N100's gain: its Gracemont cores split 256-bit operations in two; `ANY360_HOST_SIMD=sse` lets a run there
  compare both paths in one build.
