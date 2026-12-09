# Bench v2 gpu scene, increment 3: render state (2026-12-09)

Any360 0.1.600 (949c410) plus this increment, bench v2 `gpu` against v1 `city`, 600 frames each, --scale 2, uncapped,
5 runs per scene and lane, interleaved. Lane A = cores 0-7 + RTX 5070 Ti; small lane = cores 0-1 + Radeon iGPU.
Medians.

The state the titles set and the scene did not:

| state | where | what a loss of it shows |
|---|---|---|
| back-face culling (PA_SU_SC_MODE_CNTL cull_back), strips included | every box, all five variants | culling the front faces instead: 567377 pixels differ |
| stencil write (always, replace on z pass, ref 1) and test (equal 0) | the billboard and boxes write; the ground is drawn again after the boxes with depth always where the stencil is 0 | no stencil write: the ground covers the boxes, 524462 pixels |
| depth greater-equal | the ground drawn again in red after the boxes | less-equal instead: the red ground shows, 533841 pixels |
| polygon offset (front and back, slope -2, constant -64: toward the viewer) | the same red ground | no offset: it passes the greater-equal test, 533841 pixels |
| alpha test (greater than 0.5, RB_ALPHA_REF) | a full-screen quad of alpha 0.25 after the boxes | no alpha test: the quad covers the screen, 921600 pixels |

Each loss was forced once in a debug build (since removed). Each changes 57-100% of the 1280x720 frame, far past the
thumbnail check's 12 of 255. With the state right, 15 of 921600 pixels differ from the city: all are box edges at a
distance where a back face won the depth tie before culling (0 differ with culling off). The thumbnail check sees 0 of
255 against the city's expected picture.

| lane | scene | FPS | median ms | 10% low | 1% low | CPU % of a core | GPU % | private MB | host allocs a frame | PM4 dwords a frame | CP ms a frame |
|---|---|---|---|---|---|---|---|---|---|---|---|
| A | city | 856.3 | 1.10 | 683.2 | 609.2 | 327 | 18 | 998 | 44 | 73077 | 0.525 |
| A | gpu | 591.4 | 1.72 | 503.4 | 462.6 | 452 | 17 | 1009 | 56 | 59960 | 0.709 |
| small | city | 182.5 | 5.44 | 173.9 | 169.8 | 148 | 100 | 942 | 39 | 73077 | 0.681 |
| small | gpu | 197.0 | 5.06 | 189.9 | 181.9 | 188 | 100 | 945 | 51 | 59960 | 0.833 |

The gpu scores are not comparable with increment 2's: the scene changed.

Reading:
- Small lane (GPU-bound at 100%): the gpu scene is now 8% faster than the city (197.0 vs 182.5), with lows 7-9% higher.
  Culling drops about half the boxes' triangles, which outweighs the three extra full-size draws.
- Lane A: the gpu scene is 31% below the city (increment 2: 36%). Per frame (run 3): renderer draws 1.513 ms (pipeline
  lookups 0.057, shader lookups 0.023), command processor 0.714 ms (DRAW_INDX 0.317, SET_CONSTANT 0.122, IM_LOAD 0.073,
  LOAD_ALU_CONSTANT 0.072), 14001 system calls (the fence yields, as in increments 1-2). The vertex shader and fetch
  constant per box (increment 2) are still the main cost.
- Host allocations a frame: 44 -> 56 (lane A), 39 -> 51 (small lane); private memory +11 MB and +3 MB.

Raw runs: `runs/` (JSON and log per run); `summary.txt` the medians.
