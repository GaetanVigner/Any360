# 2026-12-10: command recording and submission (gpu-functions.md row 2): limit proof

**Function:** `VulkanRenderer::RecordJob` (the recording threads), `VulkanRenderer::Submit` (the submitting thread),
and what the renderer's `submit` counter times on the renderer thread: each draw's hand-off to the recording threads
(inside `Draw`) and `Flush`. Any360 0.1.628 (ede8ba5) before; branch gpu-fn-submit after.

**Verdict:** 100x is not reachable. Recording and submission sit within 1.1-2x of the driver's own floor for the same
calls. The renderer thread's hand-off is 67-80 ns a draw; 100x would be under 1 ns a draw, which is below the cost of
moving a draw's 256 bytes to another core at all. What is left of the hand-off above that bound is `Draw`'s surface
bookkeeping (`GrowDrawn` -> `MarkWritten`, row 5) and the diagnostics' own timers, not recording or submission.

## What the `submit` counter was

The inventory's `submit` (0.22 / 0.40 / 0.36 ms on lane A) is not RecordJob and Submit. It times, on the renderer
thread, (1) each draw's hand-off to the recording threads (render pass key and layouts, `GrowDrawn` of five targets,
which calls `MarkWritten`, the job queued, a chunk dispatched every 128 draws) and (2) all of `Flush`, whose
`WaitBatch` waits for the GPU to free the oldest batch of the ring. RecordJob runs on the recording threads and Submit
on its own thread: neither is in that counter. The split is now in `RendererStats` (`ns_flush`, `ns_flush_wait`,
`ns_flush_upload`, `ns_flush_end_rendering`, `ns_flush_reset`, `ns_submit_thread`, `ns_submit_record_wait`,
`ns_queue_submit`, `ns_record_threads`) and in the bench's JSON (`ms.submit_parts`).

Lane B (Radeon), 0.1.628, city: `submit` 4.28 ms a frame, of which the fence wait 3.92 ms: lane B is GPU-bound, the
renderer thread waits for the GPU (the sync chain), it does not work (`reference-B-0xC000/decomposition-B`).

## Measurements (gfx_submit_tests --bench, 2500 draws a frame, 13 batches a frame)

The scene changes the scissor, the colour constant (dynamic offsets), the blend constants and the stencil reference
every draw and the pipeline every 7 draws: 10.7 vkCmd calls a draw after RecordJob drops the unchanged state (the
minimum for this stream). Each figure is per draw unless said, 2 recording threads, before -> after (two runs each in
`micro/`; the runs differ by up to 10%).

| part | lane A (RTX 5070 Ti, cores 8-11) | lane B (Radeon, small profile 0x5000) | floor (same lane) | ratio to floor |
|---|---|---|---|---|
| recording threads (RecordJob + driver) | 207-221 -> 208 ns | 143-157 -> 140-153 ns | the frame's own calls recorded again from a raw capture, no renderer code: A 151-155 ns, B 127-130 ns | A 1.35x, B 1.1x |
| a secondary command buffer's fixed cost | | | begun + ended empty: A 0.42 us, B 0.79 us | (one a chunk of up to 128 draws: < 7 ns a draw) |
| vkQueueSubmit (a batch: ~3 command buffers + secondaries) | 12.6-13.5 us -> 12.2-12.4 us | 7.1-7.6 us -> 6.9-7.5 us | one empty command buffer with a fence: A 5.9-6.5 us best (7.8 mean), B 4.5-5.1 us best (5.5-7.0 mean); no command buffer: A 1.0 us, B 2.3 us | A 1.6x of mean, B 1.3x |
| hand-off on the renderer thread (timer on) | 67.1-69.2 -> 66.6-67.0 ns | 68.6-79.6 -> 68.8-76.7 ns | the job's bytes: zeroing and copying 768 B costs 14.7 ns (before); a 256 B core moved to another core is bounded by a few ns (4 cache lines) | 15-25x above the absolute bound, see below |
| flush (renderer thread, a batch, without the fence wait) | ~9 us | ~10 us | pools reset 1.3-2 us, EndRendering + chunk dispatch 1.5-7 us, guest memory copied for the upload (bytes / bandwidth) | |
| fence wait in flush | 0.01 ms a frame (micro); city 0.0 | city 3.92 ms a frame (GPU-bound) | the GPU's time: the sync chain | 1x (it is the GPU) |
| allocations | 26 a frame (2 a batch), 0 on the drawing thread | same | | |

Diagnostics off, the micro frame (command processor included): A 1.48-1.61 -> 1.40-1.50 ms with 2 threads, B
1.15-1.31 -> 1.24-1.28 ms (within run-to-run noise).

## Why 100x is out of reach

- Recording: the recording threads take 1.1-1.35x the time the driver alone takes to record the same calls (raw
  replay of a captured frame). 100x faster than now is 70x faster than the driver records these calls; the calls
  themselves are already the minimum for the stream (RecordJob skips unchanged state). It runs off the renderer
  thread, on 2-4 threads.
- Submission: one submit with one empty command buffer costs 5-8 us on these drivers; a batch costs 7-13 us. The bench
  scenes submit 1-2 batches a frame: at most ~25 us a frame, on the submitting thread. 100x would be below the
  driver's empty submit (1-2.3 us).
- Hand-off: a draw's state must reach a recording thread. Its 256 bytes (the core the recording threads take since
  this change; 768 before) are 4 cache lines written on one core and read on another: a few ns a draw at the
  cores' transfer bandwidth. 100x of 67 ns is 0.67 ns: below that bound for any design that records on other threads,
  and the alternative, recording on the renderer thread, costs the driver's 127-155 ns a draw there. The rest of the
  67-80 ns is `GrowDrawn`/`MarkWritten` (row 5, owned with `Draw` by opt1), the render pass key, and the diagnostics
  timers (24 ns a draw for all of Draw's timers on lane A: 1.463 ms diagnosing vs 1.403 ms not, 2500 draws).
- Fence wait: the GPU's own time (lane B city: GPU 99.9%); no CPU change shortens it.

## Changes in this branch (generic, no title tuning)

- Recording threads take a 256-byte core of each draw (`DrawJobCore`) and only the texture handles it has
  (`RecordTask::bindings`) instead of the 768-byte `DrawJob`; texture sets are made in place (the per-draw copy of
  the job on textured draws is gone). Draw itself is unchanged.
- `RendererStats` splits `submit` into its parts; the bench JSON reports them (`ms.submit_parts`).
- `gfx_submit_tests` (ctest, run by layer\sys\test.ps1 and under the validation layer on each GPU): the command
  stream each draw sees (state at each draw, render passes, barriers; secondaries spliced in where they execute,
  handles numbered by first use) is the same with 0, 2 and 4 recording threads and equals the stream pinned before
  the change (per vendor: NVIDIA 635196defeab6c97, AMD 78cd51fefcb71b33); the pixels equal a CPU model; no host
  allocations on the drawing thread once warm. `--bench`: the parts per draw, allocations, and the floors above.

## Full bench (all scenes, alternating, --scale 2, uncapped; before = origin/main 0.1.628 build, after = this branch)

Lane A: `--any360_cpu_affinity=0x0F00`, lock `-Cores 0x0F00`; 5 rounds, 10 for msaa, exports, xma, xdk and gpu (their
1% lows looked lower after 5; at 10 each is within +-2.5% by mean and median, in opposite directions: xma -2.4% by
mean, +4.6% by median; xdk +0.5% / -1.7%). Lane B: `--gpu Radeon --any360_cpu_affinity=0x5000`; 5 rounds, 10 for msaa and hdr. Tables:
`fullbench-A.md`, `fullbench-B.md` (mean and median of runs); JSON per run in `fullbench-A/`, `fullbench-B/`.

Lows: city, jobs, kernel, load, records, stream, xdk and xma draw the same frame. Pooled (45 runs a variant on lane A),
the 1% low's median is 474 -> 491 FPS (+3.7%) and the 10% low's 515 -> 527 (+2.4%). On lane B (40 runs) the 1% low's
mean is 96.9 -> 96.9 FPS (each side 59-131: lane B's 1% lows are the GPU-bound frame's spikes, +-30% from run to
run). Private memory: -12 to -14 MB on every scene (the tasks' smaller jobs).

`reference-B-0xC000/`: the first lane B numbers, on one physical core with SMT (0xC000), kept as reference only.
