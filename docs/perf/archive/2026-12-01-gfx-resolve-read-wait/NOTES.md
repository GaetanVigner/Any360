# A texture read of a resolve waits for that resolve's batch, not for every batch (2026-12-01)

Commits 11f41be (batch completion delay `--gpu-latency-ms`, the resolve-read and idle-wait counters, bench
`--read-resolves`) and e10dfb4 (the before-read callback waits `WaitBatch(pending_batch)` instead of `WaitIdle`).
Before = 11f41be, after = e10dfb4, `tools/bench-resolve-read-wait.ps1`: the city with `--read-resolves`, 6 launches a
variant alternating, at 0 and 8 ms of GPU latency, on lane A (0xFF + NVIDIA, `lane-a/`) and on 0x3 + Radeon
(`small/`), lock held.

| Profile | Latency | Variant | FPS (median of 6) | Texture reads waiting a frame | Waits for every batch a frame |
|---|---|---|---|---|---|
| lane A | 0 ms | before | 649 | 1.00 | 1.00 |
| lane A | 0 ms | after | 667 | 1.00 | 0.00 |
| lane A | 8 ms | before | 97.1 | 1.00 | 1.00 |
| lane A | 8 ms | after | 97.0 | 1.00 | 0.00 |
| 0x3 + Radeon | 0 ms | before | 320 | 1.00 | 1.00 |
| 0x3 + Radeon | 0 ms | after | 311 | 1.00 | 0.00 |
| 0x3 + Radeon | 8 ms | before | 63.9 | 1.00 | 1.00 |
| 0x3 + Radeon | 8 ms | after | 63.8 | 1.00 | 0.00 |

- The change does what it says: every frame's read of the minimap's resolve waited for every batch before, and
  waits for that resolve's batch only after (idle waits 1.00 -> 0.00 a frame on both profiles).
- The frame rate does not move: lane A at 0 ms 649 -> 667 FPS is not a difference (rank test U = 22 of 36), and with
  8 ms of latency both sides run at the latency's pace. In this scene the resolve's batch is the last one submitted
  before the read, so waiting for it costs what waiting for every batch costs: the scene does not expose the cost.
- Kept as unmeasured, for its correctness (it waits for less) and its unit test; the in-game handler measures it on
  the titles, where a read can follow several later batches.
