# 2x drawn as views: layer copies only where the rows are read (2026-12-01)

Commit d159d72. Before = 9759025, after = d159d72. Measured with the bench's msaa scene, 6 v 6 alternating, 1200
frames, lane A lock held (`summary.txt`, `run-*.log`, `check-*.log`).

## What the copies were (msaa 2x, one frame, traced with a probe not committed)

Eight copies between a band surface's layers and its rows, 5.5 Mpixels:

- Colour:
  - each band's resolve copied its layers into the rows (384 and 336 pixel rows). The direct resolve from the layers
    took half-float targets only, and the scene's are k_8_8_8_8;
  - the colour layers were reloaded before band 2 (48 rows).
- Depth:
  - band 1's depth layers into its rows, the rows aliased into band 2's depth surface, then band 2's rows into its
    layers;
  - the same back for band 1 the next frame;
  - a depth-into-colour sync copied the depth layers back again.

On the Radeon the colour copies were cheap. The depth copies (D24S8 through a buffer, depth and stencil apart) were
6.2 of the 6.3 ms. Neither a compute reorder (6.6 ms) nor tight copies helped: the cost is the depth image/buffer
copies themselves.

## The change

- **Colour resolves straight from the layers** for float and normalized formats that take storage writes, through a
  variant of the pass that stores without a format. Both colour copies are gone.
- **DropSamples copies less.** The layers' newer rows that a write replaces whole are not copied. The rest stays in
  the layers while it does not meet the rows newer in the rows.
- **AliasLayers.** An EDRAM alias copy between two surfaces drawn as views goes layers to layers: one image copy of
  both layers, instead of writer layers to rows, rows to rows, then rows to reader layers.

After, a frame has 2 layer copies of 48 rows and 2 layer-to-layer alias copies.

## Checks

- `gfx_render_tests`, "2x k_8_8_8_8 resolve from the layers":
  - 0 of 4096 words differ from the copy through the rows;
  - 1 resolve from the layers, no copy into the rows;
  - with `ANY360_VIEWS_RESOLVE_ROWS=1`, through the rows.
- All of `gfx_render_tests`: 0 validation messages on NVIDIA and on the Radeon.
- `--check` passes for msaa2, msaa4, city and xma on both GPUs (`check-*.log`). msaa2 runs the alias copies every
  frame, with its command stream, audio and picture checked.
- Mirror's Edge's elevator capture (`elev_s1_multi.cap`, 12 frames), before against after:
  - 0 pixels differ at scales 1 and 2 on NVIDIA, and at scale 1 on the Radeon;
  - at scale 2 the Radeon differs by up to 199 pixels a frame, but before against before differs by the same.
  - The capture's resolves are half-float and its aliases are not between view surfaces, so none of the new paths
    run on it.

## A/B (median of 6; U = Mann-Whitney U of after over before out of 36: 0 or 36 is p = 0.002)

| Profile | Samples | FPS | 1% low | GPU ms a frame | GPU ms in layer copies | GPU% |
|---|---|---|---|---|---|---|
| 0x3 + Radeon | 2x | 113 -> 209 (U 36) | 90.2 -> 131 (U 36) | 8.78 -> 3.65 (U 0) | 6.77 -> 1.55 (U 0) | 100 -> 78 |
| 0x3 + Radeon | 4x | 217 -> 216 (U 10) | 135 -> 136 (U 24) | 4.24 -> 4.27 (U 29) | 0 -> 0 | 93 -> 92 |
| 0xFF + NVIDIA | 2x | 580 -> 622 (U 29) | 399 -> 415 (U 22) | 0.76 -> 0.36 (U 0) | 0.51 -> 0.12 (U 0) | 44.5 -> 23 |
| 0xFF + NVIDIA | 4x | 675 -> 685 (U 18) | 461 -> 476 (U 25) | 0.237 -> 0.237 (U 15) | 0 -> 0 | 16.5 -> 17 |

- On the small profile, msaa 2x is no longer bound by the copies: 1.85x the frame rate. The rest of its GPU time is
  draws (1.7 ms) and the two alias copies (1.5 ms in "sample resolves").
- On lane A, 2x halves its GPU time; the frame rate there is bound by the CPU (FPS +7%, not proven).
- 4x is unchanged on both: it has no views.
- The small profile ran while other sessions built on cores 8-15.
