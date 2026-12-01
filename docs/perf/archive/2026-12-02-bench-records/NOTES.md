# The records scene: the city as native D3D records against PM4 (2026-12-02)

Commit b080a28. Executable at that commit (`out/ab/records`). Lane A lock held for every run.

## Expected values, checks, the same frame

- `write-records.log`: bench/expected/records.txt, on 0xFF + NVIDIA. Its thumbnail equals city.txt's.
- `check-*.log`: --check passes for records and city on NVIDIA and on the Radeon. The records check also compares
  the last frame with the city's expected picture.
- `shot-*.log`: the full last frame of city and of records (1280x720, NVIDIA): 0 of 921,600 pixels differ. The PNGs
  were compared, then removed.

## Baseline: city (PM4) against records, 6 v 6 alternating, 1200 frames (`summary.txt`, `run-*`)

Median of 6; U = Mann-Whitney U of records over city out of 36 (0 or 36: p = 0.002).

| Profile | FPS | 1% low | CPU% | Command processor ms a frame | Renderer thread ms | Title render ms |
|---|---|---|---|---|---|---|
| 0xFF + NVIDIA | 823 -> 825 (U 19) | 586 -> 567 (U 10) | 334 -> 335 | 0.472 -> 0.423 (U 0) | 1.22 -> 1.21 | 1.24 -> 1.23 |
| 0x3 + Radeon | 274 -> 271 (U 11) | 187 -> 184 (U 12) | 190 -> 190 | 0.630 -> 0.567 (U 0) | 3.44 -> 3.37 | 3.63 -> 3.68 |

## What it shows about the command processor (D6)

- Records take 10% off the command processor's time a frame on both profiles. They replace the byte swaps of 73,000
  PM4 dwords a frame, and SET_CONSTANT's dispatch, with copies in the host's order.
- The rest of the command processor's 0.42-0.57 ms a frame does not depend on the encoding. It is the 2,530 draws a
  frame handed to the renderer (StartDraw, SubmitDraw), about 0.17-0.22 µs a draw. That is where the command
  processor's next gain is, not in decoding: reported to the bench handler, the decoder left to refresh-codbo.
- The frame rate does not move: the command processor is not the bound (lane A: the title's threads; the Radeon: the
  GPU and two cores).
- The title writes the records through the bench's packet translator. Its render thread costs the same as when it
  writes PM4 (1.23 against 1.24 ms on lane A).
