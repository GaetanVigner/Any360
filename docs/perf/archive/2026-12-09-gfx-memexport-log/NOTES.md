# 2026-12-09: memexport without a GPU wait per export

**Change:** memexport compute dispatches (no rasterization, a bounded number of store sites) log their stores (dword
address, value, mask) into a log buffer. Once their batch has run, the completion thread writes the masked stores
into guest memory. Nothing is uploaded or read back for the declared stream, and the CPU waits only when it reads an
exported range before that batch is done (a texture, DMA indices, an upload that is not staged). A staged upload over
a range whose logs have not landed yet is followed on the GPU by those logs written again (an apply compute pass,
`atomicAnd`/`atomicOr` of the masked words), so the upload does not undo them. Rasterized exports, unbounded
shaders (loops, calls, backward jumps) and logs over 8 MB keep the synchronous path (Flush + wait, changed words
only, 9c6f0d3).

**Build measured:** Any360 0.1.595 (81fd011, ss-resolve on main). Baseline: `2026-12-07-bench-v2-exports-baseline`
(0.1.578, synchronous path; the renderer otherwise unchanged for these scenes).

**Conditions:** `--scale 2`, uncapped, as the baseline. Lane a is `--any360_cpu_affinity=0xFF --gpu NVIDIA`, lane
small is `--any360_cpu_affinity=0x3 --gpu Radeon`. 600 frames (120 of warm-up), 5 runs for exports, 3 for
exports-stream (the baseline's stream runs had 20 frames: it ran at under 1 FPS). Medians in `summary.txt`.

## exports (125 memexports a frame)

| Lane | FPS before | FPS after | Median frame | 10% low | 1% low | CPU % | GPU % | Batches a frame | Waits a frame | Host allocations a frame |
|---|---|---|---|---|---|---|---|---|---|---|
| a | 60.3 | 184.7 | 16.23 -> 5.38 ms | 56.3 -> 180.3 | 50.6 -> 160.2 | 178 -> 198 | 29 -> 44 | 126 -> 2 | 125 -> 0 | 1587 (1.5 MB) -> 899 (0.1 MB) |
| small | 40.3 | 80.2 | 24.44 -> 12.27 ms | 38.5 -> 76.5 | 30.5 -> 67.4 | 139 -> 132 | 54 -> 68 | 126 -> 2 | 125 -> 0 | 1650 (1.6 MB) -> 1008 (0.4 MB) |

## exports-stream (130 memexports a frame into a 32 MB declared stream)

| Lane | FPS before | FPS after | Median frame | 10% low | 1% low | CPU % | GPU % | Host allocations a frame |
|---|---|---|---|---|---|---|---|---|
| a | 0.72 | 254.1 | 1383.5 -> 3.92 ms | 0.70 -> 244.7 | 0.67 -> 217.0 | 176 -> 218 | 24 -> 39 | 8154 (5222 MB) -> 553 (0.0 MB) |
| small | 0.46 | 89.5 | 2185.1 -> 11.15 ms | 0.43 -> 85.4 | 0.42 -> 81.8 | 157 -> 131 | 38 -> 73 | 10562 (5576 MB) -> 635 (0.3 MB) |

Every run: 0 wrong elements in every case, guard words kept (the CPU's writes beside the exports are not undone).

## Split/Second race capture (`gfx_replay --bench`, NVIDIA, 5 swaps)

| | Before (0.1.576 path) | After |
|---|---|---|
| GPU a frame running batches | 578.8 ms | 276.0 ms |
| Copying guest memory a frame | 321.0 ms, 8420.6 MB | 47.8 ms, 388.9 MB |
| Running the 30 kicks | 4067.7 ms | 1185.7 ms |
| Memexports | 162 a pass, all synchronous | 120 logged (2.93 M stores), 0 waits for them; 42 rasterized or unbounded stay synchronous |

`race_bench_before.txt`, `race_bench_after.txt`. The race's remaining time is its MSAA resolves (182 ms a frame) and
the 42 synchronous exports, not the logged ones.

## Exactness

8 captures replayed before and after, every swap pixel-identical: Call of Duty: Black Ops ref_black, ref_debris,
ref_lamp, ref_spawn3; Test Drive Unlimited drive; The Simpsons street; Mirror's Edge elev_s1_multi (12 swaps);
Split/Second ss_race (5 swaps, `ss_race_before_after.png`). No Crackdown capture exists; Crackdown was not
rechecked in game.

Unit tests (gfx_render_tests, NVIDIA and Radeon, validation on, 0 messages): the logged export lands at its batch's
fence, a texture read over it waits once, a CPU write beside it is kept, and a staged upload over an export still in
flight is followed by the export written again on the GPU (video memory and guest memory both right, no wait).
