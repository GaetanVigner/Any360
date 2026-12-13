# Barriers around the half-pixel fill of a scaled resolve (2026-12-12)

Split/Second's race replay (`F:\Split-Second\captures\ss_race.a360cap`, 5 frames) at scale 2 on the Radeon iGPU (cores
12-15) gave different frames from run to run: 3 of 5 frames differed, only in the top 6-7 host rows (up to 5/255).
NVIDIA, and the Radeon at scale 1, were already the same run to run.

## Cause

Vulkan synchronization validation on the replay (`VK_LAYER_VALIDATE_SYNC=1`,
`VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC=1`) reported READ_AFTER_WRITE and WRITE_AFTER_WRITE between a
`vkCmdDispatch` writing a 2560x1344 R16G16B16A16_SFLOAT resolve image and the `vkCmdCopyImage` of the half-pixel
fill (host row 1 to row 0, column 1 to column 0). The resolve's compute pass (Fixed16Pass: a k_16_16_16_16 target to
a k_16_16_16_16_FLOAT texture; also the one-pass biased half-float resolve) leaves the image in GENERAL, and the
fill's `Transition(..., GENERAL)` then records nothing. Row 0 took texels from before the pass at random; the first
resolve of the frame (the HDR scene) carried it into tone mapping and FXAA, hence rows 0-6 of the frame.

## Fix

- Before the fill's copies, when the image was in GENERAL already: compute shader storage writes -> transfer
  read/write.
- After them, when a scale pass (ScaleOnGpu, GENERAL too) follows: transfer writes -> compute shader storage
  read/write.
- The view-rows pass orders its per-part dispatches (disjoint ranges of one buffer, bound whole) so that
  synchronization validation reports nothing there.

## Checks

- `gfx_render_tests`: a scale-2 resolve test through both compute paths (8 resolves each, run twice: every texel of
  each image the same, row 0 and column 0 included, and the same bytes on both runs). Under synchronization validation
  it reports 20 hazards with the old code (`syncval_tests_nobar3_*.txt`, the barriers turned off) and none with the
  fix (`syncval_tests_final2_*.txt`). The suite now runs gfx_render_tests under synchronization validation in its
  validation pass (layer/sys/test.ps1), so the race is reported on every run.
- Frames (`gfx_replay --swaps`): Radeon scale 2, 3 runs: 0 of 5 differ between any two. NVIDIA scales 1 and 2 and
  Radeon scale 1: 0 of 5 differ between runs and against the base (9c6b7cbb).
- `top_rows_before_after.png`: frame 4, x 1400-2100, rows 0-23, scaled 2x: before, two runs and where they differ
  (magenta); after, one run and the difference between two runs (none).

## Timing

ss_race, scale 2, `gfx_replay --bench --repeat 3` (the last pass), 6 runs a variant alternating, FPS uncapped (a
replay has no cap). NVIDIA RTX 5070 Ti on cores 8-11, Radeon iGPU on cores 12-15 (`bench_summary.txt`, `bench/`):

| GPU | base GPU ms a frame | fix | spread base / fix |
|---|---|---|---|
| NVIDIA | 102.76 | 102.96 (+0.2%) | 102.71-102.95 / 102.89-103.01 |
| Radeon | 886.12 | 887.89 | 881.1-906.4 / 880.8-903.0 |

A first version with full barriers (all commands, every fill) cost 0.44 ms on NVIDIA; narrowed to the stages
involved, 0.2 ms remain, the price of the copies waiting for the pass (they must). Folding the fill into the compute
pass itself would remove both the copies and the barrier: a follow-up.
