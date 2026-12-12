# 2026-12-10: command recording and submission (gpu-functions.md row 2): limit proof

**Function:** `VulkanRenderer::RecordJob` (the recording threads), `VulkanRenderer::Submit` (the submitting thread),
and what the renderer's `submit` counter times on the renderer thread: each draw's hand-off to the recording threads
(inside `Draw`) and `Flush`. Any360 0.1.628 (ede8ba5) before; branch gpu-fn-submit after.

**Verdict:** 100x is not reachable. Recording and submission sit within 1.1-2x of the driver's own floor for the same
calls. The renderer thread's hand-off is 59-64 ns a draw with diagnostics on and ~45 off, of which ~29 are its own
work against a floor of ~22 (the recording threads' wake, `MarkWritten` of row 5, the 256-byte copy); the 7 ns
between them are itemised below. 100x would be 0.6 ns a draw, below the wake alone.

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
| hand-off on the renderer thread (timer on) | 67.1-69.2 -> 66.6-67.0 ns | 68.6-79.6 -> 68.8-76.7 ns | the job's bytes: zeroing and copying 768 B costs 14.7 ns (before); a 256 B core moved to another core is bounded by a few ns (4 cache lines) | own work ~29 ns (diagnostics off) vs a ~22 ns floor: 1.3x, itemised below |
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
  cores' transfer bandwidth. 100x of the hand-off is 0.6 ns: below that bound for any design that records on other threads,
  and the alternative, recording on the renderer thread, costs the driver's 127-155 ns a draw there. The rest is
  the wake, `GrowDrawn`/`MarkWritten` (row 5, owned with `Draw` by opt1) and a few L1 loads, item by item below; the
  diagnostics timers (15 ns of the hand-off) cost one load and a branch when diagnostics are off.
- Fence wait: the GPU's own time (lane B city: GPU 99.9%); no CPU change shortens it.

## Hand-off: limit model, item by item

Measured on lane A (gfx_submit_tests --bench, 2 recording threads, 2500 draws a frame): one rdtsc pair around one
item per run (`ANY360_SPLIT_PART`, instrumentation not committed), net of an empty pair (7.5 ns), 3+ runs an item.
Static side: the clang-cl RelWithDebInfo object of `renderer.cpp` (`llvm-objdump -d -r`, Draw's block between the
`submit` timer's two `rdtsc`). The draw is the common one: render pass kept open, one colour target and a depth
target, recording threads on.

| item | ns a draw | instructions, cache lines, atomics (common path) | needed? |
|---|---|---|---|
| `submit` timer, start | 7.5 (diagnostics on); a byte test off | 1 relaxed load of `g_diagnostics` (plain `movzbl`, kept on the stack for the stop), `rdtsc` | only with diagnostics: off, it is one load and a branch |
| `Record()` | 16-20 measured, ~2 by its code | out of line: 7 pushes/pops, 3 loads on 3 lines of the renderer (`current_` +0x3a20, `piece_open_`/`current_piece_` +0x46c0, `batch_open_` +0x8430), 2 branches; no stores but the pushes, no atomics | yes (the open command buffer). The other 14-18 ns are not its code: see below |
| render pass key | ~1 | per target: `target()` picks one of 3 images by 2 `cmov` (lines +0x40 and +0x140 of the Surface), then the view (+0x10 of the image picked); 7 stores to the stack | yes (pass kept open across draws) |
| `GrowDrawn` x5 (`MarkWritten`) | 13-14 | per target present: `written`/`drawn` min/max (Surface line +0x80, +0xc0), `StaleRows` check (+0xf0, +0x148); `MarkWritten` out of line: version, writer and the surface's own rows filled (3 x rows x 8 B: a 720-row target at --scale 2 is 45 rows, ~17 lines a target), plus, for a depth target, a walk of all surfaces | row 5 (opt1, "Bench opt 1: texture re-uploads under the write watch"); not this row's to cut |
| layouts + pass check | 3.5 | 5 target layout loads (lines already hot from the key), `key != rendering_key_` (56 B compare against one line of the renderer) | yes |
| checkpoints | 0 | `set_checkpoint_ != nullptr`, one load | yes (ANY360_GPU_CHECKPOINTS) |
| job queued | 2.6 | `jobs.emplace_back`: capacity test, a 256 B `memcpy` call (4 lines read from the stack, 4 written into the task's list), bindings: one `push_back` (8 B) per view and sampler | yes: the floor of moving the core |
| chunk dispatch | 7.9 | every 128 draws: `open_task_->done = false` (`xchg`: a full barrier), the record mutex (2 locked operations, 6.3-6.6 ns uncontended), `notify_one` when a thread is idle; 1.54-1.64 us a chunk | yes: the wake |
| `submit` timer, stop | 7.7 (diagnostics on); a byte test off | `rdtsc`, cycles to ns in doubles, one add into `stats_` (+0x8610) | only with diagnostics |
| **sum** | **59-64** (diagnostics on), **~45** off | 0 locked operations a draw; 4 a chunk (0.03 a draw); one wake a chunk at most | |

`Record()`'s 16-20 ns. Its code is three loads on lines every draw touches (the renderer's own fields; at most L2
hits after the rest of `Draw`), well under 4 ns. What its pair measures in addition is the `rdtsc` itself not
waiting for the work issued before it: the job's fill (dozens of loads from the draw's registers, shaders and texture
sets, up to 768 B of stores) is still in flight when the first stamp is taken, so the first item timed after it absorbs it.
An empty pair at the same place reads 27-37 ns with diagnostics off for that reason. It belongs to the job's fill,
before the hand-off, not to the hand-off. Not zeroing the 512 B of texture handles (they are only ever read up to
their counts) was measured: hand-off 78.3-86.2 ns vs 78.3-80.4 ns (3 pairs, lane A, 2 threads), no change; the
fill waits on its loads, not on its stores. The change was reverted (no measured gain).

Floor and gap. With diagnostics off, the hand-off is ~45 ns a draw, of which ~16 are the fill's tail above, so ~29 ns
are the hand-off's own. Its floor, for any design that records on other threads and keeps the EDRAM bookkeeping:

- the wake: 1.5-1.8 us a chunk of 128 when a thread sleeps (standalone bench `handoff_floor`, same design, 2 and 4
  consumers: lane A 12-14.6 ns a draw, lane B 22.8-24.2 ns); the renderer's 7.9 ns on lane A is under it because a
  thread that is still busy takes the next chunk with no wake. Waking less often means larger chunks (fewer threads
  busy at the end of a pass) or threads that spin (CPU time, which the efficiency rule counts): neither is a gain.
- `MarkWritten`: 13-14 ns (row 5, opt1, not re-derived here).
- the core's copy: 256 B, 4 lines, ~1 ns on the same core (the standalone append: 7.2-7.4 ns raw, ~0 net).

Floor ~22 ns (lane A) against ~29 ns measured: the 7 ns between them are the render pass key (1), the layouts and the
pass check (3.5) and the queue's capacity tests and bindings (1.6), each a handful of loads on lines already in L1,
none an atomic. What could still go: `done = false` as a relaxed store instead of `xchg` (once a chunk, ~0.15 ns a
draw: below what the bench can see, so not changed), the 256 B `memcpy` call inlined (inside the 2.6 ns of the queue).
Neither is a measurable gain.

Against opt1's Draw accounting (gfx_draw_bench, NVIDIA, flat scene, timers off: inline `RecordJob` ~107 ns of
Draw's 437). That is different work, not the same work measured differently. Inline (no recording threads), Draw calls
`RecordJob` itself: the vkCmd calls go into the driver on the renderer thread. With recording threads, those calls run
on the threads (here 208 ns a draw on lane A for 10.7 calls a draw, 151-155 ns for the driver alone on the raw
replay), and the renderer thread pays the hand-off instead (~45 ns with diagnostics off). opt1's 107 ns comes to ~10 ns
a vkCmd call, the same rate as here, for a flat scene that changes fewer states a draw (about 5 calls by that rate;
its count not taken here). `Record()` (16-18 ns as timed) is only the open command buffer's lookup; it is in both
paths and is not `RecordJob`.

## Changes in this branch (generic, no title tuning)

- Recording threads take a 256-byte core of each draw (`DrawJobCore`) and only the texture handles it has
  (`RecordTask::bindings`) instead of the 768-byte `DrawJob`; texture sets are made in place (the per-draw copy of
  the job on textured draws is gone). Draw itself is unchanged.
- `RendererStats` splits `submit` into its parts; the bench JSON reports them (`ms.submit_parts`).
- `gfx_submit_tests` (ctest, run by layer\sys\test.ps1 and under the validation layer on each GPU): the command
  stream each draw sees (state at each draw, render passes, barriers; secondaries spliced in where they execute,
  handles numbered by first use) is the same with 0, 2 and 4 recording threads and equals the stream pinned before
  the change (per vendor: NVIDIA 635196defeab6c97, AMD 78cd51fefcb71b33); the pixels equal a CPU model; no host
  allocations on the drawing thread once warm. The split itself: textured draws (16 textures, two sampler states)
  in runs between untextured ones, so binding indices skip draws with none, give the CPU model's pixels with 0, 2
  and 4 threads, and the core stays within 256 B. `--bench`: the parts per draw, allocations, and the floors above.

## Merged with row 6 (d54cb069, gpu-rthread-memmove)

Row 6 landed on main first with the same aim: the job made unset, its head zeroed, and `CopyTo` handing over the
head plus the used handles into a 768-byte job in the task. Merged here: the task holds the 256-byte `DrawJobCore`
and the handles in `RecordTask::bindings` (this branch), and `DrawJob` keeps row 6's unset construction, `Clear()`
now zeroing the core. This branch's own no-zero commit and its revert were dropped in the rebase (same change,
measured neutral here: hand-off 78-86 vs 78-80 ns/draw; row 6 measured gpu +3.4%, city -0.3%).

## Full bench (all scenes, alternating, --scale 2, uncapped, `-Lane AB`; before = origin/main 89085cc build, after = this branch)

Both lanes in one lock per round (builds suspended), before/after order alternating by round. Lane A:
`--any360_cpu_affinity=0x0F00`; 5 rounds, 10 for hdr, records, load and xdk (their lows were 2-4% lower after 5).
Lane B: `--gpu Radeon --any360_cpu_affinity=0x5000`; 5 rounds. Tables: `fullbench-A.md`, `fullbench-B.md` (mean and
median of runs, 1% low per run); JSON per run in `fullbench-A/`, `fullbench-B/`. The after build still had the no-zero
line (555a849c), reverted as neutral since; the rest is the code that lands.

Lane A: avg FPS +0.5 to +6.3% on 10 of 13 scenes, the rest within -0.9%; the submit-heavy scenes gain most (city +6.3%,
jobs +3.0%, kernel +2.8%, gpu +2.5%). Lows, 10 rounds on the four flagged scenes: by median every 1% and 10% low is
within -2.7..+1.9% (hdr -1.1% / -1.1%, xdk -1.0% / -2.7%); by mean hdr's 1% low reads -8.9%, carried by rounds 8-10,
where both sides had outlier runs (after 276/242/332, before 476/334/465; load before 362/374/369 in the same rounds).
Pooled over the four scenes (40 runs a variant) the 1% low is 500.0 -> 498.7 FPS by mean, 535.5 -> 540.5 by median;
over all 13 scenes x 5 rounds (65 runs), 447.2 -> 454.8 by mean, 504.4 -> 510.5 by median. No low moves outside the
run-to-run spread (single 1% lows range 240-600 FPS within one scene). Lane B (GPU-bound, 96-100% GPU): every scene's
avg FPS within +-1.3%, 1% lows within -1.6..+1.6% by mean (exports -3.8% by median, +-0.6% by mean: its 1% lows spread
72-77), pooled 113.0 -> 113.0. CPU% within +-3% on both lanes; GPU% unchanged. Private memory: -8 to -17 MB on every
scene on both lanes (the tasks' 256 B jobs).

`reference-B-0xC000/`: the first lane B numbers, on one physical core with SMT (0xC000), kept as reference only.
