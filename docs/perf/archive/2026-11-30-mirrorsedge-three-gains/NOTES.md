# 2026-11-30: the bench title's three gains checked on Mirror's Edge

The three generic changes the bench title measured (docs/perf/archive/2026-11-28-bench-texture-watch and after):
- 6841697 + 1bb8e99: CPU writes to watched textures applied in kick order, at the next kick or memory wait;
- e30f379: targets taken as they were when depth sits below the scissor (the target memo);
- c530396: the recording threads' texture-set caches in a flat map, draws sent in chunks of 128.

## Variants

- **before**: Any360 fce30d9 (the parent of 6841697) with the D3D layout commit cherry-picked (7104db8), so that the
  same Mirror's Edge source builds on both (MirrorsEdgeRewrite out/build-before).
- **after**: Any360 bb4570c (main with all three and the layout; out/build).
- Route2 replayed, uncapped (`--mirrorsedge_frame_rate=0 --any360_gpu_vblank_hz=1000`), `--any360_cpu_affinity=0xFF`
  (cores 0-7, the mask held: the reports say "mask 0xFF"), NVIDIA RTX 5070 Ti, minimized, 112 s a launch; one warm-up
  launch each (the before build's pipeline cache was empty), then 5 v 5 alternating (`runs-all.txt`, `runs.txt`).
- The draws a frame match between variants (3,511 against 3,530 in play): the same route.

## Results, periods 40-100 s (`result-window-40-100s.txt`, `result-frame_lows-after-40s.txt`)

| | before | after | rank test on launches (z) |
|---|---:|---:|---:|
| Average FPS | 182 | 185 | +0.1 |
| Median frame time | 5.5 ms | 5.5 ms | -0.2 |
| 10% low | 144 FPS | 146 FPS | -0.5 |
| 1% low | 116 FPS | 119 FPS | +1.8 |
| CPU% of a core (8 allowed) | 362 | 345 | +5.5 (periods) |
| GPU% | 40 | 42 | -1.3 (periods) |
| FPS per CPU% | 0.50 | 0.56 | -2.1 (periods) |
| Private memory (mean) | 3,420 MB | 3,671 MB | +2.6 |

- No frame-rate gain on Mirror's Edge: its texture uploads are already 0.5 a frame in both variants (73.6 and 74.0
  watched writes a frame), so the write queue has little to save here.
- Less processor for the same frames (z 5.5 over periods), hence more frames per CPU%.
- Private memory +250 MB (every after launch above every before launch): not the code. The two build folders had
  different pipeline-recipe stores: the after one, grown since 2026-11-26, loaded 4,348 recipes and kept 3,536
  pipelines; the before one, new, 751 to 1,241 recipes and 1,247 pipelines (`logs/`, the start and frame lines).
  About 2,300 more pipelines in the driver make the 250 MB. The same store may also spare the after launches some
  pipeline creation in play, so the lows above are not a clean comparison either: to be run again with one recipes
  file copied into both build folders when benchmarks resume.

## The 2x elevator walls, the depth pre-pass and the EQUAL colour pass

`F:\Mirrorsedge\captures\elev_s1_multi.cap` (the reference capture of the elevator at the campaign's start) replayed
by both builds' gfx_replay on the AMD Radeon (lane B), `--swaps`: 40 kicks, 34,967 draws, 577 skipped, 0 failed,
285 resolves in both; the 12 presented frames byte-identical between before and after (`elevator_replay/`,
`swap_11.png`: the walls lit). Renderer time on the replay 22.1 -> 19.9 s, nearly all pipeline creation (cold cache).
