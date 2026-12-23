# 2026-12-23: point lists, the guest's vertex shader once a point

Branch `fn-gpu-radeon-points`, from origin/main c688b608.

## Why

A replay of Fable II's Bowerstone takes about 66 ms of GPU time a frame on the Radeon iGPU, 53 of them draws. About
24 ms are one vertex shader (`863A17827E683526`, very likely the grass): some 50 point lists of 4096 points. The
renderer drew a point as a four-vertex strip and ran the whole guest vertex shader once a corner. With 2x MSAA (two
views) and the title's two tiles that is 16 runs a point, where the console does 2. The cost did not move with the
resolution (484 us a draw at scales 1 and 2) and halved with one sample: it is vertex work.

## What

- The translator's modification `point_in_geometry_shader` runs the guest's shader once a point and writes the centre
  and the clip-space radius. `point_shader.cpp` builds a geometry shader that emits `centre +- radius` in the strip's
  corner order, NoContraction: the same bits. A point with a zero radius covers nothing and is skipped. The draw needs
  no host index buffer.
- The strips stay for user clip planes, vertex shaders that export to memory, devices without geometry shaders under
  multiview or without room for the shader's interpolators, and `ANY360_POINT_GEOMETRY=0`.
- After the measurements below: lists under 32 points keep the strips, and so does RADV by default. RADV takes 64
  geometry input components (14 interpolators), so the room is checked a draw at a time. `ANY360_POINT_GEOMETRY=1`
  uses the geometry shader wherever the device can, at any count.

## Measured (30440f86: every point list on the new path)

`gfx_replay --bench --async --repeat 4`, last pass, alternating pairs, the card's lane locked. Draw time in ms a frame,
medians; the difference is taken pair by pair (new - old).

| GPU | Capture | Once a corner | Once a point | Difference | Range | Pairs |
|---|---|---|---|---|---|---|
| Radeon | Bowerstone | 53.29 | 35.73 | -17.55 | -17.66 to -17.38 | 5 |
| Radeon | city | 31.09 | 31.13 | -0.04 | -0.08 to +0.18 | 5 |
| NVIDIA | Bowerstone | 1.69 | 1.63 | -0.05 | -0.16 to +0.06 | 3 |
| NVIDIA | city | 1.11 | 1.14 | +0.03 | +0.02 to +0.05 | 3 |

The other kinds of GPU time and the peak private memory did not move. The city's small loss on NVIDIA, seen in each
pair, is why short lists keep the strips.

- Images on NVIDIA (`--digest`, scales 1 and 2): 0 of 28 Bowerstone frames and 0 of 42 city frames differ; the old path
  run twice also gives the same digests.
- `gfx_render_tests`, both GPUs: 40 overlapping points (own sizes, one in eight zero, W up to 3, point coordinates read,
  blended; auto and 16-bit indices, 1x and 2x MSAA, scales 1 and 2): 0 of 32768 words differ.
- Validation layer over `gfx_render_tests`: 0 errors, both GPUs and both paths. Without the duplicate limit (NVIDIA):
  46 "output not consumed" and 18 "vkGetDeviceProcAddr" warnings, on both paths.

## Not verified

- The final form (32-point minimum, room a draw, RADV default): PENDING.
- The Steam Deck, and any RADV or Intel device. Measure with `ANY360_POINT_GEOMETRY=1` against `=0`, then set RADV's
  default.
- The 32-point minimum is a judgement, not a measured break-even.
- No game was run.
