# Bench v2 gpu scene, increment 5: render targets (2026-12-09)

Any360 0.1.621 (7af35d9: this increment on 6fdfa98), bench v2 `gpu` against v1 `city`, 600 frames each, --scale 2,
uncapped, 5 runs per scene and lane, interleaved. Lane A = cores 0-7 + RTX 5070 Ti; small lane = cores 0-1 + Radeon
iGPU. Medians.

The render-target probe: after the texture probe, one draw of 16 rectangles a frame writes four 64x64 targets at once
(oC0-oC3, a write mask nibble and an EDRAM base each), with values that change every frame; each target is resolved by
its copy source; the k_32_FLOAT resolve is fetched as a texture into a k_16_16_16_16_FLOAT target and resolved; a
D24S8 surface drawn with 16 depths is read as a k_8_8_8_8 target over the same EDRAM. The check (`City::CheckRt`)
compares every texel of the last frame's resolves with the values drawn.

| cell | target | what a loss of it shows (texels wrong of 4096) |
|---|---|---|
| 0 | k_8_8_8_8 (oC0) | resolve endian 0 instead of 8-in-32: 4096 |
| 1 | k_2_10_10_10 (oC1) | its write mask nibble cleared: 4096 |
| 2 | k_16_16_16_16_FLOAT (oC2) | resolved with copy source 1 instead of 2: 4096 |
| 3 | k_32_FLOAT (oC3), fetched as a texture | fetch endian 0: 4096; RB_COLOR3_INFO's base moved before its resolve: 4096 |
| 4 | D24S8 read as k_8_8_8_8 (24-bit depth, within one unit) | read at another base: 4096 |

Each loss was forced once (a script edits the bench, builds, runs and restores it). All cells are 0 wrong at --scale 1
and 2 on both GPUs. Not checked, with the reason:
- Aliasing between two colour formats (one format written, another read over the same tiles): the renderer does not
  model it (surfaces share EDRAM within one format; docs/GFX.md, "EDRAM shared between surfaces", with the scan of
  the titles' captures). A forced overlap of two formats' targets came out right, as the renderer keeps them apart.
- The k_32_FLOAT resolve read by the CPU: it stayed on the GPU at 0.1.621 (fixed separately, with its own test).

| lane | scene | FPS | median ms | 10% low | 1% low | CPU % of a core | GPU % | private MB | host allocs a frame | PM4 dwords a frame | resolves a frame | CP ms a frame |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A | city | 642.4 | 1.51 | 550.0 | 477.4 | 338 | 14 | 1063 | 54 | 73077 | 2 | 0.547 |
| A | gpu | 418.9 | 2.41 | 389.3 | 342.4 | 425 | 19 | 1157 | 75 | 62750 | 10 | 0.699 |
| small | city | 180.0 | 5.46 | 171.3 | 65.8 | 144 | 100 | 1008 | 41 | 73077 | 2 | 0.727 |
| small | gpu | 172.0 | 5.59 | 163.5 | 85.1 | 179 | 96 | 1098 | 73 | 62750 | 10 | 0.915 |

Reading:
- Lane A: gpu at 65% of the city (increment 4: 70%). Against increment 4's run the city is 7% lower (691.5 -> 642.4,
  on a newer main, opt2 is bisecting the city's drop) and the gpu scene 14% lower (486.9 -> 418.9): the probe adds
  its draws and resolves (2577 draws and 10 resolves a frame against the city's 2509 and 2; 8 resolves a frame
  written back for the CPU, 0.17 ms a frame on the renderer's thread on the small lane) and 27 MB of private memory
  over increment 4.
- Small lane: averages and medians hold (gpu at 96% of the city; increment 4: level). Its 1% lows are not usable:
  other sessions used the Radeon during both runs (in-game tests on lane B) and builds ran on cores 8-13; the city's
  lows fell with the gpu scene's (city 1% low 47.9-158.9 by run). The first small-lane run, which my own profiling
  overlapped, is in `runs/small_first_run/` (city 180.6 / 1% low 133.7, gpu 176.0 / 117.2).

Raw runs: `runs/` (JSON and log per run, the scale-2 checks `check_a.log` and `check_small.log`); `summary.txt` the
medians.
