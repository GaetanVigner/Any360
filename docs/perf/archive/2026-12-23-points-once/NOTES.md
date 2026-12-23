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
- After the measurements below: lists under 32 points keep the strips (a placeholder until the count sweep), and so does
  RADV by default. `ANY360_POINT_GEOMETRY=1` uses the geometry shader at any count and on RADV, never past the
  device's limits.
- The limits are checked a draw at a time (`VulkanRenderer::PointComponents`): 4 components for each interpolator the
  vertex shader writes and the pixel shader reads, 4 for the position, 4 for the location of the radius or the point
  coordinates. Bowerstone's shader passes 4 interpolators: 24 components. RADV takes 64 in (Mesa's
  radv_physical_device.c: 64 in, 128 out, 256 vertices, 1024 in total), room for 14 interpolators.
- The first draft of the minimum count (7b513398, never run) left the chosen path out of the shader memo's key: a short
  list after a long one with the same shaders would have used the wrong vertex shader. The key has it now, and the
  test draws 40, 8 and 40 points in a row.

## Measured (30440f86: every point list on the new path)

`gfx_replay --bench --async --repeat 4`, last pass, alternating pairs, the card's lane locked. Draw time in ms a frame,
medians; the difference is taken pair by pair (new - old).

| GPU | Capture | Once a corner | Once a point | Difference | Range | Pairs |
|---|---|---|---|---|---|---|
| Radeon | Bowerstone | 53.29 | 35.73 | -17.55 | -17.66 to -17.38 | 5 |
| Radeon | city | 31.09 | 31.13 | -0.04 | -0.08 to +0.18 | 5 |
| NVIDIA | Bowerstone | 1.69 | 1.63 | -0.05 | -0.16 to +0.06 | 3 |
| NVIDIA | city | 1.11 | 1.14 | +0.03 | +0.02 to +0.05 | 3 |

Every pair, draws in ms a frame (once a corner / once a point), scale 1, 2x MSAA as the titles set it:

- Radeon, Bowerstone: 53.287 / 35.631, 53.353 / 35.780, 53.341 / 35.958, 53.268 / 35.734, 53.234 / 35.687
- Radeon, city: 31.021 / 31.199, 31.134 / 31.155, 31.169 / 31.132, 31.085 / 31.006, 31.019 / 30.953
- NVIDIA, Bowerstone: 1.786 / 1.630, 1.685 / 1.633, 1.691 / 1.752
- NVIDIA, city: 1.109 / 1.144, 1.107 / 1.130, 1.108 / 1.160

The other kinds of GPU time and the peak private memory did not move. The city's small loss on NVIDIA, seen in each
pair, is why short lists keep the strips.

- Images on NVIDIA (`--digest`, scales 1 and 2): 0 of 28 Bowerstone frames and 0 of 42 city frames differ; the old path
  run twice also gives the same digests.
- `gfx_render_tests`, both GPUs: 40 overlapping points (own sizes, one in eight zero, W up to 3, point coordinates read,
  blended; auto and 16-bit indices, 1x and 2x MSAA, scales 1 and 2): 0 of 32768 words differ.
- Validation layer over `gfx_render_tests`: 0 errors, both GPUs and both paths. Without the duplicate limit (NVIDIA):
  46 "output not consumed" and 18 "vkGetDeviceProcAddr" warnings, on both paths.

## Not verified

- The final form (minimum count, components counted a draw, RADV default) and its test with lowered limits: PENDING.
- The minimum count: PENDING, from `gfx_render_tests GPU --bench-points` (1 to 4096 points, a light and a heavier vertex
  shader, 1x and 2x MSAA) on both cards.
- The Steam Deck, and any RADV or Intel device. Measure with `ANY360_POINT_GEOMETRY=1` against `=0`, then set RADV's
  default.
- No game was run.
