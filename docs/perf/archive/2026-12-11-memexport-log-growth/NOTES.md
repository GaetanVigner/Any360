# Memexport store log sized to the exports (gfx-memexport-log)

The log of compute memexport stores was 64 MB fixed (8 batches). It now starts at 256 KB a batch and grows up to
32 MB (`GrowMemExportLog`); exports over the log took the synchronous path before.

- `nvidia-lane-ab/`, `nvidia-lane-ab-table.txt`: NVIDIA, -Lane AB, 7 alternating runs a scene, base -> grow
  (FPS / 1% low / MB): city 632.5 -> 625.4 / 521.2 -> 533.4 / 1065 -> 1001; stream 640.0 -> 635.2 / 548.5 -> 555.1;
  exports 166.7 -> 164.2 / 146.1 -> 147.0 / 1134 -> 1084; exports-stream 243.9 -> 242.5 / 216.3 -> 216.7; kernel
  639.6 -> 641.7 / 539.8 -> 554.0; xdk 645.7 -> 642.2 / 568.5 -> 552.9 (no memexport in that scene); gpu
  435.1 -> 437.4 / 399.2 -> 399.9; load 601.9 -> 641.3 / 518.8 -> 531.0. About -65 MB in every scene.
- `first-ab/`, `radeon-table.txt`: Radeon (0x5000), lows equal or better in every scene, about -65 MB; Split/Second
  replay: oversized synchronous exports 2 -> 0.
- `codbo-guard/`: Black Ops replays (black, debris, lamp, spawn3) identical between base and branch (0.78-2.22% off
  the reference on both); these captures log no stores, so a live Black Ops run is still owed.
- In game: TDU batch 1 (merge dc0779c7 with this branch, 0x5000 + Radeon, ABBAAB, Lane AB) equal or better than
  a7aa8445: FPS 26.8 -> 27.2, 10% low 20.0 -> 20.4, 1% low 16.5 -> 16.2 (noise), 2975 -> 2913 MB.
- Simpsons (batch dc0779c7, 0.1.701, Radeon 0x5000, 1440p uncapped, 240 s, one launch a side) against a7aa8445: PASS, 10% low 19.2 vs 19.6, 1% low 13.8 vs 14.4 (z 1.15, one launch's noise), FPS 19.6 vs 19.7, CPU 28% vs 29%, 0 errors, images match (at most 0.68% of pixels off by more than 16).
- Simpsons, this change alone (37d5963e, 0.1.655, against 9ccefe3, 0.1.653): 2 ABBA pairs, Radeon 0x5000, 1440p uncapped, 300 s: PASS, 2509 -> 2455 MB (-54 MB), FPS 19.8 -> 19.9, 10% low 19.5 = 19.5, 1% low 14.8 = 14.8, CPU 27% both, 0 hangs, 0 errors, images match (at most 0.53% of pixels off by more than 16).
