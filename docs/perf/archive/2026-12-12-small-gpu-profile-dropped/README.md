# small-gpu-profile: kept on its branch, not landed (2026-12-12)

Branch `small-gpu-profile`, commit 1982b8d7 on Any360 0.1.606 (50d56e1). Its profile and raw files are in
`../2026-12-09-small-gpu-city-profile/` on this branch.

## Why it was dropped

Per-draw timing (ANY360_DRAW_TIMING) is a half feature in passes drawn as views (2x MSAA as multiview layers): the
time stamps it writes between draws change the cost of the very draws they time.

| draws a frame, Crackdown city capture, 720p | no per-draw stamps | per-draw stamps | change |
|---|---|---|---|
| Radeon iGPU, views (default) | 28.4 ms | 37.6 ms | +32% |
| NVIDIA RTX 5070 Ti, views | 1.04 ms | 4.46 ms | +329% |
| Radeon and NVIDIA, rows | unchanged | unchanged | 0 |

So per-shader times in a 2x pass are upper bounds only. The tool can't rank the draws it exists to rank on the
default path, and timing each view separately would need a stamp outside the multiview pass. Landing it would
ship that error, so it stays here as a record.

## What still holds

- The frame split without per-draw stamps (no perturbation): Radeon 41.1 ms of GPU a frame with views against
  30.3 ms with rows. 2x MSAA drawn as views costs the iGPU 10.8 ms a frame (layer copies 5.9, draws +4.5) and NVIDIA
  0.55 ms. The full-screen passes take 7.6 ms.
- The query fix (one query per draw, a query per view in passes drawn as views, the list emptied when results are
  read) removed VUID-vkCmdWriteTimestamp2-None-03864 (20 in one city pass). gfx_render_tests "draw timing": 8 of 10
  draws timed and 4 validation messages per GPU before, 10 of 10 and none after. The suite was green on both GPUs
  at 1982b8d7.
- gfx_replay --bench divided "a frame" by reference frames, which an in-game capture doesn't have; this branch
  divides by presented frames.

Main's 2x MSAA cost on the small GPU belongs to gfx-hdr-resolves. Main's VUID-vkCmdBeginQuery-00807 is in the
occlusion query, not the draw timing; it's tracked separately.
