# 2026-12-04: depth and stencil copied between surfaces' layers by a draw (stencil export)

## Why

At `--scale 2` (1440p) on the Radeon, msaa 2x spent most of its GPU time in copies between surfaces drawn as views.
The largest was `AliasLayers`: two depth surfaces one tile row apart, each copied into the other every frame with
`vkCmdCopyImage` (depth and stencil). Its cost on this AMD driver:

- about 10 ms a frame, around 5 ms a call;
- a stencil-only copy still took 8.4 ms;
- on NVIDIA the same copies take 0.1 ms.

Notes: `opt1-copyviews.md` in the bench handler's notes.

## Change

When the device has `VK_EXT_shader_stencil_export`, `AliasLayers` copies a depth surface's layers by a draw. It falls
back to `vkCmdCopyImage` when the extension is absent; NVIDIA's Windows driver here does not expose it.

**The draw:**

- a triangle over the destination's rows, both layers at once (`viewMask` 0b11);
- the fragment shader reads the source's depth and stencil (2D-array views of each aspect, `texelFetch` at the
  view's layer);
- it writes `gl_FragDepth` and the stencil reference, with depth ALWAYS and stencil ALWAYS/REPLACE;
- the shaders are built with the SPIR-V builder (`depth_stencil_copy_shader.cpp`).

**The renderer's state:** the draw binds its own pipeline and set, which invalidates the dynamic state the renderer
tracks for its draws (stencil reference, depth bias). So it marks `recorded_` invalid. Before that fix, the stencil
draws after a copy ran with an undefined reference; the validation layer flagged it, and the new test caught it as
wrong stencil.

`ANY360_DEPTH_COPY_IMAGE=1` keeps the image copy, for A/Bs.

## Tests

`gfx_render_tests`, "depth and stencil between 2x surfaces' layers", at scales 1 and 2:

1. A sloped plane with stencil 0x5A, and 0xA5 over a triangle, is drawn into a 2x depth surface.
2. A surface one tile row down takes its rows.
3. Its depth (both samples) is resolved, and its stencil is read by colour draws with stencil EQUAL 0xA5 and 0x5A.

On the Radeon (the draw path), 0 of 12288 words differ from the image copy, with 571-573 depth values and both
stencil colours present. On NVIDIA (no stencil export) both runs take the image copy. 0 validation messages.

The bench's `--check` pictures passed on both GPUs: msaa2, msaa4, city, hdr, records.

## Measure (`summary.txt`, the `a_*`/`small_*` logs)

msaa 2x at `--scale 2`, 5 v 5, the same binary with `ANY360_DEPTH_COPY_IMAGE=1` for "before"; no build running.

| Lane | FPS | 10% low | 1% low | GPU ms a frame |
|---|---|---|---|---|
| small (0x3 + Radeon) | 54.2 -> 64.0 (+18%, p = 0.008) | 52.6 -> 60.9 (p = 0.008) | 48.0 -> 56.0 (p = 0.69) | 18.45 -> 15.61 (p = 0.008) |
| a (0xFF + NVIDIA) | 646 -> 630 (p = 0.22, the same path: no stencil export) | 506 -> 495 | 428 -> 420 | 0.78 -> 0.78 |

- **Small lane:** the view copies ("sample resolves") take 3.5 ms a frame, down from 6.2. Memory is unchanged.
- **Lane A:** the change is not exercised there, so its FPS difference is noise.

## Next

Same-format depth surfaces over one EDRAM range sharing one image, as views at row offsets, would remove the alias
copies entirely. That is the structural fix, the follow-up asked for.
