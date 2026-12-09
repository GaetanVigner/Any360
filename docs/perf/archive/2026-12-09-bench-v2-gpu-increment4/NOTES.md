# Bench v2 gpu scene, increment 4: textures (2026-12-09)

Any360 0.1.607 (73849fc: this increment on 50d56e1), bench v2 `gpu` against v1 `city`, 600 frames each, --scale 2,
uncapped, 5 runs per scene and lane, interleaved. Lane A = cores 0-7 + RTX 5070 Ti; small lane = cores 0-1 + Radeon
iGPU. Medians. Builds of other sessions ran on cores 8-13 during the runs.

The texture probe: after the minimap the frame draws 16 cells of 64x64 texels (one pixel a texel, point sampling) into
a 512x128 target and resolves it to memory (256 KB, a resolve the renderer reads back for the CPU). The check reads the
last frame's resolve and compares every texel with what its texture held.

| cell | texture | what a loss of it shows (texels wrong of 4096) |
|---|---|---|
| 0 | k_8, tiled, 8-in-32 | endian 0 instead: 4034 |
| 1 | k_5_6_5 | read as k_8_8_8_8 instead: 4094 |
| 2 | k_16_16 | tiled flag cleared: 4086 |
| 3 | DXT2_3 (end-point blocks, 4-bit alpha) | read as DXT1: 4096 |
| 4 | DXN | swizzle x/y swapped: 4043 |
| 5 | k_24_8_FLOAT depth, drawn by the frame (16 rectangles of known depths) and resolved | depth copy not selected in RB_COPY_CONTROL: 4096 |
| 6-11 | the six faces of a k_8_8_8_8 cube (tfetchCube) | each cell fetching the next face: 4096 each |
| 12-15 | four z slices of a 3D k_8_8_8_8 texture | each cell fetching the next slice: 4096 each |
| all | the probe's resolve | no resolve (the 0xEE marker stays): 4096 each |
| all | the CPU's rewrites (one of the seven textures every 10 frames) | rewrites skipped: 4059-4096 in 15 cells |

Each loss was forced once in a debug build (since removed). Expected values are computed from the texture contents,
not from a capture: a texel is right only if format, endianness, tiling, face, slice and swizzle are all right.

At --scale 2 the checks failed (`runs/check_a.log`, `runs/check_small.log`). This was first read as resolves not
reaching guest memory, which was wrong: they are written back at both scales (1.0 a frame). There were two bench
causes, both fixed in the next push (the commit "bench: the frame and probe checks at a resolution scale"):
- `check the last frame was read back` compared the frame's host size (2560x1440) with the guest's, for the city scene
  too.
- The probe drew its cells with edges on D3D's pixel centres. At 2x, a cell's first host column and row lay outside
  it and kept the neighbour's texels, and its texture coordinates fell on texel edges.

Left open (no title known to do it): quads of different textures composed side by side inside a target (an atlas),
with D3D's pixel centres and edges on whole pixels, would show the same one-host-pixel seam at 2x. The resolve's
half-pixel fill covers only its top-left. Black Ops' known pass covers the whole target and is handled.

| lane | scene | FPS | median ms | 10% low | 1% low | CPU % of a core | GPU % | private MB | host allocs a frame | PM4 dwords a frame | CP ms a frame |
|---|---|---|---|---|---|---|---|---|---|---|---|
| A | city | 691.5 | 1.41 | 605.0 | 528.6 | 308 | 15 | 1081 | 54 | 73077 | 0.540 |
| A | gpu | 486.9 | 2.06 | 433.8 | 404.9 | 433 | 16 | 1130 | 61 | 61246 | 0.682 |
| small | city | 181.7 | 5.45 | 173.1 | 166.4 | 148 | 100 | 1007 | 50 | 73077 | 0.628 |
| small | gpu | 181.1 | 5.34 | 159.8 | 109.5 | 185 | 97 | 1043 | 58 | 61246 | 0.960 |

Reading:
- Lane A: the city itself is 19% below increment 3's run (856.3), on a newer main and with builds running; the ratio
  holds: gpu at 70% of the city (increment 3: 69%).
- Small lane: the gpu scene drops from 8% above the city to level (197.0 -> 181.1), and its 1% low from 181.9 to
  109.5: the probe pass, its 256 KB read back every frame and the texture rewrite every 10 frames. CP time a frame
  0.833 -> 0.960 ms.
- Private memory +36 MB (lane A) and +27 MB (small lane) over the city; host allocations a frame 61 and 58.

Raw runs: `runs/` (JSON and log per run); `summary.txt` the medians.
