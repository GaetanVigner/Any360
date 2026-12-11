# Draw (row #1): the floor under a draw, and where the time above it goes

Radeon on lane B (small profile: logical 12 and 14), NVIDIA on lane A (logical 8-11).

## The floor

`gfx_draw_bench` has a floor phase. Each draw is a full-target quad, 2000 draws a frame, 29 timed frames after one
warm-up frame. For each draw it records only what an unchanged draw cannot avoid:

- the changed constant bytes written into a mapped ring: 16 for the flat variant's colour, 24 for the textured
  variant's fetch constant;
- the constants' set, bound again with its five new dynamic offsets (plus the pixel stage's texture set for the
  textured variant);
- the index buffer;
- `vkCmdDrawIndexed`.

All of it is recorded inside one dynamic-rendering pass per frame. The pipeline is real and minimal, with the
renderer's set shapes (shared memory, five dynamic constant buffers, one texture set a stage). The frame is
submitted and read back, and every pixel must be white.

| Variant | Radeon (lane B, 0x5000) | NVIDIA (lane A, 0x0F00) |
|---|---|---|
| flat | 53 ns a draw | 49 ns a draw |
| textured | 57 ns a draw | 50 ns a draw |

These are the driver's per-call costs: a descriptor-set bind with dynamic offsets, an index-buffer bind and an
indexed draw. The renderer cannot go below them without recording fewer commands. That means one draw call for
several guest draws, which the guest's own draw boundaries and state changes rule out in general.

## Draw against the floor

The same bench, with timers off, measures the command processor plus Draw (median of 5 alternating runs, Radeon):

| Variant | main | floor | ratio |
|---|---|---|---|
| flat | 447 ns | 53 ns | 8.4x |
| textured | 796 ns | 57 ns | 14x |

The timed sections, with timers on (each timer read costs about 7 ns):

- setup: 38-131 ns. Shader memo, texture and sampler memo checks, the pipeline layout memo.
- targets: 29-54 ns. Surface memo key, alias checks, scissor, pipeline key and lookup.
- constants: 107-178 ns. System constants built and compared (about 19 ns), floats packed and compared (about
  16 ns), fetch (about 2 ns since the slot narrowing), index setup and `LandMemExports` (about 6 ns), job fields.
- record: 246-320 ns. Texture sets (about 40 ns), descriptor sets (about 36 ns), segment bookkeeping (about
  18 ns), and the inline `RecordJob` (about 107 ns, row #2).

## Skipping whole unchanged draws: dropped

A draw whose context registers (0x2000-0x3FFF), fetch constants, shaders and draw fields all equal the last draw's
could skip setup, targets and constants. Its rate on replays: CoD 26.5%, The Simpsons 4.1%, TDU 21.8%,
Split/Second 44.8%. The register blocks the command processor marks as written are not a cheap test for it
(written is not changed, 8-register granularity, a full reset marks everything, the synchronous path has none), and
a full compare costs about what the per-section memos already cost. The per-section memos below stay.

## Section by section: hit cost, miss cost, miss rate, floor

Hit and miss costs from a probe build timing each section on the hit and miss paths (Radeon, replays of CoD,
The Simpsons, TDU, Split/Second and the Crackdown city; about 7 ns of each figure is the timer). Miss rates are
the range over those captures; the expected cost is hit × (1 − miss rate) + miss × miss rate, best and worst capture.

| Section | Hit | Miss | Miss rate | Expected a draw | Floor of its work |
|---|---|---|---|---|---|
| shaders | 15-27 ns | cache lookup; translation once per shader | 9-34% | 15-27 ns plus the misses' lookups | two program addresses read and compared |
| texture views (per fetch) | 9-13 ns | `View()` in the texture cache | 5-77% | see below | the fetch constant read and compared |
| samplers (per fetch) | 9-15 ns | 67-272 ns (creation is cached; this is the lookup and parse) | 6-53% | 13-151 ns | as above |
| targets, scissor, pipeline | 35-57 ns | pipeline key and lookup (row #11) | 11-32% (Split/Second 89%) | 35-57 ns plus the misses' lookups | the surface and scissor registers compared |
| system constants | 14-17 ns | 41-136 ns | 3-43% | 15-68 ns | the bytes that changed, written |
| VS floats | 9-24 ns | 17-80 ns | 36-68% | 12-62 ns | the used registers gathered and written |
| PS floats | 8.5-10 ns | 21-45 ns | 7-59% | 9-31 ns | as above |
| bool/loop | about 10 ns | | under 5% | 10 ns | |
| fetch constants | 8-12 ns | 15-29 ns | 21-86% | 10-27 ns | the used slots (24 B each) written |

Changes in this step:

- **Fetch constants:** only the slots the shaders use (vertex fetches and texture bindings) are compared and
  written. A miss writes 24 B a used slot instead of 768 B.
- **Samplers:** without texture patches, the sampler reads the base and mip addresses only as present or absent
  (the mip levels), so the memo key keeps only that. Textures that differ only in where they live share a sampler.
  Hit rate: CoD 40→47%, The Simpsons 75→87%, TDU 91→94%, Split/Second 51→55%, city 70→81%.
- **Texture set layouts:** a flat table for up to 16 views and 16 samplers a stage, before the tree.

Tried and dropped: a renderer-side map of every sampler by its memo key, so that a slot miss on a sampler seen
before would skip `Sampler()`. Its misses measured 67→51 ns (city) and 94→80 ns (CoD), but 201→283 ns (The Simpsons)
and 272→320 ns (TDU), where the misses are mostly first creations. The hits moved 3-4 ns between runs, so all of this
is within noise, and the map would duplicate the texture cache's own.

The float constants are at their floor: a miss gathers the used registers, compares them with the host copy of
the last block (the ring is write-combined memory, not read back) and writes them once. The fetch put is the same
after the narrowing.

Not in Draw's hands: texture-view misses cost what the texture cache's `View()` costs (uploads and conversions
on first use); in-game the texture sets are built by the recording threads (`RecordJob`, row #2), so the inline
set path (350-740 ns a miss) is only the one-processor fallback.

## Checks

- Same image: replays of CoD, The Simpsons, TDU and Split/Second give the same swap images, frame for frame,
  on main and with these changes. The Crackdown city replay is not deterministic on main itself (main against main:
  0 of 21 frames identical), so it shows nothing either way; the in-game check covers Crackdown.
- `gfx_draw_bench`: flat, textured, a same-texture variant, a mixed textured/flat/textured check (every pixel must
  show the right texture) and the floor phase, all pixel-exact on NVIDIA and Radeon. The flat colour's blue is
  128/255: at 0.5 (127.5) NVIDIA and Radeon round to different bytes, which both main and this step showed.
- Validation layer on both GPUs: no errors; the one warning (WARNING-vkGetDeviceProcAddr-device) comes from the
  device function loader, not from Draw.
- NVIDIA, timers off (one run): flat 437 ns, textured 565 ns a draw in the command processor and Draw.

## Next

- **Shader and target hits.** At 15-27 ns and 35-57 ns they are well above the cost of comparing a few
  registers: the next work is to make those compares direct.
- **Proof.** Each remaining nanosecond above the floor gets a line in this note: what it buys (an image the guest
  asked for) and why it cannot be cheaper.
