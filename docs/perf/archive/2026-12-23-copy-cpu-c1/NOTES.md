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
