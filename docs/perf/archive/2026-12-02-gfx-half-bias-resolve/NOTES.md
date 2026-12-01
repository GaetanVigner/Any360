# A half-float resolve with an exponent bias in one compute pass (2026-12-02)

Commit 88e01cd. Before = 583ec07 (the hdr scene's commit), after = 88e01cd. The bench's hdr scene, 6 v 6
alternating, 1200 frames, lane A lock held (`summary.txt`, `run-*.log`, `check-*.log`).

## The change

- Before, a k_16_16_16_16_FLOAT resolve with a bias took two passes over the destination: a blit into it, then a
  compute pass scaling it in place.
- Now it is one compute pass, the half-float variant of the Fixed16 resolve shader: the pixel's samples summed, times
  2^bias / samples.
- Mirror's Edge takes this path every frame for its HDR scene (k_2_10_10_10_FLOAT to k_16_16_16_16_FLOAT, bias -3).

## Checks

- `gfx_render_tests`: the biased half-float resolve gives 0 wrong halves, in one pass.
- The 70-resolve batch test is unchanged.
- The 2x resolve through the rows equals the layers' path, word for word.
- 0 validation messages on both GPUs.
- --check passes for hdr, hdr16, msaa2 and city on NVIDIA and the Radeon.
- Mirror's Edge's elevator capture, before against after:
  - 0 pixels differ at scales 1 and 2 on NVIDIA, and at scale 1 on the Radeon;
  - at scale 2 the Radeon differs by up to 199 pixels a frame, within its own run-to-run noise (the same range as
    before against before).

## A/B (median of 6; U = Mann-Whitney U of after over before out of 36: 0 or 36 is p = 0.002)

| Profile | Target | GPU ms a frame | GPU ms in resolves | FPS | 1% low |
|---|---|---|---|---|---|
| 0x3 + Radeon | 7e3 | 2.94 -> 2.81 (U 0) | 0.885 -> 0.748 (U 0) | 266 -> 265 (U 16) | 181 -> 179 (U 16) |
| 0x3 + Radeon | 16 (unchanged path) | 2.55 -> 2.55 (U 23) | 0.777 -> 0.778 (U 24) | 278 -> 277 (U 14) | 185 -> 186 (U 16) |
| 0xFF + NVIDIA | 7e3 | 0.206 -> 0.197 (U 0) | 0.056 -> 0.047 (U 0) | 725 -> 715 (U 18) | 529 -> 513 (U 6) |
| 0xFF + NVIDIA | 16 (unchanged path) | 0.202 -> 0.202 (U 20) | 0.052 -> 0.052 (U 18) | 748 -> 698 (U 10) | 529 -> 497 (U 4) |

- **Resolve time.** On the Radeon, the 7e3 scene's resolves drop by 15% (0.14 ms a frame), its whole GPU time by 4%.
  The k_16_16_16_16 path is not changed and does not move.
- **Frame rate.** It does not move on either profile: lane A is bound by the CPU, and the Radeon frame by the two
  cores (GPU 76-79%).
- **Lane A 1% lows.** They are lower after in both variants, including the one whose path is unchanged. That is the
  machine (other sessions built during the run), not the change.
- **Kept** for its GPU time, measured at p = 0.002 on both profiles. It is passed to the in-game handler for Mirror's
  Edge, whose HDR resolve it is.
