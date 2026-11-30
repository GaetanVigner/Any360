# The msaa scene's band resolves on the GPU (2026-11-30)

The msaa baseline (`../2026-11-28-bench-msaa-baseline/`) ranked its top costs:
1. its band resolves read back on the CPU (14-30 ms a frame, 14.8 MB allocated a frame);
2. its swap reading the front buffer from guest memory (6 ms).

## Why the bands went through the CPU

Temporary counters in `Copy` (one line a resolve: its destination, on the GPU or not, read back or not) showed:
- The depth resolves already stayed on the GPU.
- The colour resolves of the bands did not reach the GPU path at all (`on_gpu 0`): the CPU path converted them.
  The base offset into the front buffer was not the cause.

The bench's colour resolves asked for sample 0 of the multisampled surface (RB_COPY_CONTROL copy_sample_select 0).
The renderer keeps a colour resolve on the GPU for one sample of a 1x surface or for all samples averaged, which is
how D3D resolves a multisampled target (copy_sample_select 4 at 2x, 6 at 4x). The renderer also already handles the
rest the task asked for:
- a resolve to a base inside a larger destination resolved earlier (same pitch and format, at a whole tile of it)
  is placed into that destination's image, which grows to hold it (Mirror's Edge's and Test Drive Unlimited's bands);
- a front buffer that is a resolve's image is presented from the GPU.

So costs 1 and 2 came from the bench's encoding. The renderer needed no change.

## The change (bench only)

- The bands' colour resolves average their samples as D3D does (`Resolve`'s new `samples`: copy_sample_select 4 at
  2x, 6 at 4x). The depth resolves keep sample 0, as before. Every resolve now stays on the GPU: the three bands go
  into one image of the front buffer, and the swap presents from it.
- The expected pictures (`bench/expected/msaa2.txt`, `msaa4.txt`) are regenerated: averaged samples rather than sample
  0. The command stream's hash changes with the copy control words.
- Occlusion queries, polled the way titles poll them:
  - frame N's queries are polled once frame N+1 is written and kicked (they were polled right after N's own kick);
  - before a set of query blocks is reused, the queries of two frames ago are polled until every one is answered.
    A query's counts land with its draws' batch, and the frame's fence may pass before that
    (`SetFencesWhenCaptured`).
  - The report gives the queries answered at the next frame's poll, the polls spent waiting, and the end-to-result
    latency from refresh-codbo's counter (4f4926f). That counter is also in the bench's period lines, as the game
    host prints it, and in `--json`.

Left as it is: a colour resolve of one sample of an MSAA surface still goes through the CPU path. No game log shows
that path; it can move to the GPU if a title needs it.

## Measured

`runs-<config>-<samples>.txt`: 6 alternating launches each. "Before" is bfe6f4e (sample-0 resolves); "after" is the
change. Whole machine: `--any360_cpu_affinity=0xFF`, `--frames 1200`, RTX 5070 Ti. Small configuration:
`--any360_cpu_affinity=0x3 --any360_gpu_device=Radeon`, `--frames 600`, started only while no build ran. The exact
rank tests are in `ab-summary.md` (p = 0.002 on every figure below unless stated).

| | whole 2x | whole 4x | small 2x | small 4x |
|---|---|---|---|---|
| FPS | 48.9 -> 206.3 | 46.2 -> 651.9 | 28.1 -> 112.3 | 27.0 -> 169.0 |
| median frame | 20.4 -> 4.77 ms | 22.2 -> 1.48 ms | 35.4 -> 8.85 ms | 34.3 -> 5.07 ms |
| 10% low | 47.0 -> 188.0 | 39.5 -> 542.4 | 27.4 -> 109.7 | 22.9 -> 114.7 |
| 1% low | 43.6 -> 171.2 | 36.7 -> 478.6 | 23.7 -> 86.3 | 18.1 -> 86.3 |
| renderer's thread, ms a frame | 20.5 -> 2.98 | 21.7 -> 1.53 | 35.7 -> 6.00 | 37.4 -> 3.78 |
| resolves, ms a frame | 14.4 -> 0.054 | 14.0 -> 0.053 | 25.3 -> 0.083 | 26.9 -> 0.17 |
| swaps, ms a frame | 4.26 -> 0 | 5.77 -> 0 | 6.42 -> 0 | 7.09 -> 0 |
| host bytes allocated a frame | 14.8 MB -> 72 KB | 14.8 MB -> 37 KB | 14.8 MB -> 72 KB | 14.8 MB -> 38 KB |
| host allocations a frame | 517 -> 475 | 518 -> 459 | 508 -> 476 | 519 -> 468 |
| CPU (100 = a core) | 194 -> 210% | 211 -> 367% | 162 -> 147% (p 0.13) | 153 -> 163% (p 0.51) |
| GPU (system) | 37 -> 100% | 15 -> 29% | 33 -> 99% | 19 -> 71% |
| FPS per CPU% | 0.25 -> 0.99 | 0.22 -> 1.79 | 0.17 -> 0.75 | 0.18 -> 1.03 |
| GPU ms a frame | 4.68 -> 4.81 | 0.61 -> 0.42 | 8.57 -> 8.83 (p 0.24) | 5.09 -> 4.67 (p 0.51) |
| private memory | 1015 -> 1015 MB (p 0.63) | 957 -> 972 MB | 959 -> 963 MB | 903 -> 920 MB |

- 2x is now bound by the GPU (100% on both machines; 4.8 ms a frame on NVIDIA, 8.8 ms on the Radeon): the cost of
  2x drawn as views, the baseline's third cost, left for now.
- At 4x the frame is no longer bound by the renderer's thread. More frames a second cost more CPU in total, but FPS
  per CPU% is up 8x on the whole machine.
- Private memory rises by 15-17 MB at 4x: the front buffer's band images now stay on the GPU.
- The first "after" launch at 4x on the small configuration ran at 53.6 FPS, against 134-217 for the other five (the
  Radeon shared at the time, GPU ms 16.0 against 4.2-5.3). The medians and the rank test are unaffected.

Occlusion queries after the change (msaa 4x, whole machine, 1200 frames): end to result median 0.67 ms, max 2.61 ms;
1.3 of 48 answered at the next frame's poll, because uncapped the title runs up to two frames ahead of the renderer.

## Checks

`--check` with the regenerated `msaa2.txt` and `msaa4.txt` passes on NVIDIA and the Radeon (largest picture
difference 0 and 1 of 255). The city's check is unchanged. Suite (`layer\sys\test.ps1 -Gpus NVIDIA,Radeon`, on
processors 0x3F00 while no build ran): green, 0 validation messages on each GPU.

## For the in-game handler

The renderer is unchanged, so no game behaves differently. The finding to keep: titles that resolve multisampled
colour targets averaged (all of them in the game logs read: Mirror's Edge, Crackdown) already stay on the GPU. Only a
single-sample colour resolve of an MSAA target would take the CPU path.
