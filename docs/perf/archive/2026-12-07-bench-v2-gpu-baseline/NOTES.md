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

## The command processor by packet (--packet-stats, same day, Any360 0.1.588 + the report)

Lane A, --scale 2, 600 frames, run 2 of 3 (the three agree within 0.04 ms a packet), ms a frame (packets a frame):

| | city | gpu |
|---|---|---|
| FPS | 836.9 | 713.0 |
| command processor | 0.505 | 0.492 |
| DRAW_INDX | 0.259 (2503.9) | 0.258 (2503.9) |
| SET_CONSTANT | 0.169 (5045.7) | 0.086 (3209.4) |
| LOAD_ALU_CONSTANT | - | 0.069 (1836.3) |
| IM_LOAD / IM_LOAD_IMMEDIATE | 0.001 (4.0) | 0.001 (4.0) |
| WAIT_REG_MEM, REG_RMW, INVALIDATE_STATE, the 4 bin packets, MEM_WRITE | - / 0.001 | 0.001 together |
| renderer draws | 1.068 | 1.261 |
| title main (workers) | 0.696 | 0.834 |

No packet the gpu scene adds is costly: the command processor's time is the same, LOAD_ALU_CONSTANT costing what the
SET_CONSTANTs it replaces did. The 15% is outside the packets: the renderer's draws take 0.19 ms more a frame and the
title's main side 0.14 ms more (the workers yield on the fence before rewriting a slot). The slots now live in physical
memory under the CPU's write watch, so each frame's slot writes also reach the renderer as guest memory written; that
is the first suspect for the draws' extra time. Fixing it comes after the coverage increments.
