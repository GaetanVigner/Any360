# The bench's hdr scene: expected values, checks and its baseline (2026-12-02)

Commit 583ec07. Executable built at that tree (`out/ab/hdr`), lane A lock held for every run.

## Expected values and checks

- `write-*.log`: bench/expected/hdr.txt (k_2_10_10_10_FLOAT) and hdr16.txt (k_16_16_16_16), written on 0xFF +
  NVIDIA, 240 frames.
- `check-*.log`: --check passes for hdr, hdr16, city and msaa2 on NVIDIA and on the Radeon. The city's and msaa2's
  command streams are unchanged by the scene's code.

## Baseline: hdr, hdr16 and city, 5 launches each, alternating, 1200 frames (`summary.txt`, `run-*`)

| Profile | Scene | FPS (median) | 1% low | CPU% | GPU% | GPU ms a frame | GPU ms: draws / resolves |
|---|---|---|---|---|---|---|---|
| 0xFF + NVIDIA | hdr (7e3) | 797 | 576 | 340 | 17 | 0.205 | 0.102 / 0.056 |
| 0xFF + NVIDIA | hdr16 | 831 | 596 | 342 | 17 | 0.201 | 0.100 / 0.052 |
| 0xFF + NVIDIA | city | 828 | 608 | 339 | 9 | 0.096 | 0.053 / 0.015 |
| 0x3 + Radeon | hdr (7e3) | 262 | 183 | 190 | 79 | 2.957 | 1.966 / 0.886 |
| 0x3 + Radeon | hdr16 | 276 | 184 | 190 | 73 | 2.562 | 1.665 / 0.778 |
| 0x3 + Radeon | city | 298 | 207 | 188 | 45 | 1.274 | 0.984 / 0.246 |

- On lane A the scene is bound by the CPU, as the city is. The HDR passes cost about 0.1 ms of GPU a frame.
- On the Radeon the GPU is 2.3x the city's. The draws double: the 7e3 target is held as RGBA16F, 8 bytes a pixel.
  The resolves rise from 0.25 to 0.89 ms: the HDR resolve and its clear, 4 bloom resolves.
- `timing-*.log` (ANY360_DRAW_TIMING): the buildings' pixel shader, the bloom and tonemap quads with it, takes 1.79 ms
  a frame on the Radeon (7e3) and 0.25 ms on NVIDIA.
- The next step (the top cost that is not inherent to the format): the biased half-float resolve, a blit then a
  scaling pass over the destination, two passes where one does. Mirror's Edge takes that path every frame (its HDR
  scene, bias -3).
