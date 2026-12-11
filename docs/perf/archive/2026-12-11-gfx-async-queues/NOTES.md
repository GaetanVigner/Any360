# Async GPU queues (dedicated transfer and async compute): closed, no gain to take (2026-12-11)

Workstream 2 of the modern-hardware pass: move texture uploads and conversions, write-backs to guest memory and
resolves off the single graphics queue (`layer/gfx/src/vulkan/device.cpp`) onto a transfer queue and an async compute
queue with timeline semaphores, keeping one queue where a device has no other. This archive holds the analysis
(queue families, dependencies, bounds from archived benches) and one measurement on lane B (section 4); no code was
changed.

Result:
- **Transfer queue: closed.** The only work that may leave the graphics queue for it (texture uploads) is <= 0.3% of
  the Radeon's GPU-bound frame, 0 on NVIDIA (CPU-bound), and the N100 has one queue.
- **Async compute for resolves: closed.** In bench v2's city, the frame's main resolve (0.94 ms on the Radeon) could
  only run beside the next frame's minimap pass, measured at 0.079 ms a frame: a ceiling of ~0.08-0.15 ms (1.3-2.5%
  of the frame), 0 on NVIDIA and on the N100, behind a compute rewrite of the blit resolves, queue family ownership
  transfers of the EDRAM surfaces each way and a semaphore pair per resolve.

Read on the merged tree of origin/main a7aa8445 with the in-flight gfx branches (present-mode, gpu-fn-writeback,
gpu-fn-texcache, gpu-fn-submit, gpu-fn-rthread-v2, gpu-fn-packets, gpu-functions, gfx-index-timing,
small-gpu-profile, gfx-memexport-log; `wip/depth-host-res`, 264 commits behind main, left out). None of those
branches changes the queue layout or which work runs where. The lane B measurement was built from that tree
(Any360 0.1.710, 10b3e247) with a measurement-only patch (section 4).

## 1. What each target exposes

`queue-families-desktop.txt` (vulkaninfo, Windows 11) and `queue-families-n100.txt` (vulkaninfo in the any360-stream
image on the N100).

| target | driver | graphics family | async compute family | transfer-only family |
|---|---|---|---|---|
| RTX 5070 Ti (lane A) | NVIDIA 610.88 | 0: G+C+T, 16 queues | 2: C+T, 8 queues | 1: T, 2 queues, granularity (1,1,1) |
| Radeon iGPU, 7800X3D, 2 CUs (lane B) | AMD 2026.04.17 | 0: G+C+T, 8 queues | 1: C+T, 4 queues | 2: T (SDMA), 1 queue, granularity (16,16,8) |
| Intel N100 (ADL-N) | Mesa 25.2.8 ANV | 0: G+C+T, **1 queue** | none | none |
| Steam Deck (Van Gogh) | RADV | G+C+T | a compute family | **not verified on a Deck.** Mesa's docs list RADV's transfer queue under `RADV_EXPERIMENTAL`: "transfer_queue: enable experimental transfer queue support (GFX9+, not yet spec compliant)" |

## 2. What could move, by dependency (layer/gfx/src/vulkan)

| GPU work | where it is recorded | depends on | another queue? |
|---|---|---|---|
| Texture uploads, patched uploads (staging buffer -> image) | textures.cpp, through the renderer's recorder, just before the draw that samples them | guest memory on the CPU only | transfer or compute queue: yes, the one piece independent of rendering |
| Texture copies out of a resolve's image | textures.cpp, copy from a `GpuSource` (`SetSourceForCopy`), at the first draw that samples the texture | the resolve before, the sampling draw after | only if issued at the resolve, before any draw has named the destination's format and size |
| Resolves | `ResolveOnGpu` renderer.cpp:5168: `vkCmdBlitImage` (graphics queues only) in the default path, compute for views, fixed16 and biased resolves | the draws into the surface before it; after it, the surface's clear and the next pass over the same EDRAM | async compute, once rewritten as compute, beside passes over other surfaces (section 4) |
| MSAA layer copies, depth resolves | `CopyViews`, depth band compose | the pass before and the pass after on the same surface | no |
| Write-backs to guest memory | `FinishWriteBacks`, write_back.cpp | the resolve, then the CPU | no: resolve -> copy -> CPU is the same chain on any queue |
| Memexport dispatches (exports scenes) | `MemExportWithoutRasterization` renderer.cpp:3636 | guest memory staged by the batch; it writes the shared guest-memory buffer every later draw binds, then `ALL_COMMANDS` barrier | a semaphore pair per dispatch (125-130 a frame) to keep the later draws ordered: ~125 x 5-8 us of extra submits a frame on a lane that is CPU-bound (A) |

## 3. Bounds from the archived benches (overlap factor 1, the most any second queue can hide)

Bench v2, `--scale 2`, uncapped, Any360 0.1.625 (docs/perf/archive/2026-12-10-data-path-inventory). GPU ms a frame by
kind from the same runs.

| scene, lane | median frame | GPU busy | GPU ms | texture copies | write-backs | resolves | memexport (other) |
|---|---|---|---|---|---|---|---|
| city, A | 1.84 | 13% | 0.222 | 0.013 | 0.013 | 0.046 | 0.004 |
| stream, A | 1.92 | 13% | 0.231 | 0.019 | 0.012 | 0.046 | 0.004 |
| exports, A | 7.02 | 35% | 2.483 | 0.022 | 0.013 | 0.044 | 1.607 |
| exports-stream, A | 4.75 | 34% | 1.569 | 0.023 | 0.013 | 0.044 | 1.230 |
| city, B (0x5000) | 5.84 | 100% | 5.840 | 0.017 | 0.037 | 0.884 | 0.003 |
| stream, B | 5.80 | 100% | 5.812 | 0.020 | 0.037 | 0.894 | 0.003 |
| exports, B | 11.95 | 75% | 8.134 | 0.050 | 0.073 | 1.100 | 0.776 |
| exports-stream, B | 9.82 | 79% | 7.647 | 0.043 | 0.071 | 1.151 | 0.913 |

- Lane A is CPU-bound on every scene (GPU 13-35%): hiding GPU time does not shorten its frames, and each extra
  `vkQueueSubmit` costs 5.9-7.8 us of CPU (docs/perf/archive/2026-12-10-gpu-fn-submit). Ceiling 0, cost > 0.
- Transfer queue on B: uploads <= the texture copies' 0.017-0.050 ms, <= 0.3-0.4% of the frame. The medians of five
  city runs of one build on B spread over 5.947-6.015 ms (1.1%, gpu-fn-submit/fullbench-B "before"): an A/B could not
  see it. Lows: city on B uploads 1.02 textures a frame; assuming the 1.00 is the scene's steady texture a frame, the
  0.02 over the run (~85 in 4250 frames) are ~1.5 ms of GPU time in all, too little to move the 1% low (42 frames).
- Memexport: the logged path has 0 waits a frame (docs/perf/archive/2026-12-09-gfx-memexport-log), so the dispatches
  are not on a CPU wait; their GPU cost is the per-dispatch render pass end and `ALL_COMMANDS` barrier, which a
  narrower barrier on the same queue addresses without 125 cross-queue syncs a frame.

## 4. Resolves on async compute: measured on lane B

Bench city's frame (bench/src/city.cpp): the minimap pass (512 draws into a 256x256 target at EDRAM tile 1440, depth
at tile 720) and its resolve; then the main view (colour tile 0, depth tile 720), the minimap sampled by one billboard
among its draws; then the front resolve of the main view with a clear of colour and depth (city.cpp:1498).

- Minimap resolve: the main view's draws before the billboard do not read it. Small (256x256 x scale 2).
- Front resolve (most of the 0.884 ms on B): the next frame's minimap pass writes another colour surface and needs only
  the depth clear; with the colour read on a compute queue and the clears on the graphics queue, that whole pass can
  run beside it. The next main pass waits for it (its colour clear comes after the read).
- Ceiling on B city: min(front resolve, next minimap pass) + minimap resolve.
- Measured (`laneB-city-pass-timing/`): `ANY360_DRAW_TIMING=1` with each draw's key XORed with its colour target's
  EDRAM tile (`timing-by-target.patch`, not part of Any360), bench v2 city, `--scale 2`, 2000 frames, Radeon, cores
  0x5000. The minimap pass (tile 1440, key 13b40dca922a14a5 = 16140dca922a14a5 ^ 0x05A0 << 48): **0.079 ms a frame**
  (667 draws); the main view's box draws 4.027 ms (1802 draws) and two 6-index draws 0.832 ms; resolves 0.938 ms
  (1.022 without the time stamps, `city-plain.txt`). The front resolve is 12x longer than the only work it could
  run beside: the ceiling is ~0.08 ms plus the minimap resolve (256x256 x 2, a small share of 0.94 ms), 0.08-0.15 ms,
  1.3-2.5% of the 6.0 ms frame, before the semaphores, ownership barriers and split batches it would cost.
- Lane A: 0 (CPU-bound). N100: 0 (one queue). Deck: async compute shares its 8 CUs with the graphics queue.
- In game (Crackdown city on B, docs/perf/archive/2026-12-09-small-gpu-city-profile): resolves 2.1, depth resolves
  1.3, texture copies 2.3 (~2.3 of it copies out of resolves: flat 45.2-49.2 ms over the replay's three passes on a
  warm cache) of 41.1 ms a frame. What sits between each resolve and the next pass over its surface there was not
  traced.
- Cost: compute shaders for the blit cases (format conversion, scale, 1x2/2x2 averaging), release/acquire of the EDRAM
  surface between queue families at each resolve (or CONCURRENT images), a semaphore signal/wait pair per resolve,
  batches split at each, and the single-queue path kept for the N100 and A.

## 5. Status

Closed. Transfer queue: <= 0.3-0.4% of the Radeon's frame, 0 on NVIDIA, no queue on the N100. Async compute for
resolves: 1.3-2.5% of the Radeon's bench city frame at best, 0 on NVIDIA and the N100, for a large change to the
resolve path and per-resolve cross-queue synchronization. A single graphics queue stays. The
texture copies out of resolves (2.3 ms in game on B) are better removed than hidden: sampling more resolve outputs in
place (the texture cache already samples a resolve of the exact size in place, `SetSourceView`), the texture cache
owner's area.
