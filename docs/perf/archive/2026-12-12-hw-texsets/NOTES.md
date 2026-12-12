# 2026-12-12: texture sets kept across batches (workstream 3: per-draw binding cost)

**Question.** Draws cost 470-710 ns against a ~55 ns floor. `2026-12-11-hw-bind-models` measured the binding models:
binding a cached texture set costs what a bindless heap with pushed indices costs (lane A 62-64 vs 58-61 ns a draw),
and push descriptors and descriptor buffers cost more. A heap only gains where the renderer *makes* sets. The
recording threads made 146-1042 sets a frame on the reference captures, at 0.8-2.8 us each (lane A city: 1040 ns a
set, 16.5 of 69.7 ms recording-thread time, ~24%). Most of them were made again only because each batch started with
an empty set cache.

**Change.** Each recording thread keeps its texture sets (by layout, views and samplers) across batches, up to 8192.
They are dropped all at once when:
- a texture view is retired (texture eviction, a resolve image replaced): the draw thread hands over the open chunk
  and starts a new view generation, and a recording thread drops its sets before the first task of a newer
  generation, so a set never outlives the views it holds (a freed view's handle may come back for another view);
- they reach the cap (`SetKeptTextureSets`, for tests).
Dropped sets' pools go to the batch being recorded, are reset when its slot is next used, and serve as that slot's
spares. The draw thread's own path (no recording threads) is unchanged: its sets still live one batch. No shader or
translator change; descriptor layouts, pipelines and the command stream per draw are unchanged.

**Not pursued (from 2026-12-11-hw-bind-models).** A bindless heap would only replace set making: with sets kept, the
replays below make 0-78 sets a frame outside Crackdown city, so the heap's ceiling (~55 ns a made set) is 0.004 ms a
frame there. Constants by buffer device address saved 18 ns a draw on lane A only, not on lane B, and move every
constant read to address loads on the GPU-bound lane B: not pursued. Push descriptors and VK_EXT_descriptor_buffer
were slower than cached sets on both GPUs: dropped.

## Sets made a frame (replays, `gfx_replay --threads 2 --repeat 3`, the last pass; raw in replays_{before,after}_{A,B}.txt)

| capture | lane A before -> after | lane B before -> after | flushes a pass (after) |
|---|---|---|---|
| Crackdown city | 586.7 -> 419.0 | 585.5 -> 447.7 | 42 |
| CoD BO ref_lamp | 251.0 -> 78.0 | 251.5 -> 78.0 | 0 |
| TDU drive | 1042 -> 10 | 1043 -> 15 | 0 |
| The Simpsons street | 147.5 -> 0 | 148.0 -> 2 | 0 |
| Split/Second race | 899.4 -> 61.6 | 851.6 -> 64.4 | 0 |

Lookups are unchanged (city 63837, Split/Second 10004 ...); every replay: 0 failed draws. City's sets are dropped 42
times a pass by its resolve images being replaced (view generations); its remaining 419-448 sets a frame are made
again after those drops.

## Tests

- `gfx_submit_tests` (NVIDIA and Radeon, quick_tests.txt): the pinned command stream hash is unchanged on both
  (635196defeab6c97, 78cd51fefcb71b33) with 0, 2 and 4 threads; new kept-set check: 12 cycles of textured draws with
  every texture evicted after each cycle (`EvictTextures`, the views freed and their handles free for later views),
  0 pixels wrong with 0, 2, 4 threads and with 2 threads keeping at most 16 sets (dropped within a batch: 103-105
  flushes); the threads drop their sets after each eviction (22 with 2 threads, 44 with 4).
- `gfx_resource_tests`: 0 failing checks on both GPUs.
- Whole suite (`layer\sys\test.ps1 -Gpus NVIDIA,Radeon`) on the branch before the rebase (d74879c4): exit 0, 1164
  lines, no FAILED or Build failed, 42 GPU tests with 0 validation messages. Again after the rebase onto gpu-fn-submit
  on main (0.1.716, suite-0.1.716.txt): exit 0, 1208 lines, no FAILED or Build failed, 44 with 0 validation messages,
  stream hash 635196defeab6c97 unchanged, kept-set checks 0 pixels wrong.

## Full bench (all 13 scenes, bench v2, --scale 2, uncapped, `-Lane AB`, 5 rounds, before/after alternating by round)

Before = 37f74d01 (the counters only), after = d74879c4, both built from this worktree (`out\ab-before`,
`out\ab-after`). Lane A: `--any360_cpu_affinity=0x0F00`; lane B: `--gpu Radeon --any360_cpu_affinity=0x5000`. Tables
(mean and median of runs): fullbench-A.md, fullbench-B.md; JSON per run in fullbench-A/, fullbench-B/; pooled paired
ratios with a sign test: fullbench-pooled.txt.

The bench scenes look up ~2480-2780 texture sets a frame but made only 26-58 of them a frame before (the scenes'
draws reuse few texture combinations); after: 0 a frame and 0 flushes on every scene and lane. The recording
threads' time a frame drops 3-8% (lane A city 0.410 -> 0.399 ms, msaa 0.507 -> 0.484; lane B hdr 0.390 -> 0.360).

| | lane A (RTX 5070 Ti) | lane B (Radeon iGPU, 2 cores) |
|---|---|---|
| avg FPS, 65 paired runs: median after/before | 0.994 (after higher in 30/65, sign test p = 0.62) | 1.000 (42/65, p = 0.025) |
| 10% low | 0.990 (25/65, p = 0.08) | 1.001 (36/65, p = 0.46) |
| 1% low | 0.996 (30/65, p = 0.62) | 0.999 (31/65, p = 0.80) |
| CPU % | within -2.9..+6.1% a scene, no direction | within -1.4..+0.5% |
| GPU % | unchanged (GPU-light lane) | unchanged (96-100%, GPU-bound) |
| private MB | -15 to -30 MB on every scene | -6 to -13 MB on every scene |
| host allocations a frame | unchanged (e.g. city 52.8 -> 53.0) | unchanged (city 40.8 -> 40.8) |

Single scenes on lane A move both ways by up to 5-8% (load -4.0% mean / -8.0% median, stream +5.2%), but city, jobs,
kernel, load, records, stream, xdk and xma run the same draws (2483.8 sets looked up a frame, 32.5 made before) and
spread from -4.0% to +5.2%: run-to-run spread, not the change; pooled, no FPS or low moves (sign tests above). Lane B
is GPU-bound and unchanged. The memory saving is the per-batch pools no longer held by every slot.

## Reading

- The change does what it targets on the titles: sets made a frame drop 14x (Split/Second), 100x (TDU, 1042 -> 10),
  to 0 (The Simpsons); with ~0.8-2.8 us a made set on the recording threads, that is up to ~1-2.5 ms of
  recording-thread time a frame on Split/Second and TDU (2026-12-11 timings). The bench scenes made too few sets for
  the frame rate to show it; they show the memory saving.
- What is left: CoD ref_lamp 78 sets a frame with no flush (combinations each thread sees for the first time:
  its two frames hand chunks to the two threads differently); Crackdown city 419-448 a frame, made again after 42
  flushes a pass, each one a resolve image replaced (`RetireResolveImage`). Dropping only the sets that hold a retired
  view would keep city's other sets; the bench's city scene has no such resolves (0 flushes), so it is not done here.
- A bindless heap would now replace at most the sets still made (0-78 a frame outside city): ~0.004 ms a frame at the
  micro-bench's ~55 ns. Not worth a translator change; buffer device addresses and descriptor buffers stay dropped
  (2026-12-11-hw-bind-models).

**Status:** landed (with gpu-fn-submit's recording threads).
