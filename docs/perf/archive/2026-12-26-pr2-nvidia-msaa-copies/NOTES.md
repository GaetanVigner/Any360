# PR 2: 2x MSAA copies by draws on NVIDIA (kte122)

The change, its first tests and its measure in a game are the work of [kte122](https://github.com/kte122): GitHub pull
request 2, commits dec3b9b2 and a6357868, kept as they were sent. Ours on top: 3e7c7cbc (more tests, counters) and
3b7b221f (the half-float probe). Measured on 3b7b221f's code over main 0.1.1498 (140e8813).

## What changes

A 2x surface has a rows image (a pixel's two samples one under the other) and a two-layer image that 2x passes draw.
`ViewsCopyDraw` copies between them by a draw. Without `VK_EXT_shader_stencil_export` (NVIDIA) depth went image ->
buffer -> image instead (a compute pass too above scale 1).

- Depth and stencil without stencil export: one draw writes the depth and stencil 0, then one a stencil bit, under the
  stencil write mask, discarding the fragments without the bit. 9 draws a copy.
- Half-float images that hold formats 3 and 12 (10-bit floats) take the one-draw colour copy.
- Ours: that second part only on a card whose draws keep every half (below).

What we did not have: 2026-12-22-edram-draws left depth on the copy on NVIDIA, and float formats on the copy on every
card. 2026-12-04-gfx-colour-views-draw-rejected left out a colour draw for its 10% low on NVIDIA; here the 10% low is
not worse in any cell.

Still copied on NVIDIA: `DepthStencilCopy` and `RowsCopyDraw` (to `vkCmdCopyImage`), `DepthWordsDraw` and the fused
colour words (to `vkCmdCopyBufferToImage`). They too are conditioned on stencil export.

## kte122's measure

Mirror's Edge, first level, 3840x2160, RTX 4090, driver 620.70.06, Linux: MSAA resolves 26.5 -> 0.7 ms a frame, 27 ->
about 100 FPS. Not reproduced here.

## The half floats: a condition on the card

The PR drew them everywhere, on the ground that such a surface never holds a NaN. The console's format has none; the
host's half-float image does (a pixel shader leaves some). The Radeon's draw changes NaNs on the way into the layers
(7C01 -> FE00), the RTX's does not.

At start the renderer sends all 65,536 halves, in each of the four channels, through the two pipelines these copies use
and compares the bits. Changed: Radeon 8180 of 262,144 into the layers, 0 back; RTX 0 and 0. Formats 3 and 12 are drawn
only when nothing changed. Cost 2.4 to 3.9 ms a start (a renderer made on an idle GPU took up to 46 ms once).
`ANY360_HALF_COPY_DRAW=1` / `0` forces the draw / the buffer. The first version took 70 to 110 ms: it read its results
from uncached memory.

Not written: the same copy through an integer view of the images, which should keep every bit on any card. It needs
mutable-format images, whose cost was not measured.

## Exactness

`gfx_render_tests` on the RTX 5070 Ti and the Radeon iGPU, plain, under the validation layer (core and
synchronization), and under it with D32S8: 0 failing checks, 0 validation errors in the six runs.

| Against a model on the CPU, scales 1 and 2, one and two samples | texels checked inside | wrong | outside | wrong |
|---|---|---|---|---|
| The renderer's choice, each card | 17,400,894 | 0 | 41,581,506 | 0 |
| Through the buffer, each card | 27,174,810 | 0 | 31,807,590 | 0 |
| Radeon without stencil export (NVIDIA's draws) | 17,400,894 | 0 | 41,581,506 | 0 |
| Half floats kept off the draws, each card | 5,800,298 | 0 | 13,860,502 | 0 |

Every half pattern both ways: 11,600,596 copied, 0 changed. With the draw forced on the Radeon 361,966 change and the
test fails. Four faults put into the copies on purpose (a stencil bit left out, a column too many, a wrong layer read, a
wrong layer loaded) each failed on both cards (run on 3e7c7cbc).

Replays of three captures (Crackdown's city, Mirror's Edge's elevator, Split/Second's race) gave the same digests by
copies and by draws at scales 1 and 2 on both cards (38 swaps a scale and card), and the bench's 2x and 4x pictures are
the expected ones.

## Cost

### Against main's own program

Mirror's Edge's elevator capture (`gfx_replay --bench`), three programs: main's (549132d1, 0.1.1498's layer code), the PR
with the condition, and the PR's again with an unused environment variable (the control). 12 launches each, the order
drawn at random in each round, 5 passes of 6 kept, both lanes held; 2 launches of 144 disturbed and dropped. Median ms a
frame; the interval is a 95% bootstrap of the medians' ratio, p a rank test by 20,000 permutations.

| Card, scale | | main | PR | control | PR against main | p | control against PR |
|---|---|---|---|---|---|---|---|
| RTX, 1 | frame | 8.905 | 8.115 | 8.134 | -8.9% (-12.0 to -3.8) | < 0.001 | +0.2% |
| RTX, 1 | GPU | 3.473 | 2.664 | 2.709 | -23.3% (-26.9 to -18.0) | < 0.001 | +1.7% |
| RTX, 1 | layer copies | 1.072 | 0.180 | 0.183 | -83.2% | < 0.001 | +1.4% |
| RTX, 2 | frame | 15.830 | 11.550 | 11.539 | -27.0% (-30.7 to -25.5) | < 0.001 | -0.1% |
| RTX, 2 | GPU | 9.237 | 5.458 | 5.468 | -40.9% (-41.3 to -40.8) | < 0.001 | +0.2% |
| RTX, 2 | layer copies | 4.335 | 0.581 | 0.581 | -86.6% | < 0.001 | +0.1% |
| Radeon, 1 | frame | 47.745 | 47.745 | 47.755 | 0.0% (-3.0 to +1.5) | 0.79 | 0.0% |
| Radeon, 1 | GPU | 37.727 | 37.579 | 37.647 | -0.4% (-0.6 to +0.2) | 0.15 | +0.2% |
| Radeon, 2 | frame | 151.126 | 150.542 | 150.484 | -0.4% (-1.5 to +1.1) | 0.79 | 0.0% |
| Radeon, 2 | GPU | 135.102 | 134.992 | 134.953 | -0.1% (-0.5 to +0.3) | 0.44 | 0.0% |

The control never differs from the PR (p 0.18 and more). On the Radeon a frame slower by more than about 1.5% is
excluded, a smaller loss is not. `raw/truemain*`, `raw/sum3.py`.

### The earlier series: one program, main's condition behind a switch

These compare the copies' paths, not main's program. On the Radeon the switch changes nothing, both sides ran the same
code: its rows say nothing about the PR. 12 more launches a side there gave +3.4% of frame time at scale 1 (p 0.005)
between those two identical sides, alternating; its cause is not known, and it did not come back in the series above.

Windows, headless, 5 launches a variant, alternating, both lanes held. Median [least-most]; p from an exact rank test
(0.008 is the least 5 against 5 can give). `main` is main's own path (its condition put back in the same binary by a
local switch, never committed).

`any360_bench --scene msaa --samples 2`, RTX 5070 Ti. 6 depth and 2 colour copies a frame are drawn (main: 7 of 9 through
the buffer).

| Scale | | main | PR | p |
|---|---|---|---|---|
| 1 | layer copies, GPU ms | 0.800 [0.799-0.801] | 0.274 [0.274-0.275] | 0.008 |
| 1 | GPU ms a frame | 1.063 [1.062-1.064] | 0.533 [0.533-0.534] | 0.008 |
| 1 | FPS | 537.3 [526.5-546.8] | 619.2 [512.0-623.2] | 0.151 |
| 1 | 10% low / 1% low FPS | 535.2 / 68.7 | 569.6 / 72.2 | 0.151 / 0.095 |
| 2 | layer copies, GPU ms | 3.370 [3.365-3.374] | 0.781 [0.781-0.784] | 0.008 |
| 2 | GPU ms a frame | 3.815 [3.809-3.819] | 1.215 [1.215-1.219] | 0.008 |
| 2 | FPS | 219.2 [217.6-221.9] | 516.4 [505.2-541.2] | 0.008 |
| 2 | 10% low / 1% low FPS | 241.9 / 33.0 | 504.2 / 68.0 | 0.008 / 0.008 |
| 3 | layer copies, GPU ms | 7.210 [7.191-7.211] | 1.597 [1.596-1.597] | 0.008 |
| 3 | GPU ms a frame | 7.971 [7.951-7.971] | 2.306 [2.305-2.306] | 0.008 |
| 3 | FPS | 110.3 [109.3-111.5] | 358.5 [348.3-361.4] | 0.008 |
| 3 | 10% low / 1% low FPS | 116.0 / 19.7 | 394.4 / 60.5 | 0.008 / 0.008 |

At scale 1, where the old path has no compute pass, the 9 draws still cost a third of the copies. The FPS gain there is
not proven (one launch of the PR at 512). Private memory is the same.

Mirror's Edge's elevator capture (`gfx_replay --bench`), layer copies in GPU ms a frame, split. The third step is the
10-bit floats, one copy a frame.

| Card, scale | main | PR, depth and stencil alone | PR with the condition | PR, half floats forced |
|---|---|---|---|---|
| RTX, 1 | 0.957 | 0.557 | 0.270 | same as the condition |
| RTX, 2 | 4.572 | 0.893 | 0.601 | same as the condition |
| Radeon, 1 | 1.940 | same as main | 1.924 | 1.666 |
| Radeon, 2 | 12.186 | same as main | 12.272 | 10.172 |

- RTX: main against the PR p 0.008 at both scales. The 10-bit part alone: p 0.095 at scale 1, 0.008 at scale 2.
- Whole GPU ms on the RTX: 9.640 -> 5.761 at scale 2 (p 0.008). At scale 1 nothing can be said (3.291 against 4.274, p
  0.69): single launches ran from 3.2 to 7.4 ms, probably the card's clocks, which were not recorded.
- Radeon, the condition against the forced draw alone: being exact costs 0.26 ms a frame at scale
  1 and 2.1 ms at scale 2 against the forced draw (p 0.008).

Flushes: the same batches a frame with and without the PR in every cell (1.00; 30.44 and 30.42), and no copy found the
64-set pool full.

A first series of 150 launches (`raw/timed-first-series-*`) is not used: 103 were marked disturbed. The mark came from
a counter that reads 0.5 to 0.7 cores on the idle machine. The rule (one core) was kept, the load taken from the other
processes' own CPU time (0.30 to 0.62 cores), and the cells that decide run again. Both series give the same picture.
Radeon msaa scene, first series only, main against the PR: no difference (GPU ms 3.679 and 3.685 at scale 1).

## The two checks that fail for kte122

`gfx_render_tests.cpp`, "right == rows * depth_pitch && cleared > 0", fails twice on kte122's RTX 4090 under Linux, with
and without the PR. It passes here. Visiting the surfaces in the opposite order in `ClearColourOverDepth` fails the same
line twice on the RTX and not on the Radeon: the order of a hash table, which differs between standard libraries, decides
which surface is taken as the newest. A fault of main, not of the PR. Inferred: kte122's output was not seen.

## Not proven

- No game was run here; nothing measured under Linux or on an RTX 4090.
- The Radeon without stencil export fails "drawn, then restored as colour words" (2 checks). So does main with
  `ANY360_DEPTH_COPY_IMAGE=1`: the driver's hierarchical depth after a copy into a depth image (docs/GFX.md).
- The 1% lows are of 2500 to 3000 frames a launch, in a scene with stalls of its own in both variants.
