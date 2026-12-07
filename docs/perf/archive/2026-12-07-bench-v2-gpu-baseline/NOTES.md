# Bench v2 gpu scene: baseline (2026-12-07)

Any360 0.1.587 (2a985fc), bench v2 `gpu` against v1 `city`, 600 frames each, --scale 2, uncapped, 5 runs per scene and
lane, interleaved. Lane A = cores 0-7 + RTX 5070 Ti; small lane = cores 0-1 + Radeon iGPU. Medians.

The gpu scene draws the same picture as the city (0 of 921600 pixels differ at 1280x720; the check compares its last
frame to `city.txt`'s thumbnail), submitted with the PM4 packets the titles use and the other scenes do not:
INVALIDATE_STATE, SET_BIN_SELECT_LO/HI, SET_BIN_MASK_LO/HI and REG_RMW at frame start, shaders by IM_LOAD from a
physical blob, 2000 box matrices by LOAD_ALU_CONSTANT from the object slots (now physical memory), and a MEM_WRITE
fence with a WAIT_REG_MEM on it at frame end. The workers rewrite a slot only once the fence of two frames ago passed.

| lane | scene | FPS | median ms | 10% low | 1% low | CPU % of a core | GPU % | private MB | host allocs a frame | PM4 dwords a frame | CP ms a frame |
|---|---|---|---|---|---|---|---|---|---|---|---|
| A | city | 846.3 | 1.09 | 700.5 | 602.8 | 351 | 18 | 999 | 44 | 73077 | 0.502 |
| A | gpu | 722.6 | 1.44 | 617.3 | 529.2 | 442 | 15 | 997 | 53 | 47355 | 0.547 |
| small | city | 182.2 | 5.45 | 173.8 | 169.0 | 144 | 100 | 942 | 39 | 73077 | 0.650 |
| small | gpu | 182.2 | 5.45 | 173.6 | 166.5 | 194 | 100 | 938 | 49 | 47355 | 0.609 |

Reading:
- Lane A: the title-style submission costs 15% of FPS and 91 points of CPU for 35% fewer PM4 dwords. Per frame (run 3):
  title render 1.212 -> 0.249 ms (no matrices copied into the packets), command processor 0.493 -> 0.547 ms,
  renderer draws 1.062 -> 1.246 ms, title main 0.700 -> 0.854 ms (the workers yield on the fence before rewriting a
  slot). The extra CPU is the workers' and render thread's fence yields plus the renderer's slower draws with constants
  loaded from guest memory; where exactly is the next measurement.
- Small lane: GPU-bound at 100%, same FPS; the 1% low is 1.5% lower and CPU is 50 points higher.
- Host allocations per frame rise by 9-10 (44 -> 53, 39 -> 49).

Raw runs: `runs/` (JSON and log per run).
