# Texture fetches specialized per fetch constant; structured jumps on RADV

Why: every guest texture fetch read its sign (unsigned, signed, biased, gamma), its dimension (2D, 3D), its
resolution scale and the whole-target and point-snap state from the fetch constant or the system constants at run
time. So each fetch was an unsigned and a signed sample in exclusive branches, with per-component sign switches, a
resolution-scale revert, and a point snap behind run-time tests. Crackdown's B3D1 had 1206 VALU and 20 image
instructions on the Radeon for 10 guest fetches.

## Change

- Translator (`SpirvShaderTranslator`, spirv_translator_fetch.cpp): with `pixel.textures_specialized`, each fetch
  constant gets one specialization constant (SpecId 0-31). Bits 0-7 are the post-swizzle signs, bit 8 is 3D
  (`kTextureSpecialization3D`), bit 9 is resolution-scaled, bit 10 is whole target and bit 11 is point magnification
  of a scaled texture. `TextureSpecializationBit` builds each test as an OpSpecConstantOp, so the driver folds the
  dead branches at pipeline creation. The scale revert, the point snap (`snap = scaled && mag_point`) and the 1:1
  read (`whole_target && !scaled`) take the spec bits instead of the system constants.
- Renderer (renderer.cpp): `PipelineKey` gains `ps_textures_scaled`, `ps_textures_whole` and `ps_textures_point`
  (besides the signs and 3D bits). Draw fills them from the bound textures (point = the fetch constant's mag filter,
  only for scaled textures). The whole-target mask is computed once a draw from the scissor (`whole_target_textures`)
  and kept in the target memo, so a memo hit with another mask builds a new key. CreatePipeline ORs the bits into
  the specialization values.
- Recipe store: a recipe is 192 bytes with the new tail. Recipes stored before this (128 bytes) are read with the
  specialization zero (`gfx_recipe_store_tests`: "a store of 128-byte recipes read with the texture specialization
  zero").
- `ANY360_TEXTURE_SIGNS_DYNAMIC=1` keeps the run-time reads, for A/B runs. The render tests run both ways.
- Structured jumps (`ANY360_STRUCTURED_JUMPS`): on by default on RADV only. `0` or `1` forces either.
- Fixed in passing: the point snap's `OpDPdxFine`/`OpDPdyFine` were emitted without the DerivativeControl capability.
  spirv-val (`--scalar-block-layout`) refused FC3 4587C450 and 4EAEE427 and Split/Second 8EFD8111.

## Correctness

- Whole suite `layer\sys\test.ps1 -Gpus NVIDIA,Radeon`: 0 failing, 0 validation messages on either GPU (suite.txt).
- New render test "a 2x copy of a target read 1:1 with point sampling" (scaled copy, point snap, written back).
  4096/4096 texels exact; the bytes are the same with the run-time reads and specialized, on NVIDIA and Radeon. The
  grading test "a texture read 1:1 at 2x" now runs both ways too: 4096/4096, the same.
- Replay digests (`--digest`, `--scale 2`), base vs this change:
  - identical on the Radeon: Crackdown (21 frames), Far Cry 3 (8), Split/Second (5), Mirror's Edge (12);
  - identical on NVIDIA: Crackdown, The Simpsons Game, Split/Second, Mirror's Edge.
- The Simpsons Game differs on the Radeon. Its bloom passes were never right on the Radeon, and this change does not
  move them closer or further (simpsons-resolves.txt):
  - Against NVIDIA, which is the same before and after (0 pixels differ), the Radeon was already off before this
    change: 4.1% of the pixels of resolve 3, 5.1% of resolve 4, 11.1% of resolve 5, 20.6% of resolve 9. After it the
    figures are within 0.1 point of those: 4.1, 5.1, 11.2, 20.6%.
  - Radeon before against Radeon after: 0 pixels differ in resolve 3. In resolves 4, 5 and 9, 0.25, 0.92 and 0.82%
    differ, values 0/64/128/191/255 (the 2x2 average of binary noise).
  - `--pick 6,0` (raw/simpsons-pick/) on both builds: the draws before 988E9512ACADBAB9 write the same value
    (CCD334CD from 42444F7176BF2326). 988E writes 03C7F67C before and 03570230 after.
  - 988E fetches under a per-pixel predicate inside a `loop`, and A5AE89199CFCE1D0 does too. There the point snap
    takes `OpDPdxFine` of the texcoord, which is undefined in non-uniform control flow.
  - Since this change rewrites those shaders' fetches (A5AE 280 -> 237 VALU on the Radeon), the result of the
    undefined derivatives can change.
  - Reported to the GPU handler (local_01170e17). It is replacing the derivatives with quad swaps gated on a complete
    quad, with a repro and a blockers.json entry.
  - Why the Radeon also differs from NVIDIA in resolve 3, before any of those passes, is not known. It is the same
    before and after this change.
- Structured jumps forced on (`ANY360_STRUCTURED_JUMPS=1`): the same digests as off on both GPUs for Crackdown,
  Simpsons, Split/Second and Mirror's Edge (raw/digest5-*). The render tests run with it in the suite. Far Cry 3's
  capture was gone from the disk by then; its digests (identical, base vs this change) are from the earlier build
  below.

## Timing

Replays at `--scale 2`, uncapped, 5 alternating rounds a variant (3 repeats a round), draws GPU ms a pass, median
[min-max of rounds] (compare-*.txt, raw/).
- Crackdown, Simpsons, Split/Second and Far Cry 3 were timed on a build of this change made before the last two edits:
  the DerivativeControl capability and the RADV structured-jumps default. Neither changes code on the Windows drivers.
- Mirror's Edge was timed on the committed build.

Radeon iGPU (lane B, primary):

| capture | base | this change | speed |
|---|---|---|---|
| Crackdown city | 2752.8 [2748.8-2757.4] | 2051.4 [2050.0-2052.7] | 1.342x |
| The Simpsons Game street | 96.11 [95.87-96.23] | 69.59 [69.50-69.80] | 1.381x |
| Split/Second race | 445.4 | 343.9 | 1.295x |
| Far Cry 3 in-game | 721.0 | 449.3 | 1.605x |
| Mirror's Edge elevator | 1524.9 [1523.1-1548.6] | 1172.8 [1170.2-1187.0] | 1.300x |

NVIDIA RTX 5070 Ti (lane A):

| capture | base | this change | speed |
|---|---|---|---|
| Crackdown city | 158.15 | 135.25 | 1.169x |
| The Simpsons Game street | 4.05 | 2.58 | 1.569x |
| Split/Second race | 30.76 | 26.58 | 1.157x |
| Far Cry 3 in-game | 36.56 | 24.42 | 1.497x |
| Mirror's Edge elevator | 77.90 [77.70-79.26] | 68.60 [67.73-90.29] | 1.136x |

Per shader (Radeon):

- Crackdown: B3D1 9744 -> 5552 us a draw (1.755x), 9147 1.554x, 6A6A 1.440x, F97F 1.118x.
- Far Cry 3: 209D 2.65x.
- Mirror's Edge: 7C3D42C452ACE709 11750 -> 5814 us (2.021x), FC03 1.768x, 947D 1.688x, 630A 1.604x.
- Shaders without a fetch are unchanged (694E 1.002x, 4109 1.000x).

Mirror's Edge on NVIDIA, by pass:
- Pass 2 is 77.7-77.9 ms before and 67.7-67.9 after (1.147x) in every round.
- Passes 0 and 1 of this change are slower in 4 of 5 rounds: pass 1 85.8-90.3 ms against 77.9-79.3.
- That is while its new pipelines are created. A hypothesis, not checked: the NVIDIA driver's own cache missed them
  on every launch, because they alternated with base's and other sessions share that cache.
- Pass 0 shows the same thing: 113-163 ms against 80 ms.
- 4109953C5F909087, which has no fetch to specialize, shows it too: 1.32 -> 2.06 us a draw over passes 1 and 2.

On NVIDIA a few small shaders are slower: 8391 0.587x, F6AB 0.79x, 5117 0.90x. Each is under 0.1 ms of its capture;
the captures are faster as a whole. With signs and 3D only (the first pass), the Radeon speedups were 1.000 to 1.042x
(compare-radeon-signs-only.txt). Nearly all the gain comes from the scale, snap and whole-target tests.

AMD ISA of the top shaders (Radeon, ../2026-12-22-texture-fetch-limit/isa/):

| shader | VALU base -> now | image ops base -> now |
|---|---|---|
| F97F | 1933 -> 1102 | 78 -> 27 |
| B3D1 | 1206 -> 310 | 20 -> 10 |
| 9147 | 1250 -> 844 | 6 -> 6 |
| 6A6A | 1217 -> 815 | 6 -> 6 |
| 988E | 1309 -> 1030 | 11 -> 11 |

## CPU side

`gfx_draw_bench --frames 40 --draws 2000`, 5 alternating runs a build, median [min-max] (raw/drawbench-*):

| GPU, variant | Draw ns base | Draw ns now | timers off base | timers off now | allocations a draw |
|---|---|---|---|---|---|
| Radeon, flat | 388 [376-428] | 421 [388-427] | 359 [354-440] | 360 [358-377] | 0 -> 0 |
| Radeon, textured | 515 [502-710] | 526 [499-607] | 985 [980-993] | 986 [983-996] | 0 -> 0 |
| Radeon, same | 407 [402-413] | 420 [391-437] | 604 [603-628] | 610 [603-680] | 0 -> 0 |
| NVIDIA, flat | 373 [352-416] | 360 [356-416] | 323 [317-394] | 326 [322-377] | 0 -> 0 |
| NVIDIA, textured | 485 [447-559] | 498 [452-593] | 499 [425-525] | 423 [411-435] | 0 -> 0 |
| NVIDIA, same | 380 [363-423] | 364 [361-462] | 323 [316-413] | 323 [317-395] | 0 -> 0 |

- Unchanged within the run-to-run noise. 0 allocations and 0 bytes a draw either way.
- Replays: host allocations for the Simpsons 567939 -> 570267 (+0.4%), 269.5 -> 269.4 MB requested.
- Pipelines a capture grow with the variants:
  - Crackdown 88 -> 93;
  - Far Cry 3 220 -> 238;
  - Split/Second 235 -> 288;
  - Mirror's Edge 423 -> 434;
  - Simpsons 45 -> 46.
- That is the lows risk, the first time an area is drawn. The code holds a draw whose pipeline is being created on
  the async compiler threads (`pending` in VulkanRenderer::Draw), and the recipe store creates them up front on the
  next launch. Not measured in game in this change: the replays create pipelines synchronously.
- A new variant costs about 1.5-1.8 s on the Windows AMD driver when its cache is cold (Split/Second 16.5 s for 53
  new pipelines on the first run, Simpsons 1.7 s for one). The same pipelines warm take 15 ms.

## Limit

In ../2026-12-22-texture-fetch-limit:
- 100x is impossible for these passes: a hundredth of their time before is below an empty full-screen pass.
- Their guest taps cap them at 3.1-4.6x over the translation before this change.
- B3D1 still runs 2.6x above its tap floor (310 VALU for 25 guest ALU instructions). That stays open as the next pass.

## Guest control flow (structured jumps)

- Windows AMD, The Simpsons replay: 1.005x, digest identical.
- RADV, Mesa 23.2.1 null device (`RADV_FORCE_FAMILY=vangogh`, radv/radv_isa.cpp), 21 shaders whose SPIR-V changes:
  about 20% fewer instructions and 40 -> 32 VGPRs (25CF 864 -> 649, A22F 1354 -> 1086). Two grow slightly
  (3047, 695F 283 -> 288).
- The three bloom passes (988E, A5AE, 4244) make the same SPIR-V either way.
- On by default on RADV from that ISA count. The Deck itself has not timed it yet: unmeasured on RADV hardware.

## Zero multiply and the dot rule on RADV

- RADV already takes the min form (`folds_zero_multiply`).
- Mesa's nir_opt_algebraic folds `min(abs(a),abs(b)) == 0 ? 0 : a*b` into `fmulz` since commit 8d19ffef0a9
  (2025-09-17). The Deck's runtime org.freedesktop.Platform 26.08 ships Mesa 26.2.8, which has it, and RADV sets
  `has_fmulz` for every AMD chip.
- Mesa 23.2.1 lacks the fold, and the min form is still shorter there: F97F 1362 vs 1403, B3D1 613 vs 624, 9147
  1233 vs 1284, 6A6A 1181 vs 1233 (radv/).
- The Windows AMD driver keeps the compare form.
- Open: a v_mul_legacy count from Mesa 26 itself. Its null winsys is gone (drm-shim needed), so this is a source
  proof.
