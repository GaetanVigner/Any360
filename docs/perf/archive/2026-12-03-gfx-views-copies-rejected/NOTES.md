# 2026-12-03: msaa 2x layer/row copies around rows written whole: tried, left out

## Tried

A 2x surface drawn as views keeps the layers' newer content around rows written whole from outside the layers
(DropSamples). Before, everything drawn was copied into the rows first. Reads then copy layers into rows around the
stale rows (ResolveSamples), and UseViews keeps `drawn` after loading the stale rows. There was also a new test in
`gfx_render_tests`: a 2x surface with a tile row written whole through an EDRAM alias. It passed on both GPUs.

## Result

Reverted: no measured gain. The bench scene's copies are unchanged: "layers into rows 1.0 (983040 host pixels)"
before and after, so its path is not the one changed.

5 v 5 at `--scale 2`, alternating; before is main at 0e06270:

| Lane | Scene | FPS before | FPS after | p |
|---|---|---|---|---|
| a | msaa2 | 509 | 508 | 1.0 |
| a | msaa4 | 548 | 542 | 0.55 |
| small | msaa2 | 31.6 | 31.9 | 0.74 |
| small | msaa4 | 26.2 | 26.3 | 0.21 |

The checks on msaa2, msaa4, city, hdr and records passed on both GPUs. The runs and `summary.txt` are in
`opt1-views-copies-ab/`.

## Finding for the next step

At scale 2 (1440p) on the Radeon, msaa 2x is GPU-bound at 31 FPS: 31.3 ms of GPU a frame.

| Kind | GPU ms a frame |
|---|---|
| sample resolves (the views copies, `CopyViews`) | 17.5-19.1 |
| draws | 12.5-15.8 |
| resolves | 2.4-2.8 |
| depth resolves | 1.2-1.3 |

Each frame does one copy of the layers into the rows (983040 host pixels) and one of the rows into the layers, plus
two alias copies from layers into layers. Those copies take more than half the frame's GPU time at 1440p. This is the
largest generic GPU cost found so far.

Next: find which surface and which read triggers the copy into the rows (the counter says 1 a frame), and whether
`CopyViews` itself is slow on the Radeon (983040 pixels in about 9 ms is far below its bandwidth).
