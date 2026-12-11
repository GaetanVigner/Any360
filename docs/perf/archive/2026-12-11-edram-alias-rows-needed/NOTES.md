# EDRAM alias copies taken in down to the rows needed (2026-12-11)

Function: `VulkanRenderer::SyncAliases` (renderer.cpp), with `GroupNewer` / `AliasesNewer` (renderer.h): the copies
of rows another surface over the same EDRAM wrote since (the "MSAA resolves" kind when they go through the 2x layers,
`AliasLayers`). Inventory row: docs/perf/gpu-functions.md, "MSAA resolves (sample layer copies, EDRAM alias copies)".

## What cost

Split/Second's race replay (`F:\Split-Second\captures\ss_race.a360cap`, 5 frames, 30 kicks), `gfx_replay --bench
--repeat 3`, NVIDIA RTX 5070 Ti, cores 8-11, scale 1. The kind "MSAA resolves" read 182-247 ms of 277-461 GPU ms a
frame, with two runs of the same binary 120 ms apart: the GPU marks charge each interval to the kind that started it.
The true cost, from the whole frame's GPU time with the alias copies left out (`replay_cost_*.txt`, a debug switch
not committed; the image wrong, only the time read):

| run | GPU ms a frame (passes 1, 2) |
|---|---|
| alias copies made | 268.8, 268.6 |
| alias copies left out | 72.0, 72.0 |

So 197 ms a frame were the alias copies. A trace of every copy: 18927 in 5 frames, 9 surface pairs; 99.9% between
three k_8_8_8_8 2x targets of pitch 1280 at bases 0 (2048 rows), 512 and 1024: every draw, the base-0 target took in
the rows the other two wrote (1280 x 512 each, both layers), and the base-512 one the base-1024 one's. The draws on
the base-0 target touch its top rows only: the rows copied were never drawn over nor read before the next copy
replaced them.

## The change

SyncAliases copies only the tile rows above `need_bottom`, the bottom its callers already pass (the draw's scissor or
vertex extent, the resolve's last row, the read-back's height); `GroupNewer` looks at the same rows, so the target
memo stays valid while rows below are newer elsewhere. Rows below keep their older version in the surface and are
taken in when a draw or a read reaches them (the copy is the same, made later: once).

## Results

`replay_bench_*.txt`, `replay_rbench_*.txt` (gfx_replay --bench, 3 passes NVIDIA, 2 Radeon):

| GPU | alias copies (all passes) | GPU ms a frame (last pass) | kind "MSAA resolves" |
|---|---|---|---|
| NVIDIA, before | 56876 | 269.1 | 190.3 |
| NVIDIA, after | 146 | 72.1 | 4.0 |
| Radeon, before | 37915 | 1370.2 | 1062.8 |
| Radeon, after | 96 | 244.8 | 36.2 |

- Copies a frame: 3791 -> 9.7 (390x fewer). Bytes moved a frame: 3791 x 1280 x 512 x 2 layers x 4 bytes ~ 19.9 GB
  -> ~51 MB.
- The function's GPU time: 197 ms a frame -> 72.08 - 72.02 = 0.06 ms over the frame with no alias copy (within the
  run-to-run spread): more than 100x. What remains is the copies a read needs (a resolve of the rows another surface
  wrote): content the frame uses, the floor of copy-on-read.
- Frames (`--swaps`, 5 frames): old and new identical on NVIDIA at scales 1 and 2 and on Radeon at scale 1
  (`before_after_race.png`: frame 4, before left, after right, NVIDIA above, Radeon below). Radeon at scale 2: 3 of 5
  frames differ in their top 5 rows between two runs of the old binary as of the new one (x 1600-2000): the same
  run-to-run difference before and after, a follow-up of its own.

## Test

`gfx_render_tests`, "EDRAM aliasing, rows below the scissor": eight rounds of green over all of base 2 (base 0's rows
32 on) and red over base 0's rows 0-15; the read-back of base 0 holds red in rows 0-15 and green in rows 32-63, with 1
or 2 alias copies over the eight rounds. NVIDIA and Radeon: 2 copies, 0 failing checks.

## Full bench

See `full_bench.txt`.
