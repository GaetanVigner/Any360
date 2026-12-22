# EDRAM copies and clears by draw (2026-12-22)

Step of the GPU optimization pass (gpu-opt-edram): the GPU time of EDRAM, MSAA and resolve copies, Radeon (Steam Deck
class) first. Four changes, each with its switch for A/B and the ctests' reference run.

## 1. 2x rows <-> layers copies by one draw

- `CopyViews` (rows image <-> the 2-layer views image of a 2x MSAA surface) copied in three passes: image to buffer,
  a compute reorder, buffer to image. It now copies in one full-screen draw when it can (`ViewsCopyDraw`):
  - depth: a fragment shader fetches depth and stencil and writes `gl_FragDepth` and `FragStencilRefEXT`
    (VK_EXT_shader_stencil_export). Writing depth through the depth unit keeps AMD's HiZ/HTILE coherent, which a
    transfer write into a depth image does not guarantee to be cheap.
  - colour: R8G8B8A8_UNORM and A2B10G10R10_UNORM_PACK32 only. A unorm value goes through a float fetch and a float
    write unchanged; float and snorm formats may not (NaN payloads, -0, snorm -1 duplicates), so they keep the copy.
  - loads (rows to layers) draw with multiview (viewMask 0b11, 0b01 when the title's 2x is drawn as one sample);
    copies back draw into the rows image, one pixel row being 2 x scale host rows.
  - The copy path stays for everything else (NVIDIA Windows has no stencil export: depth keeps the copy there).
    `ANY360_VIEWS_LOAD_COPY=1` forces the copy path.
- Depth loads are no longer widened to the whole image. The whole load existed because partial loads left stale
  tiles on AMD (2026-12-10-radeon-2x-depth-load); a depth write by draw does not. The copy fallback still loads
  whole, and it now first copies back what the layers hold newer: before, a whole load over a surface whose layers
  had newer rows than its rows image overwrote them with older rows (the ctest's band case: the lower half read 0
  instead of 0.5). That was a correctness bug of the old path.

## 2. Depth clears above 1.0 kept with VK_EXT_depth_range_unrestricted

Xenos keeps EDRAM depth as raw bits: a D24FS8 clear of 1.999999 lets geometry at z = 1.0 pass LESS. Clamping the
clear to [0, 1] (VUID-VkClearDepthStencilValue-depth-00022) changes which draws pass, so it was rejected: with the
extension the value is kept (measured on the Radeon: a depth above 1 written by a draw is not clamped with the
extension on), without it the value is clamped (`ClearDepth`). The ctests cover a colour clear of 0x7FFFFF.. over
D24FS8 and a resolve clearing float24 depth above 1.0; the band test's above-one variant checks 0xFFFFFF kept
through the draw loads at scales 1 and 2.

## 3. Colour clears over other surfaces drawn

`ClearColourOverDepth` cleared a surface over another surface's EDRAM with `vkCmdClearAttachments` and one rectangle
per tile run. On the AMD Windows driver that call costs 6-13 ms with many rectangles (Far Cry 3, Radeon, scale 2:
378 depth calls at 13.3 ms with ~47 rectangles, 434 colour calls at 5.9 ms with ~59; 76% of the frame's timed GPU
work). It now binds a clear pipeline (a fragment shader writing the push constant colour, or nothing for depth, whose
value is the viewport's depth range [v, v]) and draws one triangle per rectangle under its scissor (`ClearRects`).
Below 8 rectangles `vkCmdClearAttachments` is cheaper (Crackdown city and the race clear ~4 a call): the threshold is
8 (measured: 1, 8, 32 below). `ANY360_CLEAR_ATTACHMENTS=1` forces the attachments.

## 4. Depth between single-sample surfaces over one EDRAM by draw

`SyncAliases` took newer depth rows from another single-sample surface with `vkCmdCopyImage` (Far Cry 3, Radeon:
4.7 ms a call). `RowsCopyDraw` copies them with the same depth/stencil export shader, without multiview, into the
rows wanted (scissor), from the source's lazily made 2D depth and stencil views. Falls back to the copy without
stencil export or a sampled source. `ANY360_ROWS_COPY_IMAGE=1` forces the copy. Ctest: 640x352 D24S8 surfaces at two
bases, draw and copy give the same 122,880 words.

## Measurement fixes in the same change

- `gfx_replay --bench` divided by `stats.frames`, which is 0 in a replay without reference frames: its "ms a frame"
  was per pass (5 frames in the race). It now divides by the frames presented in the pass.
- The Radeon "copying" line read ~48 million ms: the upload timestamps read 0 on the AMD Windows driver whatever the
  order. An upload's time now counts only when both stamps are set, in order, and before the batch's start; the line
  says how many copies were timed ("N of M copies timed").

## Results

Frames of the final branch against main 7cbdb7ca (`--digest`, scales 1 and 2): race 5/5, city 21/21, Far Cry 3 8/8
identical on the Radeon and on the NVIDIA.

Replays: Split/Second race (`ss_race`, 5 frames), Crackdown city (21 frames), Far Cry 3 in-game (8 frames). `gfx_replay
--bench --repeat 3 --scale 2`, passes 1 and 2 of each run kept, 6 alternating runs a variant (12 measures). Frames:
`--digest` at scales 1 and 2, every frame identical between the variants of each row below. The replays have no
frame pacing: there is no 1%/10% low, CPU% or MB to report beyond the per-pass spread (max) given here. Raw outputs in
`raw/`.

### 1. Views copies (base 7cbdb7ca against the branch, both GPUs)

Radeon (lane B), GPU ms a pass (5 / 21 / 8 frames), median of 12:

| Replay | GPU base | GPU new | 2x layer copies base | new | wall a pass base | new |
|---|---:|---:|---:|---:|---:|---:|
| race | 1666.4 | 1150.3 | 623.8 | 87.7 (7.1x) | 1968.8 | 1393.9 |
| city | 5780.4 | 4320.4 | 1987.5 | 344.6 (5.8x) | 5947.4 | 4493.0 |
| fc3 | 5575 | 5575 | 0 | 0 | | |

NVIDIA (lane A, depth keeps the copy: no stencil export), GPU ms a pass: race 72.0 -> 69.7 (layer copies 21.3 ->
18.4), city 188.2 -> 167.6 (78.3 -> 57.6), fc3 89.0 -> 88.6. Wall a pass: race 156.6 -> 156.3, city 349.8 -> 324.0,
fc3 513.7 -> 517.3 (max 536.9 -> 546.7, noise).

### 3. Clears by draw (Radeon, GPU ms a frame)

Attachments (`ANY360_CLEAR_ATTACHMENTS=1`) against draws from 1 rectangle (ab_clear8_radeon):

| Replay | attachments avg / med / max | draws (1+) avg / med / max | resolves kind |
|---|---:|---:|---:|
| fc3 | 693.5 / 690.0 / 703.0 | 204.6 / 203.8 / 209.3 | 517.8 -> 29.7 (17.4x) |
| city | 196.1 / 196.1 / 196.6 | 201.6 / 201.7 / 202.2 | 16.4 -> 21.6 |
| race | 217.7 / 217.8 / 218.6 | 222.8 / 222.4 / 225.0 | 40.1 -> 44.6 |

Threshold (ab_min8_radeon, ab_min32_radeon), draws from N rectangles against from 1:

| Replay | from 1 | from 8 | from 32 |
|---|---:|---:|---:|
| fc3 | 203.8 | 202.7 | 208.8 |
| city | 202.9 | 197.5 | 195.6 |
| race | 223.4 | 218.4 | 217.1 |

From 8: Far Cry 3 keeps its 3.4x frame, Crackdown city and the race are back at the attachments' time.

NVIDIA (lane A, ab_clear10_nvidia, from 8 against attachments): city 7.95 / 7.95 / 7.99 against 7.95 / 7.95 / 7.96 ms
a frame, race 13.74 / 13.75 / 13.80 against 13.76 / 13.78 / 13.82: no change (its vkCmdClearAttachments is cheap).

### 4. Single-sample depth rows by draw (Radeon, ab_rows9_radeon, GPU ms a frame)

| Replay | copy (`ANY360_ROWS_COPY_IMAGE=1`) avg / max | draw avg / max | kind |
|---|---:|---:|---|
| fc3 | 212.1 / 212.6 | 204.3 / 204.8 | other 43.7 -> 38.6, write-backs 17.5 -> 14.7 |
| city | 209.9 / 210.4 | 200.8 / 201.4 | 2x layer copies 16.4 -> 11.9, depth resolves 11.8 -> 9.4 |
| race | 235.3 / 235.6 | 222.3 / 222.7 | 2x layer copies 17.5 -> 12.2, other 42.1 -> 34.3 |

## Against 100x or the limit

- Far Cry 3's clears over other surfaces (the "resolves" kind): 517.8 -> 29.7 ms a frame, 17.4x; the frame 3.4x.
- 2x layer copies, race: 623.8 -> 87.7 ms a pass (7.1x). Still above its floor: 336.5 Mpixels copied in 15 frames
  (22.4 Mpixels, ~200 MB read and written a frame) bound the copies at 2.5-3.5 ms a frame on the Radeon's 60-80
  GB/s, against 17.5 measured. Next lead: each copy moves the whole image to a read or attachment layout, which on
  AMD decompresses the whole depth image's HTILE; copying only the rows needed does not avoid that.
- SyncAliases single-sample depth: 7.9-13 ms a frame less; not yet timed alone a call.

## Found on the way

- Far Cry 3, Radeon: `ANY360_DEPTH_COPY_IMAGE=1` (every depth copy by image instead of draw) changes 7 of 8 frame
  digests (city and race identical). The new single-sample draw alone is identical; the difference is in an existing
  path. The first differing resolve (35, a k_32_FLOAT colour drawn against a D24FS8 depth cleared to 0xFFFFFF) points
  at AliasLayers' and DepthWordsDraw's draws clamping depth above 1.0: the GPU handler fixes them once this lands.
- The test of a colour clear above 1.0 over D24FS8 expected 1.0 on the NVIDIA (a D24S8 host); it reads the word
  to the bit there too (0xFFFFFF33): the check now expects the exact word whenever the extension is on.
- The scale-1 column 0 sample 0 of the band test reads depth 0 on both renderer paths: sent to the GPU handler
  against the reference's sample positions.
