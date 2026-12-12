# gfx async queues: dropped branch

This branch keeps the dropped gfx-async-queues work: the measurement patch
that keys per-draw timing by render target (`renderer.cpp`), on top of main.
The merge of other sessions' in-flight branches it was measured on is left out.
It is not meant to land on main.

The measurements and the reasons for closing are on main:

- 0.1.667 (02f1a9a7): `docs/perf/archive/2026-12-11-gfx-async-queues/`
  (queue families on NVIDIA, Radeon and N100; upload and memexport bounds).
- 0.1.668 (9a47807b): lane B city pass timing and the closing notes in the
  same folder.

Key numbers:

| Item | Gain |
|---|---|
| Transfer queue for uploads | at most 0.4% of the frame |
| Async compute resolves | 1.3-2.5% of the frame, Radeon (lane B) only, before cross-queue sync costs |
| NVIDIA (lane A) | none: CPU-bound in every scene |
| N100 | none: a single queue |

Any360 keeps a single graphics queue.
