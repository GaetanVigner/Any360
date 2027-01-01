# A texture's memory is watched over its levels, not over what lies between them

State: the repro test fails before the change and passes after it on the RTX 5070 Ti, and Far Cry 3's first scene goes
from 7.7 to about 40 FPS there. The Radeon is not measured. Whether a texture is ever stale in a game is not checked:
`ANY360_TEXTURE_INDEX=check` compares the index with the walk, not a texture with its memory.

## The fault

`TextureCache::ViewMiss` armed the write watch over one span, from a texture's lowest address to its highest, and indexed
the same span. Far Cry 3 keeps base levels and mips in two pools: the six 512x512 textures read in the capture have their
mips 167 to 224 MB after their base level. Everything between was protected, and a write anywhere in it marked the
texture changed: hashed and armed again at its next use.

## What changed

- A texture has one span or two (`WatchedSpans`). Ranges at most 64 KB apart are one span, so a texture whose levels lie
  together arms as before, once. Past two spans the closest are joined.
- Each span is armed by its own call, and has its own index (`span_index_`, `span_index2_`). Eviction leaves both.
- A write over both spans visits the texture twice; marking it is idempotent and the version goes up once.

## Test

`gfx_texture_watch_tests`, with the index, the walk and the two compared: a write between the spans marks nothing; the
first and last byte of each span, after the watch was armed again, are read again; the bytes just outside are not;
eviction; mips adjacent to the base level arm once. Before: 21 failed checks (`test-before.txt`). After: passed
(`test-after.txt`).

## In the game

Far Cry 3's first scene, 2026-12-26, 2 + 2 launches in the order before, after, before, after. Both arms are Any360 0.1.1487
and the same port (FarCry3Rewrite e8f2cc4); the after arm adds cc468cf0. RTX 5070 Ti, 4 cores (0x0F00), scale 1, minimized,
`--vsync=false --any360_gpu_vblank_hz=1000`, one input script, no profiler. Means of each launch's last 14 frame reports,
about 70 s. PC freezes present. 0 frames presented (the window is minimized): the FPS are rendered frames.

| | Before 1 | Before 3 | After 2 | After 4 |
|---|---|---|---|---|
| FPS | 7.7 | 7.7 | 41.2 | 39.0 |
| 1% low FPS | 5.0 | 4.9 | 11.5 | 10.8 |
| Textures, ms a frame | 93.6 | 92.2 | 4.0 | 4.8 |
| Resolves, ms a frame | 20.2 | 19.3 | 11.7 | 13.0 |
| Watched writes a frame | 7,354 | 7,194 | 151 | 167 |
| Of them, spans | 2,104 | 2,032 | 148 | 164 |
| MB invalidated a frame | 7,296 | 6,597 | 14 | 18 |
| Draws a frame | 1,873 | 1,839 | 1,852 | 1,817 |

The picture has the same faults in both arms (trails, washed-out colours, a band of blocks at the bottom). The screenshots
are not of the same instant. The 1% low stays far under the mean: not explained.

The capture of the same scene replayed without a memory watch, before the change, takes 7.9 ms a frame on textures (30 frames).

## Bench

`gfx_texture_view_bench`, RTX, two runs an arm, alternated (`bench-*.txt`):

| | Before | After |
|---|---|---|
| View, watched, 16 textures | 9.56, 9.48 ns | 9.76, 10.00 ns |
| View, watched, 64 textures | 9.48, 9.60 ns | 9.76, 9.48 ns |
| Rewritten 256x256: hash | 5.5, 6.2 us | 5.3, 5.9 us |
| Rewritten 256x256: load | 12.2, 13.9 us | 12.4, 13.5 us |

The whole View of the rewritten texture (170, 360 us before; 150, 93 us after) is mostly the wait for the copy and too
noisy to compare. The bench has no texture with distant mips.
