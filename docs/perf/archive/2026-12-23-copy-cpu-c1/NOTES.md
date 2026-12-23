# 2026-12-23: C1, the CPU side of VulkanRenderer::Copy (resolves on the CPU path)

Branch `copy-cpu-c1`, on `g7-query-wip` (eb3c0d3e). No timed run yet: GPUs and the timing lanes were reserved.
Correctness checked off the GPU only (`gfx_resolve_cpu_tests`, `gfx_write_back_tests`, `gfx_texture_load_tests`).

## Where Copy's CPU time went (Fable II, 0.1.1116 diag profile, 60 s, lot G)

Innermost-frame host time (kernel waits not counted): Copy 15.5 s, WriteGroup<1> 2.7 s, TiledOffset2D 2.7 s,
ClearColourOverDepth 2.1 s, WriteBackTiled 1.2 s, MemoryChanged 0.8 s, SwapElement 0.7 s.

CPU-path resolves in the whole log (`resolves by path`): 8_8_8_8 -> k_8 1120x720 (5538), 8_8_8_8 -> k_1_5_5_5 with
red/blue swap at 256, 128, 64 and 32 square (2725 each), small k_8 (54). Ranked:

1. Copy's own 15.5 s is the per-texel float conversion inlined in Copy (`unorm_convert`): four components to float,
   bias, clamp, floor, for one output byte, plus an out-of-line TiledOffset2D per texel (most of TiledOffset2D's
   2.7 s). k_8 1120x720 is 806,400 texels a frame.
2. SwapElement's 0.7 s: k_1_5_5_5 (8-in-16 per texel) and its 32-bit pair pass, another TiledOffset2D per 2 texels.
3. The waits: every CPU-path resolve does Flush + WaitIdle and a one-time submit that waits (the log: resolves 10 ms
   of the renderer's 17 ms frame, GPU resolves 0.87 ms). Not in the profile's CPU figures. G7 moves k_8 to the GPU
   (R8_UNORM); k_1_5_5_5 stays on the CPU path, four waits a frame where it runs.
4. WriteGroup<1> / WriteBackTiled: depth write-backs (FinishWriteBacks on the completion thread), already SIMD
   (DepthWords4); volume, queued by WriteBackResolvesUnder. Not changed here.
5. ClearColourOverDepth 2.1 s: walks every surface per colour clear, two vectors allocated per overlapping surface,
   and a quadratic std::find over the rows taken whole.

The G7 replay's "targets 2050 ms" (Bowerstone, 14 frames): Draw's `ns_draw_targets` interval (renderer.cpp, from the
setup mark to the targets mark) contains GetPipeline, and the same run reports 2029.6 ms creating pipelines: almost all
of it is pipeline creation on a cold run, not Copy.

The depth write-backs (WriteGroup<1>) are queued from three places: a texture read over a stale resolve kept on the
GPU (TextureCache's before-read hook, late reads), WriteBackResolved, and WriteBackResolvesUnder in Copy's CPU branch
(an older GPU resolve under a CPU resolve's destination). Which one Fable II hits is not known without a run; if it
is the last, G7's GPU k_8 path removes it with the k_8 CPU resolve.

CPU ResolveDepth is unreachable: `depth_on_gpu` takes exactly the four formats it accepts. ConvertGroups<1,0,1> is
the index-buffer conversion (guest_indices.cpp, SSSE3 already): no cheap win seen.

## Changes

- `resolve_cpu.h/.cpp`: Copy's conversion and tiling moved out of the renderer into `CpuResolveToGuest`, the old
  code kept as `CpuResolveToGuestReference` (as of 0.1.1116; a thread cap added: rectangles wider than their pitch
  made the 8-thread copy's result depend on the threads).
  - Converted two destination rows at a time into a scratch the renderer keeps (two rows, no per-call vector),
    written with WriteBackTiled (4/8-byte elements: one table a row, spans unrolled, SSSE3 byte order) or the new
    WriteTiledSmall (1/2-byte: one TiledOffset2D a 32-element tile column, 8 elements a copy).
  - One sample of 8-bit components to k_8 / k_1_5_5_5 / k_2_10_10_10 / k_16_16_16_16: a 256-entry table per component
    built with the same float expression per call (exact by construction, checked for every byte and bias), from
    1,024 texels up (Fable II's 8x8..16x16 k_8 resolves keep the per-texel conversion; the bench times 8x8-64x64).
  - 32-bit copies as they are: straight from the read-back through WriteBackTiled, no threads started a call.
  - A rectangle reaching past its pitch or past guest memory goes through the reference (1 thread).
- `WriteBackTiled` k_8: WriteTiledSmall (was one TiledOffset2D per 8 bytes).
- ClearColourOverDepth: its run and rectangle vectors kept across surfaces; the whole-row lookup sorted once and
  binary-searched (was std::find per row). Needs the GPU suite (gfx_render_tests) before it counts as checked.

## Timed: C1 (lane AB, stack 8153ea53) and C1b (lot C cores, Invoke-Unlocked)

`gfx_resolve_cpu_tests --bench`, best of 5 alternated runs, us a call; reference = the 0.1.1116 code. Raw:
bench-c1.txt, bench-c1b.txt. Allocations a call: the reference 13-14 (thread starts, a 3.2-3.7 MB vector on the
averaged and 10-bit paths) where it allocates; C1 and C1b 0.

| case | reference | C1 | x | C1b | x |
|---|---:|---:|---:|---:|---:|
| 8888->k_8 1120x720 | 9427 | 381.5 | 24.7 | 376.2 | 23.7 |
| 8888->k_8 8x8 | 0.8 | 0.8 | 0.92 | 0.2 | 3.1 |
| 8888->k_8 16x16 | 2.8 | 3.0 | 0.94 | 0.7 | 3.8 |
| 8888->k_8 64x64 | 46.1 | 3.4 | 13.4 | 3.3 | 13.6 |
| 8888->k_1_5_5_5 swap 256x256 | 1204 | 124.0 | 9.7 | 136.7 | 8.4 |
| 8888->k_1_5_5_5 swap 32x32 | 18.2 | 3.3 | 5.6 | 3.4 | 5.2 |
| 8888->k_8_8_8_8 1280x720 | 530-962 | 101.1 | 5.2 | 103.9 | 9.0 |
| 8888->k_8_8_8_8 swap 1280x720 | 5413 | 2838.5 | 1.91 | 499.3 | 11.1 |
| 8888->k_8_8_8_8 2x avg 1120x720 | 5922 | 7991.1 | 0.74 | 153.7 | 39.2 |
| 8888->k_8 2x avg 1120x720 | 10608 | 11389.6 | 0.93 | 2235.8 | 4.6 |
| 8888->k_2_10_10_10 1280x720 | 13182 | 1301.4 | 10.1 | 1305.6 | 10.0 |
| half->k_16_16_16_16_F bias 1280x720 | 19815 | 16421.0 | 1.21 | 16805.3 | 1.14 |
| half->k_8_8_8_8 1280x720 | 16857 | 13132.2 | 1.28 | 12884.9 | 1.27 |
| 1010102->k_8_8_8_8 1280x720 | 8372 | 7617.3 | 1.10 | 1077.6 | 8.3 |
| snorm16->k_16_16_16_16 1280x720 | 27353 | 23874.5 | 1.15 | 23758.7 | 1.11 |

The reference column is C1's run (C1b's own reference runs within 5%, the 1280x720 copy 530 vs 931 us: its 8
threads on lane AB's cores against lot C's 4). Waits are in neither.

C1b, for the four cases under 1x and the swap:
- k_8 (any sample count, below the byte table's 1,024 texels or with 2+ samples): the one component it keeps
  converted, not four.
- 8-bit targets averaged (2x/4x, scale 1 or 2): integer sums a row at a time ((a + b + 1) >> 1 for two samples in
  consecutive rows, which the compiler vectorizes), then the bias per texel or the swap per row.
- 8-bit targets copied with the swap: a row's memcpy and the swap.
- 10-bit targets to k_8_8_8_8, one sample, from 4,096 texels: tables of 1,024 and 4 bytes built with the
  reference's expression.
No worker threads: every case is at 1.1x or more single-threaded. Bit-exact: the random and every-byte checks pass;
mutations (2-sample rounding, k_8 scale, 10-bit table divisor, swap inverted) fail 10-195 of the 2,500 random cases.
The bench ran with `Invoke-Unlocked -Lot C` (`Invoke-WithMachineLock` takes no -Lot C).
Lowest margins left: half and snorm16 sources (1.11-1.27x), per-texel float conversion.
## Tests (untimed, CPU only)

`gfx_resolve_cpu_tests` (new, in ctest): 2,500 random resolves over every host/destination pair, 1/2/4 samples,
scale 1 and 2, biases, swaps, 8 byte orders, pitches narrower than the rectangle, bases near the end of memory;
every byte value at every bias -32..31 through the unorm formats; the tile split and memory bound against
TiledOffset2D for 1-8 byte elements; WriteTiledSmall against an element-by-element model; 0 allocations a call
with the scratch grown. All pass; a mutation of the table's rounding (0.5 -> 0.4) fails 227 of 2,500.
`gfx_write_back_tests` 3,396 checks pass; `gfx_texture_load_tests` pass.

## To run when the lanes are free

    . F:\Crackdown\tools\machine-lock.ps1
    Invoke-WithMachineLock -Lane AB -Name 'copy-c1 bench' -ScriptBlock {
      F:\Any360\any360-fn-copy\out\copy-c1\gfx\gfx_resolve_cpu_tests.exe --bench }
    (reference vs new: us a call, allocations and bytes a call, Fable II's shapes; plus
     out\copy-c1\gfx\gfx_write_back_tests.exe --bench for the depth write-back)

then the GPU suite (`layer\sys\test.ps1 -Gpus NVIDIA,Radeon`) and a Fable II A/B.

## Open

- k_1_5_5_5 on the GPU (A1R5G5B5 with the swap) would remove Fable II's remaining CPU-path waits.
- TextureCache::MemoryChanged walks every texture per call (an index by address would make it a lookup).

## Final bench (lane AB, after the full suite)

`bench-c1b-laneAB.txt`: every case 1.10x or better against the reference, 0 allocations a call (the reference does
13-14, with 3.2-3.7 MB on the averaged and 10-bit paths). Lowest margins: snorm16 1.10x, half to
k_16_16_16_16_FLOAT 1.14x, half to k_8_8_8_8 1.28x (per-texel float conversions left). Full suite on the stack
(G7, C1, C2, R1, C1b on 0.1.1126): 108/108, 0 validation messages on NVIDIA and Radeon.
