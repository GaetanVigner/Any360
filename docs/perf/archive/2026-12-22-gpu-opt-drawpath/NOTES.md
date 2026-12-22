# The draw path on the CPU, per draw (gpu-opt-drawpath, 2026-12-22)

Rows 1, 3-8 and 11-13 of [gpu-functions.md](../../gpu-functions.md) ("Draw path"; C4, C6-C8, C10 and C14 of its
0.1.983 ranking): what one draw costs between the command processor reading its packets and the recording thread
taking its job. Base: Any360 0.1.983 (7cbdb7ca). Measured build: dev5 (dev5.diff); the change as committed is dev6,
dev5 without the two parts under "Tried and dropped", checked again on its own (below).

## What changed

- **`MarkWritten` (row 5).**
  - Before, each write walked every surface three times, looking for the surfaces over the same EDRAM. Each surface
    now keeps a list of those neighbours: the other surfaces of its pitch whose bases are whole tile rows apart. The
    list is rebuilt when a surface is made; surfaces are never removed.
  - A write that a surface makes again over rows it already marked last is skipped. Its rows then already hold what
    the write would make: the same writer, its rows held, the same over-rows, and a version above every other that
    those rows are compared with. The new write would only renumber that version. "Already marked last" means its
    group's `changes` and the renderer's `edram_epoch_` are unchanged since its last mark:
    - every unskipped `MarkWritten` bumps its own group's `changes`, and the group of each neighbour it writes over;
    - everything else that changes versions, writers, rows held or over-rows bumps `edram_epoch_` through
      `EdramChanged()`: surfaces made, `SyncAliases` past its check, the three `Sync*Into*`, `ClearColourOverDepth`,
      `ClearColor`, `ClearDepthStencil`, and a 64 bpp surface's write (it tells no neighbour).
- **System constants (row 6).**
  - Draw built the 544-byte system constants and compared them with the last draw's on every draw. Their inputs (268
    bytes: the registers and draw state they read) are now gathered by `SystemInputsOf` and compared instead.
  - The constants are built by `BuildSystemConstants`, only when the inputs change. They are put again only when the
    batch's copy was flushed.
  - `ReadsGuestMemory` for indexed draws stays outside the memo.
- **Register hand-over (rows 4, 8).**
  - `AsyncRenderer::Draw` sends a draw's written register blocks and the draw in one command (one Reserve/Publish
    instead of two).
  - `DrawCall::immediate` is a span over the command processor's packet copy, and over the queue on the renderer
    side, instead of a vector.
  - The stable shader is taken from a one-entry cache a stage when the draw's shader is the last one's.
- **`SET_CONSTANT` (row 7).** Without diagnostics, `ExecutePacket` handles an unpredicated `SET_CONSTANT` itself
  (`SetConstant`), without `ExecuteType3`'s frame and switch.
- **Shader pairs of a batch** (stall report): a 512-slot hash table instead of a linear `std::find` over up to 256
  pairs.
- **Timers (diagnostics on):** Draw's first section starts at its own timer's read, and the hand-off's end shares the
  record section's read. That is two `rdtsc` a draw fewer.
- **Bench counters:** `ms.submit_parts` adds `targets_reused`, `system_constants_reused`, `edram_marks` (skipped) and
  `edram_changes` a frame.

### Tried and dropped

Draw's sections in the full bench (medians of 5, base -> dev5) show where the time went: record fell (lane A city
0.421 -> 0.287 ms, gpu 0.603 -> 0.363; lane B city 0.326 -> 0.180), setup and targets did not.

- The texture cache's state read once a draw instead of for each binding: setup unchanged (lane A city 0.266 ->
  0.267 ms, gpu 0.395 -> 0.412). Dropped.
- `GroupNewer` keeping its "nothing newer" answer under the same two counters: targets unchanged or higher (lane A
  city 0.154 -> 0.161 ms, msaa 0.278 -> 0.300). Dropped: it added a cache to the EDRAM state for no time.

dev6 (the committed change, without both) against dev5, lane A, 5 alternated runs (final-dev6/bench): city FPS 756.1
-> 767.0, 1% low 599.8 -> 618.5, targets 0.155 -> 0.145 ms (p 0.01); gpu FPS 515.6 -> 521.3, 1% low 424.1 -> 425.9;
hdr FPS 730.7 -> 732.5, 1% low 582.0 -> 577.1 (p 0.46). No difference by rank but the targets section, which fell.

## Checks

- gfx_draw_path_tests (new, registered with ctest), on NVIDIA and Radeon, scales 1 and 2:
  - **MarkWritten:** 20000 random writes over 43 surfaces (pitches 1280/640/320; colour 32 and 64 bpp; depth),
    two-thirds of them to the last target again over the same or fewer rows. Surfaces are made mid-run and over-rows
    reset at random.
    - The reference model (0.1.983's code) and the new code run on two copies of the state.
    - After each write they must be equal: writers, rows held and over-rows exactly; versions by their rank among the
      versions of the same EDRAM tile row (pitch, base alignment, row), which is all the renderer compares.
    - 0 differ.
  - **System constants:** 200000 random draws against a reference model of the inline code as of 0.1.983: byte for
    byte, 0 differ. Each draw again with one input changed: whenever the constants differ, the inputs do (0 misses
    missed).
  - **Shader pairs:** 180000 notes in 60 batches against `std::find`: 0 batches differ.
- gfx_cp_packet_tests:
  - the random packet model now runs with diagnostics on and off (the off path takes `SetConstant`);
  - immediate indices are compared through the span.
- gfx_cp_tests 0 failing; gfx_draw_bench 0 wrong pixels; gfx_submit_tests 0 pixels wrong, the same stream hash
  with 0, 2 and 4 recording threads and the same as base's (NVIDIA 635196defeab6c97, Radeon 78cd51fefcb71b33).
- The 11 bench scenes the suite checks (city, msaa 2x and 4x, stream, hdr, hdr 16, records, memexport, exports,
  exports-stream, gpu) against their expected pictures and exports, on NVIDIA and Radeon: 0 failing checks
  (check-dev5-A.txt, check-dev5-B.txt; dev6: final-dev6/check.txt). In the full bench, every scene's `pm4_hash` and
  draws a frame equal base's.
- Title captures, where the real writers of the EDRAM state run (the bench scenes call `EdramChanged` only 4-7 times a
  frame): `gfx_replay --digest --scale 2`, synchronous and `--async`, base against dev6, on NVIDIA and Radeon.
  Crackdown city (21 frames), Split/Second race (5) and Mirror's Edge elevator (12): every presented frame's digest
  equal to base's, 76 of 76 in each of the 4 runs (final-dev6/replays). Far Cry 3's capture was not at hand.
- `layer\sys\test.ps1 -Gpus NVIDIA,Radeon`: dev5 42 of 42 tests (suite-dev5.txt); dev6, rebased on main, 49 of 49
  (final-dev6/suite.txt); 0 validation messages in the 48 runs under the layer, 24 on each GPU.
- Linux: the changed translation units pass a clang++-20 syntax check in WSL (Ubuntu 20.04, the Linux build's
  compiler). gfx_cp_packet_tests included `<intrin.h>` on any x86-64 (main too); it now takes `<x86intrin.h>` off
  MSVC.

## Results

Machine: Ryzen 7 7800X3D; lane A = RTX 5070 Ti, cores 8-11; lane B = Radeon iGPU, cores 12 and 14 (the small
system). Base 0.1.983 against this change (dev5, change.diff beside the binaries in the scratch runs).

### Micro-benches, alternated launches (ab5-*/, median of 5)

Separate runs of base and dev5 moved even unchanged code by up to 40% on lane B (the draw floor 92 against 58 ns), so
only alternated launches are compared here.

Lane B:

| bench | base | dev5 | |
|---|---:|---:|---:|
| DRAW_INDX DMA, asynchronous renderer (ns) | 54.55 | 47.63 | 1.15x |
| SET_CONSTANT 16 + DRAW_INDX, asynchronous (ns) | 67.39 | 63.36 | 1.06x |
| SET_CONSTANT 4 / 16 / 64 dwords (ns) | 9.82 / 10.44 / 14.13 | 9.34 / 10.13 / 13.64 | 1.05x / 1.03x / 1.04x |
| gfx_draw_bench Draw, timers on: flat / same / textured (ns) | 391 / 406 / 517 | 386 / 427 / 550 | within noise |
| gfx_draw_bench, timers off (ns a draw, command processor and Draw) | 360 / 599 / 976 | 353 / 600 / 979 | 1.0x |
| NOP (ns) | 4.42 | 4.57 | 0.97x |

The NOP packet lost 0.15 ns on both lanes, every run apart: `ExecutePacket`'s default branch now tests for
`SET_CONSTANT` first. gfx_submit_tests' hand-off moves within the runs' spread on both lanes (4 recording threads:
lane B 83.9 -> 67.9 ns, lane A 87.3 -> 108.4, runs of one variant up to 2.5x apart): no change is claimed there.

gfx_draw_bench does not move: it draws into one target that nothing else overlaps, with the same state every draw, so
base already took its memo paths. The scenes below carry what changed. Its "timers off" figure on lane B is not
Draw alone (textured: 979 off against 550 on): with two cores, it includes waiting on the recording threads.

Same-process benches (reference model against the new code in one run, lane B):

| bench | reference | now | |
|---|---:|---:|---:|
| MarkWritten, 10 surfaces, a target written again (ns) | 28.7 | 2.96 | 9.7x |
| MarkWritten, 11 surfaces, depth over the colour (ns) | 30.0 | 21.8 | 1.4x |
| MarkWritten, 32 surfaces (ns) | 64.8 | 32.0 | 2.0x |
| system constants: built and compared / memo hit / memo miss (ns a draw) | 20.4 | 12.4 / 34.7 | 1.6x on a hit |
| shader pairs of a batch, 8 / 64 / 200 pairs (ns a draw) | 2.5 / 12.9 / 28.6 | 2.6 / 2.7 / 2.9 | 1.0x / 4.8x / 9.9x |

No allocations in any of them.

In the scenes (one run each, lane B), 99.4-99.7% of `MarkWritten` calls take the skip (city 4297 of 4312 a frame,
gpu 4402 of 4428, exports 4538 of 4552) and `EdramChanged` fires 4-7 times a frame. The system constants are reused
on 99.9% of draws. The targets memo is reused on 99.9% of city's and exports' draws, but only 41% of gpu's
(1049 of 2552): its targets section stays at 0.22 ms a frame there.

Lane A (alternated, median of 5): DRAW_INDX DMA with the asynchronous renderer 55.94 -> 47.41 ns (1.18x); SET_CONSTANT
4 / 16 / 64 dwords 9.82 / 10.46 / 14.36 -> 9.35 / 10.14 / 13.86 ns; SET_CONSTANT 16 + DRAW_INDX 68.63 -> 65.04 ns.
gfx_draw_bench and gfx_submit_tests move within lane A's spread there (runs of one variant 20-100% apart).

### Full bench, lane A (fb1-A.md, 5 alternated runs a variant, --scale 2, uncapped)

| scene | 1% low | 10% low | FPS | CPU % | GPU % | MB | draws ms (renderer CPU) |
|---|---|---|---|---|---|---|---|
| city | 499.1 / 527.3 (+5.7%, p 0.05) | 586.5 / 692.2 (+18.0%) | 666.2 / 744.4 (+11.7%, p 0.03) | 314.8 / 323.6 | 19.2 / 21.4 | 995 / 994 | 1.303 / 1.151 (-12%) |
| exports | 102.8 / 114.2 (+11.0%, p 0.12) | 135.0 / 147.4 (+9.2%) | 147.9 / 157.0 (+6.2%, p 0.009) | 199.2 / 200.9 | 38.0 / 39.5 | 1094 / 1094 | 2.513 / 2.294 (-9%) |
| exports-stream | 177.0 / 166.4 (-6.0%, p 0.47) | 215.8 / 220.7 (+2.3%) | 229.6 / 235.5 (+2.6%) | 212.9 / 195.1 | 37.7 / 38.2 | 1056 / 1056 | 1.698 / 1.615 (-5%) |
| gpu | 343.5 / 383.4 (+11.6%, p 0.016) | 416.9 / 484.1 (+16.1%) | 438.3 / 506.8 (+15.6%, p 0.009) | 366.9 / 366.6 | 23.5 / 26.8 | 1104 / 1102 | 1.923 / 1.647 (-14%) |
| hdr | 395.3 / 515.9 (+30.5%, p 0.009) | 526.7 / 645.9 (+22.6%) | 591.7 / 691.7 (+16.9%, p 0.009) | 306.8 / 328.0 | 58.0 / 67.5 | 1331 / 1331 | 1.392 / 1.194 (-14%) |
| msaa | 323.7 / 301.4 (-6.9%, p 0.47) | 437.8 / 437.7 | 493.5 / 494.7 | 318.8 / 320.4 | 50.1 / 50.4 | 1078 / 1074 | 1.557 / 1.535 (-1%) |
| stream | 519.8 / 523.8 (+0.8%) | 603.4 / 676.0 (+12.0%) | 668.4 / 739.0 (+10.6%, p 0.009) | 310.4 / 316.7 | 20.1 / 21.9 | 995 / 996 | 1.290 / 1.161 (-10%) |

Lane A is CPU-bound (the renderer thread), so the cut shows as frames: FPS +0.2% (msaa) to +16.9%, 10% lows -0.0%
(msaa) to +22.6%, the same memory, and FPS per CPU% up with it. The 1% lows of msaa and exports-stream were lower by median but
not by rank (p 0.47), with runs of one variant up to 60% apart. Both ran again alone, 10 alternated runs a variant
(lows-A/): msaa 1% low 385.8 -> 417.7 FPS (+8.3%, p 0.03), 10% low 453.5 -> 467.3, FPS 510.0 -> 524.3;
exports-stream 1% low 209.7 -> 229.2 (+9.3%, p 0.20), 10% low 236.6 -> 254.7, FPS 251.1 -> 264.1. No low is traded.

### Full bench, lane B (fb1-B.md, 5 alternated runs a variant, --scale 2, uncapped)

| scene | 1% low | 10% low | FPS | CPU % | MB | draws ms (renderer CPU) |
|---|---|---|---|---|---|---|
| city | 112.3 / 110.6 (-1.5%, p 0.75) | 131.5 / 131.0 | 148.2 / 148.6 | 122.8 / 121.1 | 946 / 946 | 0.963 / 0.731 (-24%) |
| exports | 71.6 / 67.8 (-5.4%, p 0.60) | 79.5 / 80.9 | 87.4 / 88.9 | 124.3 / 124.6 | 1218 / 1220 | 1.386 / 1.260 (-9%) |
| exports-stream | 102.5 / 101.7 | 109.9 / 113.7 | 115.7 / 118.3 (p 0.05) | 122.8 / 124.0 | 1025 / 1023 | 1.090 / 0.941 (-14%) |
| gpu | 96.9 / 100.1 (+3.3%, p 0.009) | 107.4 / 108.9 | 117.5 / 117.5 | 194.3 / 194.4 | 1058 / 1056 | 1.233 / 1.182 (-4%) |
| hdr | 30.1 / 30.5 | 32.6 / 32.6 | 33.1 / 33.1 | 105.1 / 105.3 | 1298 / 1299 | 0.917 / 0.746 (-19%) |
| msaa | 19.7 / 19.7 | 21.5 / 21.5 | 23.1 / 23.1 | 106.6 / 106.2 | 1019 / 1019 | 1.483 / 1.402 (-5%) |
| stream | 102.6 / 112.2 (+9.4%, p 0.35) | 130.1 / 131.2 | 149.0 / 148.7 | 125.3 / 122.6 | 954 / 953 | 1.024 / 0.788 (-23%) |

(base / dev5, medians; p: two-sided Mann-Whitney U.) Lane B is GPU-bound (GPU 100% on city, hdr, msaa, stream and
gpu), so the renderer thread's cut does not show as frames there. The exports 1% low was bimodal in both variants
(55-60 against 67-74 FPS), so exports ran again alone, 10 alternated runs a variant (ab5-B/): 1% low median 55.5
-> 57.5 FPS, worst run 38.8 -> 52.1; 10% low 74.7 -> 74.2; FPS 83.0 -> 83.2.

## Rows of gpu-functions.md

- **1, `VulkanRenderer::Draw`: open.**
  - The floor of a draw, its Vulkan calls and constant bytes replayed bare, is 55 ns (gfx_draw_bench, lane B), and
    base's draw was 391 ns: 100x is out of reach (7.1x is the most there is).
  - Draw now measures 386 ns in the bench and 294 ns in city (388 at base), 7x the floor. The gap is spread through
    the function: the per-line profile has no line over 0.7% of the process. Its sections (gfx_draw_bench flat,
    timers on, lane B, medians of 5 alternated runs; base in brackets):
    - setup 36 ns (25; it now starts at Draw's own clock read, so it holds what fell between the two before): the
      shader memo key and the stable shaders;
    - targets 37 ns (33): the targets memo key and the aliases' check;
    - constants 69 ns (74): the system constants' memo and the float and bool constants' dirty blocks copied into
      the batch;
    - record 240 ns (241): the texture bindings, the 256-byte job, the pass key, the rows drawn, and the chunk
      hand-off (row 3). In the scenes it is where the time went (above); the bench's one target never exercised
      MarkWritten's walk.
  - Closing it needs a draw whose registers did not change to take one path past all four sections (a key over the
    registers the draw reads, from the hand-off's dirty words): a redesign of Draw, for a follow-up.
- **3, the lock hand-off: named, open.**
  - It is `record_cv_.notify_one()` in `DispatchChunk`: a recording thread woken for each 128-draw chunk.
  - It costs 9.9 µs on the producer when the thread sleeps (lane B, 2 cores; 6.9 µs on lane A) and 36 ns when it is awake
    (gfx_draw_path_tests --bench).
  - On lane A city it was 1.7% of the samples, ~3.8 µs a chunk, 0.08 ms a frame.
  - One wake is at its floor (the system call), but the number of wakes is not: waking once for several queued
    chunks, or keeping a thread awake while chunks keep coming, is the follow-up.
- **4, `DRAW_INDX`: near its bound.** 47.4 ns (lane A) and 47.6 (lane B) against 30-40 ns, the estimate of three cache
  lines taken back from the renderer's core (gpu-fn-packets): 1.2-1.6x. The line transfer itself is not measured bare.
- **5, `MarkWritten`: at its bound on the path the scenes take.** 2.96 ns against ~2.2 for the call and its compares.
  Overlapping surfaces written in turn (no skip) stay at 21.8 ns: open.
- **6, memmove (the system constants): open.** A hit is 12.4 ns, near its gather and compare (9.5 ns). Skipping the
  gather when none of its registers changed needs the same register key as row 1.
- **7, `SET_CONSTANT`: open.** 9.34 / 13.64 ns against 2.6 / 6.5 for 4 / 64 dwords. The flat dispatch gained 0.3-0.5
  ns. What remains is listed in gpu-fn-packets: `WriteConstantWords` inlined, the opcode counter under diagnostics
  only, and the bank check for constant types 0-3.
- **8, the register hand-over: open, not measured on the renderer's side.** The producer's half is in row 4's 47.4 ns
  (one Reserve/Publish a draw); `Execute` and `Run` on the renderer thread have no bench of their own.
- **11, 12, pipeline lookup and `GetSurface`: open.** Behind the targets memo, which city and exports reuse on 99.9% of
  draws but gpu only on 41%. A memo of two targets is the next step.
- **13, `TextureSetLayout`: open, not touched.** A std::map lookup of ~7 ns a draw; an array indexed by the two
  counts would make it a load.
