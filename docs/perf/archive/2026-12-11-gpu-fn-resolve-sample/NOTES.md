# Depth resolves stored into the textures that sample them (gpu-functions row #10, ResolveOnGpu)

## The problem

Texture copies out of GPU resolves cost ~2 ms a frame on the Radeon iGPU (city capture). A texture samples a resolve
in place only when it has one source of exactly its size. A diagnostic in `TextureCache::View` (printed by
`gfx_replay` without `--bench`) lists every copy by kind (`ceiling/diag2-radeon.txt`). Per 21-frame pass on city:

| kind | texture | sources | copies | Mtexels |
|---|---|---|---|---|
| banded depth | 1280x720 | 2 x 1280x480 | 42 | 38.7 |
| banded depth | 1280x720 | 3 x 1280x488 (overlapping) | 83 | 76.5 |
| stacked depth | 1024x1024 x2 | 2 x 1024x1024 | 42 | 88.1 |
| size, colour | 1280x484 | 1280x488 | 168 | 104.1 |
| size, depth/colour | 320x180, 640x242 | 320x184, 640x248/1280x720 | ~290 | 25 |
| below another | 128x128 | 128x256/512 | 61 | 1.0 |

Only 4 % of the banded texels come from an unchanged band, so copying only the changed bands would save almost
nothing (step 1 was skipped).

## Ceiling

A temporary toggle skipped every multi-source copy (`ceiling/`, 2 runs each, `--bench --repeat 3`):
- Radeon: texture copies 41.5 -> 22.0 ms a pass (-0.93 ms a frame), GPU -3.2 %.
- NVIDIA: 2.46 -> 1.44 ms a pass, GPU -2.2 %.

## The change

Vulkan image views can't crop, offset or stitch, and images of different extents can't alias memory. So the depth
resolve's compute pass stores each texel a second time, straight into the texture's image at the band's row and
layer, clipped to the texture (`BuildDepthCopyShader(true)`). The texture then needs no copy:
- `TextureCache::View` learns each source's place in the texture from the copy it makes (the first sampling copies).
- `FusedDepthTargets` hands the resolve up to 4 textures, so a source sampled by two textures stores into both.
- `FusedDepthWritten` records in the texture what it now holds.

`View` skips the copy only when every source is held:
- at the generation of its last write (`GpuSource::written`; a trim that only shortens a source keeps it);
- at the place this sampling computes;
- with no other source stored over them since (a per-texture write sequence; city samples one 1280x720 texture
  in two arrangements of bands each frame).

Anything else copies as before:
- first sampling, a texture read from memory (CPU write), a source at two places;
- partial cover (unless the rest was held), a source image recreated, scaled resolves, colour;
- `ANY360_NO_FUSED_DEPTH=1`.

The resolve record keeps its own image, so write-backs, trims and other readers don't change.

## Results

Identical images (`identity/summary.txt`): every presented frame (`--swaps`) of 13 captures is a byte-identical PNG
between the copy and fused variants. The captures cover Crackdown city and interior, CoD Black Ops x4,
Split/Second x3, TDU x2 and Simpsons x2. Copies skipped per pass: city 79, interior 275, Split/Second 9 and 7;
none in CoD, TDU or Simpsons (they have none of these shapes).

Bench (`bench/`, city, `--bench --repeat 3`, 3 runs a variant; ms per 21-frame pass):

| GPU | variant | texture copies | depth resolves | GPU total |
|---|---|---|---|---|
| Radeon (lane B) | copy | 43.8 | 31.0 | 977 |
| Radeon (lane B) | fused | 22.9 | 40.4 | 960 |
| NVIDIA (lane A) | copy | 2.68 | 2.86 | 54.4 |
| NVIDIA (lane A) | fused | 1.56 | 3.24 | 53.9 |

On the Radeon, copies plus depth resolves fall 74.8 -> 63.3 ms a pass (-0.55 ms a frame), GPU -1.7 %. The copies
saved 20.9 ms, but the second store adds 9.4 ms to the depth resolves.

Follow-up: where the resolve record's own image has no reader before the next resolve (no write-back pending, no
trim, no other view), store only into the texture and copy back on demand. That needs a count of how often the
record's image is read on city and interior first.

Validation (`validation/`): VUID-vkCmdBeginQuery-None-00807 shows 14-16 times in both the copy and fused variants.
It is on main (draw-timing queries) and does not come from this change. Nothing else.

Tests: `gfx_render_tests`, "depth texture over two bands resolved again":
- the bands resolved again (swapped), then the lower band only: both copies skipped, pixels right;
- a CPU write over a band: the next sampling copies, then the one after skips again.

## Left

The single-source "size" copies (colour 1280x484 from 1280x488 is the biggest: 104 Mtexels a pass) go through the
colour resolve passes owned by gfx-hdr-resolves. They need a plan with that session, or a limit proof.
