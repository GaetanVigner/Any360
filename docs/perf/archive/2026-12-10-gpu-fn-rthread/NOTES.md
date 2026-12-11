# Renderer-thread hand-off: rows #3, #6, #8 of docs/perf/gpu-functions.md

Before: Any360 0.1.628 (ede8ba5). After: main with gpu-fn-packets' dirty-word summary (596c476) and opt2's memexport
skip (65b5187), which own the code changes for #8 and #3. This archive holds the naming, the limit proofs, the
ctest/micro-bench added with them, and the A/B data. Machine: Ryzen 7 7800X3D, RTX 5070 Ti (lane A), Radeon iGPU
(lane B). Bench: `any360_bench --bench v2 --scale 2`, uncapped, variants alternating.

## What each row was

- **#3 SRW lock release on the renderer thread**: `VulkanRenderer::LandMemExports` (renderer.cpp:6480 at ede8ba5),
  called from `Draw` (:3240) on every indexed draw: it took `done_mutex_` and scanned the in-flight batches for an
  overlapping memexport range, also when no batch held any. Fixed by 65b5187 (a counter of unlanded batches, read
  with one acquire load).
- **#6 memmove on the renderer thread**: mostly `memcmp`/`memmove` inside `Draw` (constant compare at :3030, job
  push_back at :3520); the AsyncRenderer shadow copy is 0.5%. Handed to opt1 under row #1 (the Draw path).
- **#8 register hand-over**: `AsyncRenderer::SendRegisters`/`Execute`/`Run`. About 2/3 of SendRegisters was two
  41-word dirty scans plus a 20 KB stack run table (`__chkstk`). Fixed by 596c476 (summary word of dirty words,
  run table moved to a member).

## Added here

- `gfx_cp_tests` AsyncRegisterFile: the same LCG register stream direct vs through a 16 KB (wrapping) AsyncRenderer
  queue; FNV hash of the whole register file at every Draw/Copy/Swap must match (random Type0 runs, a write across a
  64-block word boundary, 1100-register runs, MMIO writes, the last block 0x5000). Dropping the run carry of a
  boundary-crossing run fails it.
- `gfx_rthread_bench [producer_cpu worker_cpu [seconds]]`: hand-off per draw at 1-16 dirty blocks (producer direct
  vs async, worker busy time, queue bytes), one cache line to the other core, a 1 MB SPSC ring copied in and out
  (64-1024 B), mutex + empty scan vs an acquire load.
- `any360_bench` JSON: `queue_bytes` per frame (bytes through the AsyncRenderer queue).
- A SendRegisters rewrite (runs written straight into the queue, no run table) was measured against 596c476 and
  dropped: same hand-off at 1-4 blocks (49-57 ns both), only 16 blocks faster (110 -> 97 ns), full bench within
  noise with stream's lows -3% (`rewrite-vs-owners/`).

## Results per function (city, lane A, in situ)

| row | before (ede8ba5) | after (596c476 + 65b5187) | speedup | verdict |
|---|---|---|---|---|
| #3 | SRW on the renderer thread 12.9% of 1.797 ms = 0.233 ms a frame (93 ns a draw) | 0.18% of 1.525 ms = 0.0027 ms (1.1 ns a draw) | 85x in situ; micro 6.6 ns lock+scan vs 0.124 ns acquire load = 53x | at limit |
| #6 | 0.18-0.20 ms | moved to row #1 (opt1) | - | handed over |
| #8 | SendRegisters+Execute+Run 2.1% x 3.16 cpus / 553 FPS = 0.120 ms (48 ns a draw) | 1.21% x 3.23 / 637 = 0.061 ms (24.5 ns a draw) | 1.96x | at limit |

Profiles: `prof-city-before-ede8ba5.txt`, `prof-city-after-owners.txt` (attached by name before cpu_profile -Pid existed; both show 3.2 processors in use, more than the 2-core lane B jobs can use, so both are the lane-A process). Micro, producer hand-off at 1 block on
lane A (cores 8/10): 75 ns at ede8ba5, 49 ns after 596c476.

## Limit proofs

**#8.** A draw's register state has to cross from the PM4 thread to the renderer thread. In situ the queue carries
561,864 B a frame on city for 2,509 draws = 224 B a draw. The bound is the largest of:
- bytes / bandwidth: 224 B through an SPSC ring, copied in on one core and out on the other: 7.4 ns (128 B) and
  16.6 ns (256 B) measured on lane A, about 14 ns for 224 B;
- one cache line to the other core: 19 ns (half a round trip), paid once per announce batch (2 KB), < 2 ns a draw;
- the minimal atomic hand-off: one release store of `published_` per batch, under 1 ns a draw.
Floor about 14 ns a draw; measured 24.5 ns (both threads, the worker applying the registers to its shadow
included), 1.75x the floor. 100x of 48 ns would be 0.48 ns a draw, less than writing 224 B to L1 (about 7 cycles,
1.4 ns at 5 GHz) and 30x under the copy floor. Going further needs fewer bytes a draw (a "constant blocks written
since the last draw" signal, offered to opt1 for row #1), not a faster hand-off.

**#3.** A draw must know whether a pending memexport overlaps its inputs. With no batch holding memexports the minimum
is one acquire load of a counter that only changes at Flush and completion: an L1 hit, 0.124 ns measured; 65b5187
does exactly that. The remaining 0.18% of the thread (1.1 ns a draw) is at the profiler's resolution and includes the
thread's other SRW users. With exports in flight the lock is taken, which correctness requires.

## Data

- `lane-A/`, `lane-B/`, `small-0x5000/`, `ab-summary.md`, `ab-a3k-summary.md`, `small-0x5000-summary.md`: the first
  A/B, ede8ba5 vs this branch's own versions of the same two mechanisms (summary word + skip counter). Lane A: FPS
  +4 to +17% on every scene, every 10% low up; 1% lows up or flat (xma 0.958 at 1200 frames, 1.119 at 10 x 3000).
  Lane B reference (CPU 0xC000) flat except exports +7.6%. Small profile (0x5000) flat, exports +4-7%, 1% lows
  noisy both ways at 1200 frames. Screenshots byte-identical on all 13 scenes; checks pass except exports-stream on
  both variants (its expected file is 12 frames). These gains belong to 596c476/65b5187, measured by their owners.
- `rewrite-vs-owners/`: the dropped SendRegisters rewrite vs main with the two owner commits (lane A, 5 x 3000
  frames, screenshots identical on all 13 scenes).
