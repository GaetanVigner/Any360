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
| resolve write-back, depth | 0.05-0.11 ms a frame for all write-backs | SSSE3 | done on natives-avx2, lands after gpu-fn-writeback (below) |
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

## Resolve write-back, depth, AVX2 (natives-avx2, lands after gpu-fn-writeback)

`DepthWords8`: DepthWords4's integer and IEEE operations on eight values; whole spans two groups a step. Bit-exact on
both paths (`gfx_write_back_tests`, 6592 checks, 0 failing). `gfx_write_back_bench_screen.txt`, 1280x720 depth:
unorm24 1.23-1.38x, float24 1.21-1.45x (SSSE3 0.31-0.42 ms, AVX2 0.24-0.34 ms). It changes code that gpu-fn-writeback
adds and is not on main yet; it is pushed with its full bench once that branch has landed.

## Not verified

- The N100's gain: its Gracemont cores split 256-bit operations in two; `ANY360_HOST_SIMD=sse` lets a run there
  compare both paths in one build.
- The write-back numbers above are a screen (one core, machine not locked); its locked runs go with its full bench.
