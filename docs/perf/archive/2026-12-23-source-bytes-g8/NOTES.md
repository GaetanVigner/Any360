# 2026-12-23: G8, a GPU resolve's extent counts its format's bytes a texel

## The bug (0.1.1129 to 0.1.1140)

0.1.1129 moved k_8 and k_1_5_5_5 resolves to the GPU (images R8_UNORM and R16_UINT). The texture cache computed how
much guest memory a GPU source covers in five places, each with its own list of formats; none knew R8 (counted 4 bytes
a texel, not 1) and one of five knew R16_UINT (2). A k_8 resolve then covered four times its memory and dropped the
sources after it as "covered by a newer resolve".

Fable II resolves a k_8 1120x720 surface to 12B18000 every frame, whose memory ends at 12BE2000, where its 1024x1024
shadow map starts. The map's GPU copy was dropped each frame, then read from guest memory and converted on the CPU:
3.75 ms a frame in its profile. The port reported it.

## The change

- `ResolveTexelBytes(VkFormat)` in `textures.h` is the one list; the renderer uses it too (`ResolveElementBytes` gone).
- `SourceEnd` gives every extent: whole 32-row tiles, rounded up to 4 KB, the span within which the tiled layout
  interleaves the tiles of texels under 4 bytes.
- The trim of an older source counted R16G16B16A16 UNORM and SNORM at 4 bytes: 8 now.
- `Float20e4ToFloat` and `Float7e3ToFloat` build the bits instead of calling `ldexp` twice: a depth map that does come
  from memory converts 2.7x faster.

## Results

Fable II's Bowerstone capture (14 swaps), `gfx_replay`, RTX 5070 Ti. "Before the bug" is b5b16c15, built before k_8
resolves reached the GPU.

| | before the bug | 0.1.1129 code (1b3d8374) | G8 |
|---|---:|---:|---:|
| shadow map 12BE2000 uploaded | not in the list | 15 times | not in the list |
| k_8 12B18000 uploaded | 15 times | not in the list | not in the list |
| texture loading, whole replay | 10.3 ms (1 run) | 64.3, 66.2, 97.6 ms (3 runs) | 7.7, 7.7, 8.4 ms (3 runs) |
| swaps identical to "before the bug" | - | 1 of 14 | 14 of 14 |

So the bug also changed the image: up to 5,557 pixels a swap, up to 62 levels, too bright on a shutter and on the
hero. Each version replays identically twice on this GPU. On the Radeon texture loading goes from 64.2 and 67.4 ms to 3.9 ms
over the replay (two runs each; the runs of one version agree on 10 of 14 swaps for the 0.1.1129 code and 8 of 14 for
G8, so images are not compared there).

`gfx_texture_load_tests --bench`, 1024x1024 depths to floats: ldexp 3.086 ms, bits 1.131 ms, 0 allocations.

## Tests

- `gfx_render_tests`, "Extent": for k_8, k_1_5_5_5, k_8_8_8_8 and k_16_16_16_16 (unsigned, signed), a depth source at
  the end of the other's memory stays, one over its last rows goes, set before or after it.
- `gfx_texture_load_tests`: all 2^24 depths and 2^10 components have the bits `ldexp` gave.
- Full suite on 0.1.1140: 126 of 126, 0 validation messages on the RTX 5070 Ti and the Radeon.

## Not measured

The frame rate in game. Two runs of one version differing on the Radeon is not explained here; the 0.1.1129 code does it
too.
