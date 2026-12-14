# One-sample resolves of a 2x surface drawn as views, from that sample's layer (2026-12-14)

Branch msaa2x-onesample. Row "MSAA resolves" of docs/perf/gpu-functions.md (the 2x layer loads and copies back).

## Profile (ss_race, scale 2)

A new GPU kind, "2x layer copies" (kGpuLayerCopies), times CopyViews apart from the other MSAA work (the in-game
log and the bench title still add it into "MSAA resolves", so their lines stay comparable).

Before: NVIDIA 13.7 ms a frame of 102.5 (Radeon 234 of 989) in layer copies; 90 loads and 193 copies back a replay
(521 Mpixels). Skipping every copy (a diagnostic switch, wrong frames) gave the upper bound of their cost: NVIDIA
102.5 -> 84.6 ms, Radeon 989 -> 606 ms.

A log of each copy with the call that made it showed the copies back, 90 of 193 (a third of the pixels), coming
from guest resolves that copy one sample (sample 0 or 1, B8G8R8A8): the path that resolves straight from the layers
only averaged both samples, so those resolves copied both layers into the rows image (image to buffer, a compute
reorder, buffer to image) and then blitted one sample's rows a pixel row at a time.

## Change

That sample's layer already holds it at the destination's own rows: one blit from the layer (any format a blit
takes), nothing copied into the rows. The layers stay newer; they are copied back only if something reads the rows.
The same conditions as the averaging path (2x guest surface drawn as views, colour, layers not stale over the
rectangle), plus one sample selected and no k_16_16_16_16 conversion.

## Checks

- gfx_render_tests: k_8_8_8_8 one-sample resolves at scales 1 and 2, samples 0 and 1: every word equal to the copy
  through the rows (ANY360_VIEWS_RESOLVE_ROWS=1), the samples differ along the triangle's edges, 1 resolve from the
  layer and 0 copies into the rows (through the rows: 1 copy). Both GPUs, under synchronization validation.
- Frames (frames.txt): Crackdown city and interior, Split/Second race, scales 1 and 2, NVIDIA and Radeon, new vs a
  base binary built at the branch's base: every swap identical.

## Timing (bench_summary.txt; ss_race scale 2, uncapped, 6 alternating runs, first dropped, median of 5)

| GPU | frame ms base -> new | resolves ms | host allocations | peak private MB |
|---|---|---|---|---|
| NVIDIA RTX 5070 Ti | 104.20 -> 60.59 (-41.8%) | 44.37 -> 5.59 (-87.4%) | 4393705 -> 4394164 | 4761 -> 4759 |
| Radeon iGPU | 876.35 -> 817.49 (-6.7%) | 118.60 -> 102.83 (-13.3%) | 4399394 -> 4399362 | 4665 -> 4675 |

Copies back per replay: 193 -> 58; resolves from the layers: 0 -> 270.

## What is left, and its limit

After the change the layer copies still cost (copies skipped, same diagnostic switch): NVIDIA 60.6 -> 50.0 ms,
Radeon 822 -> 581 ms; depth copies the larger part (NVIDIA 60.6 -> 53.0 skipping depth alone, Radeon 822 -> 637).
They come from the title itself: passes it draws with one sample write the depth and colour rows between its 2x
passes (14 depth and 36 colour draws as rows a replay pass), so each next 2x pass needs the rows moved into the
layers. Those moves cannot be removed; only each copy can be made cheaper (one read and one write instead of the
three passes at scales above 1). Not done here: stopped by the 2026-12-14 freeze, recorded as the next step.

This change removes the copies a one-sample resolve made, all of them (90 of 90), at the cost of one blit of the
resolved rectangle, which any resolve of those texels costs: for that path it is at its floor.
