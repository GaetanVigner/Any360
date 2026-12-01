# One host occlusion query for a guest query's consecutive draws (2026-12-01)

Commits 103791d (bench: GPU time by pixel shader with `ANY360_DRAW_TIMING`, host occlusion queries in the report) and
105f335 (the change). Before = 20a6852, after = 105f335 with 103791d.

## What made 2x MSAA drawn as views GPU-bound

The msaa scene at 2x spent 4.7 ms a frame of GPU on NVIDIA against 0.4 ms at 4x. By kind, draws took 4.1 ms. By pixel
shader (`ANY360_DRAW_TIMING`), it was the buildings' shader: 2,909 draws a frame of 36 indices, the same draws that
cost 0.30 ms drawn as rows. That is a fixed cost of about 1.4 µs a draw, not pixel work.

Every one of those draws sits inside a guest occlusion query, and the renderer put a host query around each draw. The
cost was traced by switching those queries off with a probe (not committed), without draw timing:

| msaa 2x, NVIDIA | GPU ms a frame in draws |
|---|---|
| views, a host query a draw | 4.10 |
| views, no host query | 0.09 |
| rows, a host query a draw | 0.27 |

A host query begun and ended around each draw of a multiview pass costs far more than the draw itself.

## The change

- The draws of a guest query that go into the same command buffer and render pass share one host query.
- It opens at the first of them and stays open until a draw outside it, the end of a recording thread's chunk, or
  the end of the render pass.
- The count is the same sum. Host queries a frame drop from 2,909 to 49.

## Checks

- `gfx_render_tests`, "occlusion query over several draws", at 1x and at 2x as views:
  - a full quad, the same quad discarded by the alpha test, the full quad again: 8192 samples;
  - a second query: 4096;
  - 2 host queries in all;
  - 0 validation messages on NVIDIA and on the Radeon.
- `--check` passes for msaa2 and msaa4 on both GPUs and for city on NVIDIA (pictures, hashes, every query read).

## A/B, 6 v 6 alternating, 1200 frames (`summary.txt`, `run-*.log`)

Median of 6, U = Mann-Whitney U of after over before out of 36 (0 or 36: p = 0.002).

| Profile | Samples | FPS | 1% low | GPU ms a frame | GPU draws ms | CPU% | GPU% |
|---|---|---|---|---|---|---|---|
| 0xFF + NVIDIA | 2x | 210 -> 563 (U 36) | 187 -> 397 (U 36) | 4.73 -> 0.76 (U 0) | 4.13 -> 0.18 | 205 -> 338 | 110 -> 43 |
| 0xFF + NVIDIA | 4x | 626 -> 667 (U 36) | 438 -> 467 (U 31) | 0.42 -> 0.24 (U 0) | 0.28 -> 0.11 | 372 -> 376 | 28 -> 17 |
| 0x3 + Radeon | 2x | 110 -> 112 (U 27) | 83.5 -> 82.2 (U 22) | 8.95 -> 8.88 (U 13) | 1.68 -> 1.65 | 148 -> 142 | 99 -> 99 |
| 0x3 + Radeon | 4x | 215 -> 213 (U 9) | 139 -> 125 (U 8) | 4.26 -> 4.32 (U 27) | 2.42 -> 2.43 | 184 -> 182 | 93 -> 92 |

- On NVIDIA, 2x is no longer GPU-bound: 2.7x the frame rate, 6x less GPU time. 4x gains 7%.
- On the Radeon nothing moves: its draws never paid this cost (1.7 ms either way). There the renderer's thread drops
  from 6.0 to 2.7 ms a frame (fewer query commands), but the frame is bound by the GPU's layer copies (next section).
- The small profile ran while other sessions built on cores 8-15. No idle window came, and the bench handler allowed
  it.

## What dominates 2x on the small profile (next item, not changed here)

0x3 + Radeon, msaa 2x, GPU 9.0 ms a frame:

- 7.0 ms is "sample resolves": the copies between a 2x surface's layers and its rows.
  - 5 a frame layers into rows, 3 rows into layers.
  - 5.5 Mpixels a frame.
- "Resolves from the layers" is 0: the scene's colour targets are 8888. The direct resolve from the layers
  (2026-11-26-2x-views-resolve) takes half-float targets only, so every colour resolve copies the layers into the rows
  first.
- The same copies take 0.51 ms on NVIDIA.
