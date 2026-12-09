# Bench v2 gpu scene, increment 2: primitives and vertex formats (2026-12-09)

Any360 0.1.589 (2d56ad9) plus this increment, bench v2 `gpu` against v1 `city`, 600 frames each, --scale 2, uncapped,
5 runs per scene and lane, interleaved. Lane A = cores 0-7 + RTX 5070 Ti; small lane = cores 0-1 + Radeon iGPU.
Medians.

The gpu scene now draws its boxes in five ways by object index (variant = index % 5), each the same box to the pixel
(0 of 921600 pixels differ from the city at 1280x720 for every variant; the check compares the last frame with
`city.txt`'s thumbnail):

| variant | primitive | position | texture coordinates |
|---|---|---|---|
| 0 | triangle strip, primitive reset between faces (VGT_MULTI_PRIM_IB_RESET_INDX, PA_SU_SC_MODE_CNTL bit 21) | k_32_32_32_32_FLOAT | k_32_32_FLOAT |
| 1 | triangle list | k_32_32_32_FLOAT | k_8_8_8_8 |
| 2 | triangle list | three k_32_FLOAT fetches into one register (keep swizzles, w one) | k_2_10_10_10 |
| 3 | triangle list | k_16_16_16_16 signed integers, exponent -1, w one | k_16_16_FLOAT |
| 4 | quad list | k_32_32_32_FLOAT | k_16_16 |

Each check was sabotaged once to prove it sees a break (reset index changed, 2_10_10_10 read as 8_8_8_8, a k_32_FLOAT
offset moved, exponent adjust dropped, quad list drawn as a triangle list): all five fail the picture check (largest
channel difference 96, 65, 47, 113 and 29 of 255). The strip's reset index is a real vertex above the box, so an uncut
strip would draw in sight.

| lane | scene | FPS | median ms | 10% low | 1% low | CPU % of a core | GPU % | private MB | host allocs a frame | PM4 dwords a frame | CP ms a frame |
|---|---|---|---|---|---|---|---|---|---|---|---|
| A | city | 886.8 | 1.06 | 682.2 | 639.1 | 330 | 19 | 997 | 45 | 73077 | 0.481 |
| A | gpu | 564.0 | 1.88 | 506.1 | 474.2 | 448 | 15 | 1005 | 56 | 59825 | 0.695 |
| small | city | 182.2 | 5.44 | 173.6 | 166.3 | 148 | 100 | 942 | 34 | 73077 | 0.670 |
| small | gpu | 181.3 | 5.48 | 173.2 | 166.4 | 190 | 100 | 938 | 52 | 59825 | 0.786 |

The gpu scores are not comparable with increment 1's (722.6 FPS on lane A): the scene changed.

Reading:
- Lane A: the gpu scene is 36% below the city (increment 1: 15%). The boxes change variant every object, so every box
  binds a new vertex shader (IM_LOAD 1521 a frame), a new fetch constant and, for the strip, reset state. Per frame
  (run 3): renderer draws 1.117 -> 1.607 ms, of which pipeline lookups 0.088 and shader lookups 0.023; command
  processor 0.481 -> 0.669 ms (DRAW_INDX 0.281, SET_CONSTANT 0.117, IM_LOAD 0.076, LOAD_ALU_CONSTANT 0.069); system
  calls 4624 -> 14924 a frame (the workers' and render thread's fence yields, as in increment 1).
- Small lane: GPU-bound at 100%, FPS within 0.5%, lows equal; CPU 42 points higher.
- Host allocations a frame: 45 -> 56 (lane A), 34 -> 52 (small lane).

Found on the way: the new render test case "vertex formats:k_32_FLOAT x3 kept" first ended with an exece one
instruction past the shader's last one; the translator read past the words and produced different SPIR-V on 190-293
of 300 translations (random "Unsupported write to export" messages), so the test failed about one launch in three.
Fixed in the test (exec of 5, exece at 7); the bench's shaders were in bounds.

Raw runs: `runs/` (JSON and log per run); `summary.txt` the medians.
