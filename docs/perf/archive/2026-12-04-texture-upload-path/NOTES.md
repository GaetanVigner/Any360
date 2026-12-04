# 2026-12-04: the texture upload path split and trimmed

## Split

The bench's draws line now breaks the renderer's texture time down:

- **hash:** the content hash of guest memory;
- **load:** TextureCache::LoadLevel, the untiling and swap into the upload buffer;
- **staging:** the copy of the upload buffer into staging memory, a new RendererStats::ns_texture_staging;
- **the rest:** the lookups and the bookkeeping.

At 1440p, 2 runs a scene (prof-*/), ms a frame:

| scene, profile | textures | hash | load | staging copy | rest |
|---|---:|---:|---:|---:|---:|
| city, lane A 0xFF | 0.137 | 0.030 | 0.068 | 0.009 | about 0.030 |
| city, small 0x3 | 0.156-0.175 | 0.018-0.020 | 0.088-0.109 | 0.009 | about 0.04 |

The load dominates. It made up to four passes over a texture's bytes:
- a zero fill (`blocks.assign(n, 0)`);
- the untiling and swap;
- the copy of the level into the upload buffer (`blocks.insert`);
- the copy into staging.

## Change

- **No zero fill.** LoadLevel no longer zero-fills its output. Every block is written by the untiling paths, and the
  ones past the end of guest memory are zeroed where they are read.
- **No copy into the upload buffer.** A one-level upload, the usual case, is loaded straight into the upload buffer.

## Not changed, and why

- **The hash.** At 0.018-0.030 ms a frame it is already fast: four 64-bit lanes, under 0.03 ms a MB. Skipping it when
  the write watch reports a write would lose the content check, which spares the uploads of rewrites with the same
  bytes. A faster hash such as xxh3 would save at most 0.01-0.02 ms a frame.
- **Untiling straight into mapped staging memory.** It would drop the 0.009 ms copy, but it needs the staging buffer
  sized before the load, for every format, including those whose texels grow.

## Tests (gfx_render_tests)

- A load into a reused buffer holding another texture's bytes, larger or smaller, gives what a load into a fresh one
  gives: 12 of 12 sizes, tiled and linear.
- A texture running past the end of guest memory reads zeros there, not the buffer's old bytes.
- The existing 48 texture loads are right.

## A/B (5 v 5, 1440p, uncapped; ab-*/)

| scene, profile | load before -> after | textures | FPS | 1% low |
|---|---|---|---|---|
| city, lane A | 0.070 -> 0.060 ms | 0.142 -> 0.131 | 773.7 -> 751.0 (z 0.73) | 493.2 -> 504.2 |
| stream, lane A | 0.091 -> 0.076 ms | 0.179 -> 0.160 | 750.7 -> 766.7 (z 0.31) | 515.9 -> 514.4 |
| city, small | 0.117 -> 0.100 ms | 0.194 -> 0.185 | 166.8 -> 166.8 | 130.8 -> 130.6 |
| stream, small | 0.142 -> 0.122 ms | 0.237 -> 0.218 | 169.1 -> 168.7 | 132.4 -> 132.2 |

The load time is 11-17% lower everywhere, and the texture time 5-10% lower. No frame rate or low difference is proven:
the small lane is GPU-bound at 1440p, and lane A's 0.01-0.02 ms a frame is within its noise.

The suite is green.
