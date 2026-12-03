# 2026-12-03: msaa's GPU time by kind on the Radeon, and a compute resolve that lost

The msaa scene is GPU-bound on the small lane (cores 0-1 + Radeon), at about 4.2 ms of GPU a frame at 4x and 3.6 ms
at 2x. The bench's end-of-run line gives the GPU time by kind (`GpuMark`). Its timestamps are written at
ALL_COMMANDS and sorted by value before each interval goes to the kind that started it, so threaded render passes,
whose marks are recorded at the flush, are attributed correctly.

## Where the GPU time goes (`split-*.log`)

Two temporary marks were added for these runs (not kept):

- **First run (`split-split1-*`):** the mark before `ResolveSamples` in `ResolveOnGpu` was counted as "sample
  resolves".
- **Second run (`split-split-*`):** a mark after the blit was counted as "texture copies".

| Work | 4x, ms a frame | 2x, ms a frame |
|---|---|---|
| draws | 2.40 | 1.65 |
| colour resolves | 1.00 for the linear blit that averages the 2x2 samples (3 bands + minimap), 0.63 for the transitions, write-back copy and half-pixel fill after it | 0.22 |
| sample resolves (layers into rows, `CopyViews`) | 0 | 1.56-1.60 |
| depth resolves | 0.21 | 0.15 |

The other kinds take under 0.03 ms each.

At 2x, two of the three band resolves are made straight from the layers. The third goes through the rows: one depth
into colour copy a frame writes the colour surface's rows, so its layers are stale over that band. That band's
resolve copies the layers into the rows (245760 host pixels), and a later draw copies the rows back into the layers.

## Tried: the 4x colour resolve by the averaging compute pass, not the blit

What was tried: the half-float averaging shader (`BuildFixed16ResolveShader`) with a destination of any format
(StorageImageWriteWithoutFormat), for multisampled colour resolves into a storage-capable format.

Results (`averaged-resolve/summary.txt`, 5 v 5, the same binary with `ANY360_RESOLVE_BLIT=1` for "before"):

- **Pixels:** the bench's checks passed, at most 1 of 255 off.
- **GPU time at 4x:** worse on both lanes, p = 0.008:

| Lane | Before, ms a frame | After, ms a frame |
|---|---|---|
| small | 4.25 | 4.42 |
| lane a | 0.24 | 0.28 |

- **FPS:** unchanged.
- **2x:** unchanged; its resolves come from the layers.

The blit is the faster resolve on both drivers, so the change was left out.

## Next

The largest generic GPU cost left at 2x is the views copies around the depth into colour band, about 1.6 ms a frame
on the Radeon. The depth into colour copy could write the layers of a surface drawn as views, so its rows and layers
stay in step. At 4x the blit and the copy-back after it, together about 1.6 ms, are the resolve's floor on this path.
