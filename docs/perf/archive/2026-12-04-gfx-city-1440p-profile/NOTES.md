# 2026-12-04: city at --scale 2 on the Radeon, GPU by kind (Any360 0.1.570)

174 FPS, GPU-bound at 100%. GPU ms a frame:

| Kind | GPU ms a frame |
|---|---|
| draws | 5.00 |
| resolves | 0.90 |
| texture copies | 0.02 |
| write-backs | 0.04 |

## By pixel shader (`ANY360_DRAW_TIMING`)

| Draws | GPU ms a frame | Count |
|---|---|---|
| boxes (`16140dca922a14a5`) | 4.0 | 2492 draws of 36 indices |
| full-screen quads (`0d729bca8d49f6f3`) | 0.83 | 2 draws |

## Per draw or per pixel? (`--objects` x `--scale`, boxes' GPU ms a frame)

| | 500 objects (980 draws) | 2000 objects (2500 draws) |
|---|---|---|
| scale 1 | 0.60 | 0.74 |
| scale 2 | 3.38 | 3.91 |

- **Pixels:** about 5x more GPU at 4x the pixels, with the same draws.
- **Draws:** 2.5x the draws add only 0.14-0.5 ms.

So city at 1440p is pixel-bound: the scene's own fill, not a per-draw overhead in Any360.

## Checked, nothing to fix

- **Box pixel shader on AMD (ISA dump):** no kill and no depth export, so early Z stays available. It does one
  `image_sample_b` and one colour export, with 19 VGPRs.
- **Textures:** they stay BC1/BC2/BC3 on the GPU, not expanded.
- **Render targets:** mutable formats are created with a format list, so colour compression is kept.
- **Readback:** the only resolve read back is the small minimap; the front buffer stays on the GPU.

## The one generic candidate

The 0.9 ms of resolves is mainly the front buffer's resolve at 1440p, a full-screen blit into its resolve image. That
image is then presented by another blit.

The swap can already present straight from the surface (`last_resolve_`, `plain`). Deferring a plain front-buffer
resolve, and doing the copy only if a texture or a read-back reaches that memory, would save one full-screen copy a
frame: about 0.3-0.5 ms, 5-8% of this frame. It needs care where titles sample last frame's front buffer.

## The deferred front-buffer resolve: not a default, a fine-tuning candidate

A title redraws its front buffer's surface every frame. A read of the last frame (a texture over the front buffer's
memory, a readback, a CPU read) comes after the next frame has started drawing into it, so a lazy copy at read time
would copy the wrong frame. The two correct variants:

| Variant | What it does | Gain | Cost |
|---|---|---|---|
| (a) | Copy before the surface's first modification | None: that happens every frame | None |
| (b) | Per front-buffer address, skip the copy (present from the surface) until something reads that memory once, then copy every frame | 0.3-0.5 ms a frame at 1440p on the Radeon, 5-8% of this frame | The first read in a session sees one stale frame: a visible bug |

**Decision (bench handler):** neither becomes a default. A title flag declaring that the title never reads its front
buffer would give (b)'s gain with no learning and no stale frame. That belongs in the later per-title fine-tuning
phase.
