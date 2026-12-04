# 2026-12-04: a colour surface's rows and layers copied by a draw: tried, left out

## Tried

`CopyViews` of a colour surface by a draw, one pass each way (a fragment shader reads the source as a texture and
writes the destination as the colour attachment):

- **into the rows:** each host row of the rows image reads its sample's layer;
- **into the layers:** one view each reads its rows;
- **formats:** only those whose texels come back the same through a float (UNORM, float);
- **before:** the image to buffer copy, compute reorder and buffer to image copy.

No stencil export is needed, so it ran on NVIDIA too.

The test in `gfx_render_tests`, both directions at scales 1 and 2, was bit-exact against the buffer path on both GPUs
with 0 validation messages. The bench checks (msaa2, msaa4, city, hdr, records) passed on both GPUs.

## Measure (`summary.txt`, logs)

msaa 2x at `--scale 2`, 5 v 5, the same binary with `ANY360_VIEWS_COPY_BUFFER=1` for "before". Other sessions'
builds were running throughout.

| Lane | FPS | 10% low | 1% low | GPU ms a frame |
|---|---|---|---|---|
| small (0x3 + Radeon) | 62.8 -> 63.8 (p = 0.17) | 60.4 -> 61.2 | 53.7 -> 54.3 | 15.91 -> 15.65 (p = 0.15) |
| a (0xFF + NVIDIA) | 655 -> 649 (p = 0.15) | 537 -> 524 (p = 0.016, worse) | 457 -> 451 | 0.78 -> 0.74 (p = 0.008) |

- **Small lane:** the view copies ("sample resolves") went from 3.47 to 3.32 ms. The colour copies are a small share
  of the 3.5 ms left after the depth/stencil copy by a draw, not the 4.8 ms measured before that change.
- **Decision:** lane A's 10% low is worse (lows rule), and nothing else is significant, so the change was left out.

## What remains

At 1440p on the Radeon, msaa 2x's view copies take about 3.3 ms a frame:

- the depth alias copies, now by draws;
- the depth `CopyViews`;
- the colour `CopyViews`.

Removing them is the shared-image design (2026-12-04-gfx-shared-depth-image-design), deferred.
