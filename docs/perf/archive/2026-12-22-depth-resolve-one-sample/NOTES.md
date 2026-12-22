# One-sample depth resolve of a 2x surface: where its time goes (2026-12-22)

Task R1 of the fn-handler (handed over by gpu-opt-edram, `handover-gpu-opt-resolves`): bring Mirror's Edge's
one-sample depth resolve (D24FS8 2x surface, sample 0, to k_8_8_8_8, 1280x512 and 1280x208 predicated tiles) to its
floor. The handover measured it at 0.73 ms each on the Radeon at scale 1 against a ~0.09 ms bandwidth floor (8x).

Result: the resolve itself is at its floor. The rest of the 0.73 ms was never the resolve: it was the depth clear the
same resolve asks for (RB_COPY_CONTROL clear_depth), and mostly the EDRAM alias sync that clear runs first. That
time was booked to the depth resolve because no time stamp separated them. No behaviour changes in this step; it
adds a per-resolve-path GPU timer and a unit test of the path, and hands the real cost on with numbers.

## What `ResolveDepthOnGpu` does for one sample of a 2x surface

- Mirror's Edge draws its 2x scene as views (`use_views`, a 2-layer image, a layer a sample), so `from_views` is
  true: the dispatch reads sample 0's layer directly (`views_depth[0]`, `views_stencil[0]`), at the host's
  resolution, no `ResolveSamples`, no copy into the rows, no per-row regions. One compute dispatch of 8x8 groups:
  depth to the R32F resolve image, the same texels into the texture that samples them (fused, scale 1 only) and the
  stencil into the R8UI image. 1280x512 joins the 1280x208 tile's image (`keep`).
- The source transition is the whole 2-layer views image to SHADER_READ_ONLY (depth and stencil). It costs nothing
  measurable here (0.7 us); DEPTH_STENCIL_READ_ONLY_OPTIMAL instead was tried and changed nothing (probe, not kept).
- Then `Copy()` clears the depth target over the tile (as views: both layers, then the rows image too), and before
  the clear runs `SyncAliases(depth_target, skip = the cleared rows)`. That sync converts the 8_8_8_8 colour surface
  at EDRAM base 720 (Mirror's Edge's 1280x720 1x LDR target) into the depth surface's rows below the tile
  (`SyncColourIntoDepth` -> `CopyColourWords`: tile rows 64-128 after the 512-row tile, 64-90 after the 208-row
  one). The rows it converts leave the depth's 2x layers stale, so the clear's `UseViews` loads them again.

## Per-path GPU time (Radeon, scale 1, ms a frame = ms a resolve: one of each a frame)

`gfx_replay --bench --repeat 3 --resolve-times`, Mirror's Edge `elev_s1_multi.cap`, passes 1-2 of 5 runs (10
passes), lane B (raw: `raw/ab_final_summary.txt`).

| 1280x512 resolve (sample 0) | ms | 1280x208 resolve | ms |
|---|---:|---|---:|
| dispatch (depth + stencil, fused store) | 0.340 | dispatch | 0.129 |
| depth clear (layers) + clear of the rows | 0.051 + 0.061 | same | 0.020 + 0.026 |
| clear's alias sync: colour words into depth rows 64-128 (copy out / compute / into depth) | 0.386 + 0.465 + 0.518 = 1.369 | rows 64-90 | 0.167 + 0.182 + 0.214 = 0.563 |
| clear's layers reloaded (`UseViews` after the conversion) | 0.468 | | 0.198 |
| total | 2.29 | | 0.94 |

The handover's table split the same work differently: its "depth fmt 1 -> 6, one sample, 1280x512, 0.73 ms each,
2 a frame" was one resolve a frame (36 in 36 frames), and its interval ran from the resolve's first time stamp to
the clear's, so it held the dispatch, the alias sync and the layer reload; the clear itself went to kind
"resolves". On main without the timer, kind "depth resolves" is 2.4 ms a frame on this capture; 0.47 of it is the
two dispatches.

Also each frame, outside the resolves: draws convert colour words into depth rows 45-90 and 47-90 (0.78 ms a
frame: 0.238 + 0.230 + 0.315, 0.059 + 0.053 + 0.065), rows the colour target wrote again after the clears' syncs.

Scale 2 (same runs, lane B): 1280x512 dispatch 0.97 ms (not fused at scale 2), clear's conversion 1.30 + 1.73 +
1.99 = 5.03 ms, layers reload 1.79 ms; 1280x208 dispatch 0.39 ms, conversion 0.55 + 0.64 + 0.79 = 1.98 ms, reload
0.77 ms.

NVIDIA RTX 5070 Ti (lane A, same runs and switches, ms a resolve):

| part | 1280x512 s1 | 1280x208 s1 | 1280x512 s2 | 1280x208 s2 |
|---|---:|---:|---:|---:|
| dispatch | 0.015 | 0.006 | 0.034 | 0.012 |
| clear's conversion (colour out + compute + into depth) | 0.050 + 0.027 + 0.105 | 0.018 + 0.008 + 0.054 | 0.158 + 0.067 + 0.336 | 0.066 + 0.032 + 0.156 |
| clear's layers reloaded | 0.419 | 0.345 | 1.680 | 1.360 |

On NVIDIA the layer reload dominates (it loads by copy: no stencil export on NVIDIA's Windows driver, see
2026-12-22-edram-draws), on the Radeon the conversion does. Whole frame unchanged by the timer: NVIDIA scale 1
median 3.311 ms both variants, scale 2 9.915 / 9.976; Radeon 38.05 / 37.35 and 127.8 / 121.7 (lane B pass
totals move between locks by more than that; the two binaries do the same work).

## Limit proof of what stays in the resolve

Bytes the 1280x512 dispatch must move at scale 1: 655,360 pixels x (4 depth + 1 stencil read, 4 R32F + 4 fused
R32F + 1 R8 written) = 14 B = 9.17 MB. The same kernel at other sizes on the same runs moves the same bytes a
nanosecond: 1280x208 (fused, 14 B) 3.73 MB in 0.129 ms = 28.9 GB/s; 864x864 (unfused, 10 B) 7.46 MB in 0.251 ms
= 29.8 GB/s; 512x512 (10 B) 2.62 MB in 0.088 ms = 29.7 GB/s; 1280x512 9.17 MB in 0.340 ms = 27.0 GB/s. A plain
transfer copy timed the same way in the same runs (`CopyColourWords`' image-to-buffer copy of the 720 rows of rows
45-90: 1280 x 720 x 4 B read and written, 7.37 MB) takes 0.238 ms: 31.0 GB/s. This Radeon is the Ryzen 7 7800X3D's
2-CU RDNA2 iGPU on DDR5-5600; ~30 GB/s is what it reaches.

Floor of the 1280x512 dispatch: 9.17 MB / 31.0 GB/s = 0.296 ms; measured 0.340 ms (1.15x, 87% of the copy rate).
1280x208: 3.73 MB / 31.0 = 0.120 ms against 0.129 (1.07x). The resolve is at its limit on this GPU. The handover's
0.09 ms assumed 60 GB/s, which this iGPU does not reach in any copy measured here.

NVIDIA: 9.17 MB in 0.015 ms = 611 GB/s at scale 1 (0.012 ms on the A side of the same runs: 764 GB/s), against
the RTX 5070 Ti's 896 GB/s peak: 1.2-1.5x a floor of 0.010 ms.

Radeon scale 2: 2560x1024 host pixels (depth read, R32F written, 8 B) + the stencil at the guest's resolution (655,360 x
2 B) = 22.3 MB in 0.97 ms = 23 GB/s: 1.3x its floor at 31 GB/s.

## What is left (handed on, with numbers)

1. `CopyColourWords` makes three passes over the rows (copy the colour words out, a compute conversion, a draw into
   depth with stencil export): 1.37 + 0.56 ms a frame at the resolves' clears and 0.78 ms at the draws, Radeon
   scale 1 (5.0 + 2.0 + ~2.6 at scale 2). One fragment pass that fetches the colour image's words (its integer
   view), converts them as `depth_word_shader` modes 4-7 do and writes `gl_FragDepth` and the stencil, would cut
   the bytes about 3x. It needs its own bit-exact test (every word, D24S8 and D24FS8, both tile halves).
2. After each conversion the depth's 2x layers are loaded again (`UseViews`, 0.47 + 0.20 ms a frame at scale 1,
   1.79 + 0.77 at scale 2). Converting into the layers as well as the rows would leave nothing stale.
3. Tried and not kept: making the clear's alias sync stop at the cleared rows (`need_bottom` = the clear's bottom,
   the lazy form the resolve's own sync uses). Digests identical (Mirror's Edge, scales 1 and 2, Radeon), but no GPU
   time saved (5 runs a variant, Radeon scale 1: median 33.72 ms with, 33.82 without): the D24S8 surface at EDRAM
   base 1024 then converts the same colour rows itself (1.0-1.2 ms a frame) instead of taking them from base 0's
   rows by an alias copy. The conversion is needed; its cost is what to cut (item 1).

## The timer (kept)

`gfx_replay --resolve-times` (with or without `--bench`; `VulkanRenderer::SetResolveTiming`): each resolve's GPU
time by path, the same path string `Copy()` already builds for diagnostics, split into parts after " |": the
depth resolve's `source (...)` (its layer, scale, fused targets, stencil, joined, source layout), `dest layout`,
`dispatch`, `after`, then `after return`, `clear: alias sync`, `clear: layers`, `clear`, `clear rows`,
`after clear`; and every `CopyColourWords` (in a resolve's clear or a draw's sync) as `colour words into depth
<base>/<format> rows <a>-<b>` with `colour out`, `compute`, `into depth`. Each part runs from its time stamp to
the next one of any kind. Per pass (ms a frame) in the bench lines, and in total with the count and us each at
the end. Off, it costs one 16-bit store a time stamp; on, it only adds time stamps where the command buffer is
already open (no pass is ended, no batch opened for it), and colour-word conversions count as kind "other" in the
by-kind line.

## Checks

- Digests (`gfx_replay --digest`, per swap): this step's binary against the same tree before the timer's parts
  were final (same behaviour), Mirror's Edge, Crackdown city and interior, Split/Second race and car select, Far
  Cry 3 (0.1.1025), scales 1 and 2: Radeon all identical (car 41+41, city 21+21, FC3 7+7, interior 70+70, ME
  12+12, race 5+5); NVIDIA all identical (the same counts).
- `gfx_render_tests`: a 2x D24FS8 surface drawn as views, a sloped plane at stencil 5A, sample 0 and sample 1 each
  resolved as k_8_8_8_8 in two bands into one destination; every word equals the 1x pass's (float24 depth and
  stencil), scales 1 and 2, nothing copied back into the rows; with resolve timing on, the four band resolves are
  counted under their path and their dispatches timed (Radeon: 9.9 us at scale 1, 19.6 at scale 2).

## Deck A/B request (for the Deck handler; nothing run on the Deck)

No behaviour change to A/B. What is useful: the same split on the Deck (RADV, 15 W), to size item 1 there.
Build: Any360 at this step's version, `gfx_replay` (Release/RelWithDebInfo as usual). Run, uncapped, 5 times:
`gfx_replay F:/Mirrorsedge/captures/elev_s1_multi.cap --scale 1 --bench --repeat 3 --resolve-times` (the capture
copied to the Deck). Expect on the Deck (its route2 measure: resolves 5.0 ms a frame of ~14.5): the 1280x512
dispatch near 9.2 MB / the Deck's copy rate (~0.1 ms at ~90 GB/s), and the clear's `colour words into depth 0/1
rows 64-128` plus `clear: layers` the larger share, as here (roughly 0.6-0.8 ms together if the Deck scales like
the Radeon by bandwidth). Report the `pass 1`/`pass 2` "resolve GPU" lines.
