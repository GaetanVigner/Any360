# 2026-12-03: sys-async-io rebased on main 06fba60, measured at 720p and 1440p

## Branch

The two commits rebased on main 06fba60:
- df01e90: the guest write hook;
- e9d01b6: overlapped NtReadFile on the layer's I/O threads.

The suite (`layer\test.ps1 -Gpus NVIDIA,Radeon`) is green.

## Variants and runs

- main: 06fba60.
- hook: this branch with `--sync-io`, so the write hook alone.
- async: this branch.

5 alternating runs a variant, 6000 frames, uncapped, lane lock held. The 1440p runs use `--scale 2`.

## Results

| scene, profile, resolution | FPS main / hook / async | 10% low | 1% low |
|---|---|---|---|
| stream, 0x3 + Radeon, 720p | 260.1 / 278.5 / 294.4 | 204.1 / 224.0 / 229.1 | 166.1 / 192.6 / 196.7 |
| stream, 0xFF + NVIDIA, 720p | 632.9 / 615.4 / 672.5 | 522.3 / 513.3 / 567.3 | 423.3 / 426.5 / 474.3 |
| stream, 0x3 + Radeon, 1440p | 166.7 / 167.1 / 167.7 | 147.5 / 148.7 / 149.0 | 130.9 / 131.7 / 131.1 |
| stream, 0xFF + NVIDIA, 1440p | 704.1 / 694.3 / 703.1 | 595.6 / 594.8 / 596.5 | 530.3 / 494.2 / 526.8 |
| city, 0x3 + Radeon, 720p (main / async) | 296.2 / - / 291.6 | 232.6 / - / 232.0 | 197.9 / - / 193.5 |

Rank tests:

- **Stream, small, 720p.** Main against async:
  - FPS +13%, z 2.61.
  - 10% low +12%, z 2.61.
  - 1% low +18%, z 1.36.

  The hook alone is already +7% FPS (z 2.61). The overlapped reads add +6% on top (hook against async, z 2.19).
- **Stream, lane A, 720p.** Main against async: FPS +6%, lows +9-12%, z 1.15-1.78, not proven.
- **1440p.** The small lane is GPU-bound and every variant is equal. Lane A is equal.
- **City, small, 720p.** No reads, and the hook writes nothing there. The 1% low 197.9 -> 193.5 has z 1.57, not
  proven: noise across the two builds.

No low is proven worse anywhere. The branch stays off main until the in-game check (it touches titles' file and
texture paths).
