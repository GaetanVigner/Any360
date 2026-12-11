# gpu-fn-writeback: watched writes (#3) and resolve write-back (#4), 2026-12-10/11

Rows #3 and #4 of docs/perf/gpu-functions.md. Neither reaches 100x. #3 sits on its floor; #4's proof is below, with
what its remaining gap to a memcpy pays for. Machine: Ryzen 7 7800X3D (Zen 4), RTX 5070 Ti (lane A, cores 0x0F00),
the Ryzen's Radeon iGPU (lane B, cores 0x5000).

## What changed

- **#3 watched writes.** `gfx::WatchSpans` (layer/gfx/src/watch_spans.cpp) arms a texture's whole span. The first
  write to any page of it opens the span: 1 fault and 1 VirtualProtect a view, not one a page. The pages the renderer
  arms exactly (vertex buffers copied into VRAM, resolves kept on the GPU) stay per page; the walk stops at them, and
  only they reach `GuestMemoryWritten`/`CpuWrote`. Used by the bench (`GuestSpace::OnFault`) and the titles' host
  (rexglue.cpp `MemoryWritten`), where the runtime unwatches the widened range the callback returns, capped at the
  4 MB block. A write larger than a page, or an exact-range callback, disarms and reports as before. The host's
  "watched writes a frame" line splits them: ranges, spans, exact pages, pages not ours.
- **#4 write-back.** `WriteBackTiled` (layer/gfx/src/vulkan/write_back.cpp) walks row pairs (a 64-byte tiled line
  holds 8 elements of an even and an odd row), writes whole 32-element spans with SSE byte swaps, and converts depth
  4 at a time (unorm24 and float24; denormals fall back to scalar). Its row offsets come from a constant table of
  (x mod 32, y mod 32) plus the row's macro-tile term, instead of 8 out-of-line `TiledOffset2D` calls a row: the
  split is exact (checked against TiledOffset2D for both element sizes, 7 pitches, 200 rows). `WriteBackTiledReference`
  (the first version) is unchanged and stays the bit-exact oracle.
- **Bench mode** (`ANY360_WRITE_BACK_BENCH`): each write-back runs the shipped function, the first version and a
  memcpy of its bytes in one of the 6 orders (each pass first as often as last), and calls 600-699 print their shape
  and each pass's ns.

## Correctness guards

- `gfx_watch_spans_tests`: table tests, and a real section with 3 views and a VEH, 4 threads × 60 rounds of random
  span and exact arms: every written page reaches its consumers, the exact consumer hears only of written pages.
  89,867 checks, 0 failing.
- `gfx_write_back_tests`: every format, tiling, endian and offset at scales 1 and 2, bit-exact against the reference;
  `DepthEdges` (rounding points, NaN, inf, ±0, denormals, float24 clamp, endian 0-3; it caught the first SIMD
  rounding). 3,008 checks, 0 failing. micro-wbab/wbab.cpp also checks main's and the branch's function bit-exact on
  every shape it times.
- Bench scenes: exports 0/0/0/0 and exports-stream 0/0/0 wrong, gpu probes (k_24_8_FLOAT depth resolve included)
  0 wrong, on both lanes before and after. gfx_texture_watch_tests green. The stale-DXT repro named in the brief was
  not identified under that name; the tests above are the guard.
- `layer\sys\test.ps1 -Gpus NVIDIA,Radeon`: layer\sys\test.ps1 -Gpus NVIDIA,Radeon on 600a2589 (built under the title-build mutex, run under -Lane AB): exit 0;
gfx_write_back_tests 3,296 checks and gfx_watch_spans_tests 89,867 checks, 0 failing; every bench scene check ok,
0 validation messages on either GPU (test-600a2589.log).
- In game: Simpsons on 9a20a0f and 48bffe6 (3 launches a side against ede8ba5, lane B): 0 errors, 0 hangs, same
  image, lows equal (10% 19.3/19.2, 1% 14.4/14.4). Watched writes a frame, whole run: base 116, fix 74; gameplay
  1.33-1.53 on both sides, all exact pages. TDU on 48bffe6 against 9f52a85: TDU (TDU session, lane B 0x5000 + Radeon, 720p, one parked 300 s and one drive 240 s launch a side, 600a2589 against
9f52a85; builds of other sessions ran during all 4 launches): PASS on image (parked luma 106.6/106.8, 106.8/106.7)
and errors (0, no hang). Parked: mean 26.2 vs 25.9 FPS, 10% low 19.0 vs 19.0, 1% low 15.9 vs 15.9, MB 2903 vs 2909,
CPU 72 vs 77% of a core (z -3.3), GPU 93 vs 92. Drive: mean 24.1 vs 24.1, lows 17.1/17.1 and 14.4 vs 14.6, CPU 75 vs
76, every z under 1. Watched writes (split counter): over the run 36.8 a frame parked, 47.1 driving; after 185 s
4.8 and 6.2, all exact pages; "not ours" (31-41 a frame over the run) is loading and menus only. The parked CPU rise
is one launch a side under builds: to confirm with more launches and builds paused (see below).

## #4: where a write-back's time goes

### In situ, lane B (shapes-laneB-*/: bench mode, per call)

The gpu scene does 9 write-backs a frame: 4 × 64x64 colour, 2 × 64x64 8-byte colour, 1 × 64x64 float24 depth,
1 × 512x128, 1 × 256x256. city and exports do one 256x256 a frame. Medians per call (ns), before and after the
constant table, against a memcpy of the same bytes:

| shape | before table | after table | memcpy | after, pass run first (cold source) | memcpy run first |
|---|---|---|---|---|---|
| 64x64 colour | 3,500 | 800 | 200 | 1,800 | 1,000 |
| 64x64 8-byte colour | 6,700 | 2,100 | 500 | 3,900 | 2,200 |
| 64x64 float24 depth | 5,300 | 2,000 | 300 | 2,500 | 900 |
| 512x128 colour | 17,900 | 9,400 | 4,600 | 27,100 | 11,100 |
| 256x256 colour (gpu) | 24,500 | 11,200 | 6,900 | 38,000 | 20,500 |
| 256x256 colour (exports) | | 18,900 | 17,700 | 55,000 | 19,200 |

Per frame (the renderer's counter): gpu 71-74 → 47-50 µs, exports 39-41 → 25-31 µs, city 31-33 → 24-29 µs.
The small write-backs were most of the gpu scene's 6x: 8 out-of-line `TiledOffset2D` calls a row on 64-row
rectangles. What remains is the pass that meets a cold source (the readback buffer the GPU just wrote) and a cold
destination; run later in the same frame, 256x256 takes 8.7-12.3 µs against memcpy's 6.6-17.3.

### Micro-bench, lane B, locked (micro-wbab/; one core of 0x5000)

Main's function, the branch's, and a memcpy, per shape; warm = median of 2,000 calls, cold = 64 MB flushed before
each call (source and destination cold).

| shape | warm: main / branch / memcpy (ns) | cold: main / branch / memcpy (ns) |
|---|---|---|
| 64x64 colour | 2,600 / 1,010 / 200 | 3,810 / 1,680 / 1,210 |
| 64x64 8-byte colour | 7,750 / 1,090 / 490 | 5,920 / 2,910 / 1,620 |
| 64x64 float24 depth | 9,310 / 2,470 / 130 | 13,950 / 3,140 / 1,470 |
| 512x128 colour | 27,650 / 8,440 / 3,480 | 31,251 / 17,170 / 8,910 |
| 256x256 colour | 29,671 / 8,920 / 3,480 | 38,661 / 28,561 / 10,410 |
| 1280x720 colour | 370,208 / 116,223 / 120,943 | 410,469 / 308,807 / 133,323 |
| 1280x720 unorm depth | 2,166,448 / 262,006 / 118,343 | 2,307,011 / 307,827 / 131,563 |

Ablation (micro-wbab/wbab-B.txt, locked; the core loop alone, 4-byte colour, full spans; cycles a 64-byte line,
warm / cold):

| variant | 64x64 | 512x128 | 256x256 | 1280x720 |
|---|---|---|---|---|
| walk as shipped (load, pshufb, 16-byte store at the tile offset) | 4.9 / 13.8 | 5.3 / 14.8 | 5.1 / 10.8 | 5.6 / 9.9 |
| without the swap | 4.8 / 14.0 | 4.9 / 15.2 | 4.7 / 10.3 | 5.5 / 8.9 |
| linear destination, with the swap (no tiling) | 3.8 / 12.8 | 4.2 / 13.3 | 3.9 / 17.9 | 4.8 / 8.0 |
| tile order (each 4 KB tile written whole) | 5.3 / 14.8 | 5.2 / 9.6 | 5.2 / 13.0 | 8.6 / 23.7 |
| streaming stores | 18.9 / 18.5 | 34.6 / 33.7 | 29.8 / 32.2 | 32.5 / 32.8 |
| memcpy | 2.1 / 13.8 | 3.5 / 9.7 | 3.5 / 8.9 | 8.6 / 9.9 |

So, warm: the swap costs ~0.3 cycles a line, the tiled scatter ~1.2 more, and a 16-byte copy with a swap is already
~0.5 above memcpy. Streaming stores lose 4-6x: each line is filled by stores from two rows that are not adjacent in
the store stream. Writing tile by tile gains nothing. Cold, the loop is within 1.1-1.5x of a cold memcpy. The shipped
function (48bffe6) measured 8.2-8.8 cycles a line warm on the same shapes, ~3 above its own core loop. Cause, from the
disassembly: the span loop sat in lambdas inside WriteBackTiled, which do not carry its SSSE3 target, so the
SSSE3 span helpers could not inline and were called once a span (arguments through the stack, mask reloaded).
600a2589 moves the loop into an SSSE3 function (WriteSpanRun). Interleaved against the core loop on the same bytes
(micro-wbab/wbab3.cpp, unlocked, cycles a 64-byte line, shipped / core): 48bffe6 256x256 10.3-12.6 / 4.9-7.9,
512x128 11.0-12.0 / 6.7-7.9; 600a2589 256x256 11.0-11.5 / 8.2-8.4, 512x128 8.0-9.0 / 6.3-7.5, 4096x2 5.3-6.8 /
4.5-5.4, 1024x64 7.5-8.6 / 6.6-7.2. Shipped/core went from 1.45-2.1x to 1.1-1.35x. What is left is the row pair's
setup (table pick, bounds, the unaligned head and tail groups): it shows on narrow shapes, 32x2048 at 25 against 10.

A source prefetch two row pairs ahead (micro-wbab/wbab2-B.txt, a noisier run) cuts the cold loop on 256x256 from
32.4 to 15.9 cycles a line, and on 512x128 from 31.8 to 24.7. It does nothing on 1280x720 or 64x64 and costs 10-15%
warm. In situ, the cold pass is the first write-back of a frame (the readback buffer the GPU just wrote), so this
needs an in-situ A/B before it ships (follow-up).

### Limit proof (600a2589)

Numbers: micro-wbab/wbab-600a.txt (main vs 600a2589 vs memcpy, warm and cold, rdtsc medians) and wbab3-600a.txt
(600a2589 against its own core loop on the same bytes, interleaved), 3 runs each, one core, unlocked: the lock
queue was 20 deep. The 3rd run was the quietest and is quoted first; the others bracket it. Cycles at 4.2 GHz,
per 64-byte line of source.

100x of row #4's 48-113 µs is 0.5-1.1 µs for ~256 KB a frame, i.e. 230-500 GB/s of reads and as much of writes.
That is above this core's memory bandwidth: a memcpy of the same bytes runs at 27-75 GB/s. The function cannot
beat a memcpy of its bytes. So the proof is against three floors:

1. **The bytes (memcpy of the same size).** Warm (source and destination cached), 1280x720 colour: 0.73-1.01x the
   memcpy. 3.6 MB is past L2, and both are bound by the same L3 traffic. 256 KB: 1.83-2.56x, 512x128: 1.83-2.70x.
   Cold (source evicted by a 64 MB pass): 1280x720 1.40-2.25x, 256x256 1.35-2.00x, 64x64 1.44-1.53x. The quietest
   run gives a cold 720p memcpy at 27 GB/s (read + write), a single core's DRAM copy rate. The tiled walk reaches
   1.4x of it.
2. **The instructions (the core loop).** Per 16 bytes the loop issues a table load, a source load, a pshufb and a
   16-byte store at a scattered offset: 16 uops a line. On Zen 4 that is 2 stores a line-half (2 a cycle) and 8
   loads (3 a cycle), so a floor near 2.7-3.5 cycles a line. The bare loop (same tables, nothing else) measures
   4.5-8 cycles a line, against a memcpy's 2.1-3.5 warm: the scattered 16-byte stores to lines
   two rows share (ablation: linear destination 3.8-4.8, swap ~0.3 more, tiled scatter ~1.2 more). 600a2589 runs
   at 1.1-1.35x its core loop on spans of 256 elements or more (256x256 7.3 against 5.3, 512x128 8.4/6.7, 1280x720
   8.9/8.0, 4096x2 5.3-7.5/4.5-6.6).
3. **The per-row-pair setup.** What remains over the core loop is a fixed cost a row pair: the rows' tables and
   reach, the bounds test, the row pointers and the call into the span loop. Measured as (shipped - core) x lines
   / row pairs, it is 35-45 cycles a row pair whatever the shape: 64x64 (10.5 vs 4.9-5.3: 41-44), 32x32
   (14.4-15.7 vs 5.9-6.6: 34-36), 32x2048 (17.5-25 vs 7.4-9.8: 40-61). It weighs on narrow write-backs only.
   64x64 colour: 32 row pairs x ~40 cycles ≈ 0.3 µs on a 0.6 µs call. Cutting it (one bounds verdict a call, the
   reach per element size instead of per row) saves at most that 0.3 µs a small call. In situ, the bench's gpu
   scene has the most small ones: 10 write-backs a frame, 78% of them 64x64 (shapes-laneB-48bffe6/gpu-0.txt).
   That is ~8 x 0.3 ≈ 2.4 µs a frame at most, 0.05% of its 5 ms frame. Left as is, noted
   as the one non-floor term.

Against main (d3649ab's WriteBackTiled), the same runs: warm 0.09-0.32x the time on every real shape (720p unorm
depth 0.09-0.14x, float24 64x64 0.11-0.18x, colour 0.15-0.32x); cold 0.16-0.71x. Tiny rectangles (16x16) are
unchanged (0.73-1.38x, ~0.4-0.5 µs, all per-call overhead).

**Why streaming stores lose (4-6x).** A non-temporal store sends the line to DRAM instead of the cache. Here the
destination is guest memory the title reads next, so the cached line would have been used. The NT path also runs
at the single-core write-combining rate: 18-35 cycles a line measured (8-15 GB/s), against 5 for the cached store.
Writing the destination tile by tile, so each 4 KB fills whole before the next, gains nothing (5.2-8.6 against
4.9-5.6). The cache already absorbs the scatter.

**exports-stream on Radeon, the one scene slower than main** (full-laneB-600a2589/: write-back CPU 45-47 → 50-53 µs a
frame, steady over 5 runs; lane A 37 → 26 µs). It writes back one 256x256 colour target a frame, the same shape as
city, but after a frame of memory exports that evict the caches. Bench mode (shapes-laneB-exports-stream-600a2589/,
2 launches, 200 calls) by the pass that ran first, medians: shipped first 58.5 µs (cold source), after the memcpy
18.1, after the first version 9.8; the memcpy of the bytes is 23.4 when it runs first. So cold, the shipped walk is
2.5x a cold memcpy here, against 1.35-1.4x in the micro. Two source rows are read at once, and the destination is
cold as well. It is the case source prefetch targets (micro: 256x256 cold 32 → 16 cycles a line). Follow-up after
this push, with an in-situ A/B on this scene; ~4 µs a frame, the lows on lane B are not worse.

**Source prefetch** (wbab2): it helps only cold, mid-size write-backs (256x256 cold 32.4 → 15.9 cycles a line) and
costs 10-15% warm. In situ, the first write-back of a frame reads a readback buffer the GPU just wrote: cold for
the CPU. Whether that wins in situ needs an A/B. Not shipped, so it has no ctest. It would get one (bit-exact
against WriteBackTiledReference on the Random and MemoryEnd shapes) if it ships. Follow-up.

**#4 GPU copy.** NVIDIA: 12 µs for ~256 KB into host-visible memory over PCIe, at the PCIe bound. Radeon: 40-80 µs
(3-6 GB/s) for 256 KB. That is well under the iGPU's DRAM bandwidth, so it is bounded by the copy's fixed cost (queue
submission and timestamps), not by bytes. Measuring that floor (a tiny copy's timestamp) is still open, so this part
stays open. Not changed by this work.

## #3 watched writes: limit proof

The floor of one watched write is what detecting it takes, measured in gfx_watch_spans_tests --bench
(laneA/micro-gfx_watch_spans_tests.txt):

| part | cost |
|---|---|
| exception round trip (VEH, no work) | 2.08 µs |
| VirtualProtect, 1 page / 64 pages, per view | 0.39 / 1.6 µs |
| arm + fault + open of one page in 3 views (6 VirtualProtect calls + the exception) | 4.42 µs |
| a 256 KB texture rewritten each frame, protect RO + RW in 3 views, no fault (pages touched again included) | 35 µs |

So one watched write costs at least 4.4 µs (a page) to 35 µs (a 256 KB span rewritten whole). 100x of the row's
0.08-0.11 ms is 0.8-1.1 µs a frame: below a single exception round trip. Any CPU write the texture cache must see
pays at least one.

What is paid now:
- Bench: watched writes fall from 64-80 to 1-3 a frame. The 256 KB rewrite costs 36.6 µs (span) against the 35 µs
  floor, 1.04-1.06x (5.4x faster than per page: 200 µs). Sampled on city lane A (profile-laneA/), NtProtect +
  exception dispatch + OnFault fall from 80-115 to 5-27 µs a frame: the floor times the writes.
- Simpsons gameplay (48bffe6): 1.3-1.5 watched writes a frame, all exact pages. Each must stay a page, because the
  renderer uses them page by page. At 4.4 µs each that is ~6 µs a frame, on the floor.
- TDU (600a2589, split counter): after 185 s, 4.8 (parked) and 6.2 (driving) watched writes a frame, all exact pages,
  0 spans, 0 "not ours": ~21-27 µs a frame at the 4.4 µs floor. Over the whole run, 36.8 and 47.1 a frame, of which
  31-41 are "not ours" (loading and menus).

Fewer writes or a cheaper detector would need a different mechanism, each outside this path:
- GetWriteWatch returns ERROR_INVALID_PARAMETER on section views. It works only on VirtualAlloc MEM_WRITE_WATCH
  memory, and guest memory must be a section for its 3 views.
- Hashing instead of faulting costs at least bytes / bandwidth: 256 KB at 20-75 GB/s is 3.5-13 µs per texture per
  frame. It only pays for a texture rewritten every frame, and the texture cache would have to drop the watch for it.
  A follow-up for the texture-cache owner.
- Faults on pages none of our watches armed ("not ours": Simpsons loading 60-96 a frame, TDU 31-41 over a run, 0 in
  gameplay). Likely source, from the runtime's code (sdk xmemory.cpp): EnablePhysicalMemoryAccessCallbacks
  protects and flags the range in all three physical views (heaps 0xA0000000, 0xC0000000, 0xE0000000), but a fault
  goes to PhysicalHeap::TriggerCallbacks of the faulting view's heap only. That unprotects and clears only that
  heap's pages. The same page stays protected and flagged in the two other views. A later write through another
  view faults again and reaches MemoryWritten after WatchSpans disarmed the page at the first fault, so it counts
  as "not ours", and every consumer is told again. Each is a full extra fault (~2 µs exception + protection
  change). Not a regression: the base had them too (TDU parked whole-run watched writes 50.0 a frame on 9f52a85
  against 35.7 on 600a2589). No other EnablePhysicalMemoryAccessCallbacks caller runs with Any360's GPU (the
  runtime's own shared_memory/primitive_processor callers are the GPU this replaces). To confirm in game: tag
  WatchSpans pages opened by a fault until re-armed and split "not ours" into "opened before, another view" and
  "never armed". Fix (follow-up, a host change): open the faulting page in all three views at once (one extra
  VirtualProtect pair, ~0.8 µs, against a ~4 µs second fault). It only pays where a page is written through more
  than one view, i.e. loading and menus here.
- A soft-fault hypothesis (GPU-view writes slowed by CPU-view protection changes) was tested (viewfault.cpp): no
  effect.

## Full bench (all scenes, 5 alternating runs a variant, `--scale 2`, uncapped, `-Lane AB`)

Before = main 9f52a85 (wb-baseline), after = 48bffe6 (wb-after). Tables: final-laneA/table.txt and
final-laneB/table.txt, means then medians of runs; fullbench.ps1 and table.py produced them.

600a2589 against main 9f52a85 (wb-baseline vs wb-after), 13 scenes, 5 alternating launches a variant, --scale 2,
uncapped, under -Lane AB (builds paused). Tables: full-laneA-600a2589/table.md, full-laneB-600a2589/table.md.

Lane A (NVIDIA, 0x0F00), after/before, means: FPS +0.8% (msaa) to +6.5% (records); city +3.7%, gpu +1.0%,
exports +2.5%, exports-stream +2.0%. 10% lows -0.9% (msaa) to +5.2%. 1% lows: all better or within 1% except
exports-stream -4.6% (medians -2.8%). The scene runs 240 frames, so its 1% low is the 2-3 worst frames. Rechecked
alone, 10 alternating launches a variant (es-laneA-recheck-600a2589/): FPS +4.0%, 10% low +4.3%, 1% low +4.3%
(medians +3.4%). Not worse. CPU% of the allowed cores flat or lower (city 79 → 75, xma 80 → 77), GPU% unchanged,
MB unchanged. Watched writes 64-71 → 1.0-3.1 a frame. Write-back CPU a frame: city 53 → 27 µs, gpu 150 → 73,
exports 45 → 30, exports-stream 37 → 26.

Lane B (Radeon, 0x5000): every scene within ±1.5% except exports, FPS +3.1%, 10% low +5.4%, 1% low +4.9%; no low
more than 2% worse. Write-back CPU a frame lower everywhere (city 46 → 31 µs, gpu 102 → 74, exports 45 → 38) except
exports-stream, 47 → 51 µs (cold source, see #4 above).

Checks: wrong values 0 in gpu, exports and exports-stream on both lanes, both sides. The checks listed as failed
(the expected file's run, the command stream, the picture) compare against files recorded at 1x and fewer frames.
They fail the same way before and after.

Earlier runs on single-lane locks, kept for reference: laneA/ and laneB/ (9a20a0f), laneB-recheck/ (8 runs) and
laneB-0xC000-reference/. Their lows verdicts don't count under the 2026-12-11 rule (lows need -Lane AB). They showed
lane A FPS +0.8 to +4.6% with no low worse than 2%, and lane B flat (GPU-bound) with no low worse in the 8-run
recheck.
