# 2x depth layers loaded whole: Radeon replays deterministic (2026-12-10)

Capture: Crackdown city, 720p (`crackdown-city-720p.a360cap`, not committed), `gfx_replay --swaps`, 21 frames.

## Symptom

On the Radeon iGPU (D32S8 depth) two identical replays differed in 21 of 21 frames: random black blocks over rows
0-245. NVIDIA (D24S8, and D32S8 forced) was deterministic. The first differing resolve was a depth resolve of a 2x
surface drawn as views: whole 8x8 blocks of depth 0 (1048 and 994 blocks in two runs, none in common), right in the
band reloaded into the layers (rows 0-480) after a 4x surface over the same EDRAM had its layers copied back.

## Cause

A copy into part of a D32S8 depth layer (the buffer to image copy of `CopyViews`, rows 0-240 of 512) left the next
pass's depth test on stale per-tile data on AMD. Pipeline barriers (all commands, all memory) did not help; a queue
wait after the load, image to image copies, or loading the whole surface did.

## Fix

`UseViews` loads all rows of a depth surface into its layers (colour keeps the stale band only).

## Variants (Radeon pairs: frames differing between two identical runs)

| variant | scale 1 | scale 2 |
|---|---|---|
| base | 21 of 21 | 21 of 21 |
| 2x drawn as rows | 0 | - |
| barriers widened to all commands / memory | 21 of 21 | - |
| buffer copies split one region a call | 21 of 21 | - |
| queue idle after the load | 0 | - |
| depth through image to image copies, a region a row | 0 | 0 |
| **depth loaded whole (kept)** | **0** | **0** |

All deterministic variants give the same frames, byte for byte. NVIDIA: fixed frames identical to base (0 of 21).

## Cost (`gfx_replay --bench`, GPU ms a frame of kind "MSAA resolves", 3 runs each)

| GPU | scale | base | whole depth (kept) | a region a row |
|---|---|---|---|---|
| RTX 5070 Ti | 1 | 11.30 | 12.87 | 119.7 |
| RTX 5070 Ti | 2 | 48.36 | 56.76 | 150.2 |
| Radeon iGPU | 1 | 132.9 | 151.8 | 147.4 |
| Radeon iGPU | 2 | 609.5 (one run 822 dropped) | 706.1 | 564.1 |

Wall time over the replay unchanged within noise on NVIDIA (scale 1: 659-729 base, 654-737 fixed). The copies
themselves (`CopyViews`) are the next target: on the Radeon at scale 2 they take most of the frame.

![top band: two base runs, fixed Radeon, NVIDIA](before_after_top_band.png)

Top 260 rows of frame 20: Radeon base run 1, base run 2, Radeon fixed, NVIDIA.

## Test

`gfx_render_tests` "2x depth layers loaded again over a band": a 2x depth surface drawn as views, a 1x pass over its
EDRAM's top half, a 2x LESS pass, both samples resolved; four rounds, two renderers, scales 1 and 2: every word the
same between renderers and from round to round. The driver race did not show at 64x64, so the test guards the load
path and determinism, not the AMD race itself.
