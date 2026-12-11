# GPU functions: cost per frame, owners, 100x targets

The owner's rule (2026-12-10): every GPU function is made 100x faster, or an archived proof shows it sits at its
theoretical limit. Each change has a ctest for its behaviour (pixel or bit exact) and a micro-bench against the
current path, and the full bench (all scenes, 5 alternating runs a variant) on NVIDIA (lane A: cores 0-7 + RTX 5070 Ti)
and Radeon (small lane: cores 0-1 + the iGPU), lows first: no gain that costs elsewhere. Vulkan only, same image,
generic code (no title-specific tuning); anything that changes what titles see goes through the in-game handler.

A limit proof (docs/perf/archive/<date>-<function>-limit/) bounds the function by the largest of: its bytes over the
measured bandwidth (VRAM, PCIe or RAM), the GPU's ALU or texture throughput, the Vulkan/driver call floor, and the
synchronisation chain it waits on; and shows the measured time near that bound.

Each row stands alone: a session takes a function from its row without this file's other rows.

Columns:
- **function**: the function, `file:line` at the commit named in its row.
- **scene / lane**: city, gpu or exports at `--scale 2`, uncapped; lane A or small.
- **ns/call x calls a frame = ms/frame**: ns/call from the measurement method; calls a frame from the renderer's or
  command processor's counters.
- **allocs / bytes a frame**: host allocations made by the function a frame.
- **method**: how it was measured (renderer counters, the command processor's packet table `--packet-stats`,
  sampled profile `tools/cpu_profile.ps1` share x thread time, GPU timestamps).
- **owner**: the session working on it; **status**: open, in progress, 100x (with the archive), at limit (with the
  proof's archive).

## Draw path (owner of the inventory: opt1)

PM4 and packet processing, shader translation, pipeline lookup and creation, state and descriptor binding, the draw
itself, EDRAM and resolves on the GPU, presentation.

| rank | function | scene / lane | ns/call x calls a frame = ms/frame | allocs / bytes a frame | method | owner | status |
|---|---|---|---|---|---|---|---|
| 1 | `VulkanRenderer::Draw` with its lambda (state, descriptors, batching of one draw), layer/gfx/src/vulkan/renderer.cpp:2426 | city A / gpu A / exports A; city B / gpu B / exports B | A: 532 ns x 2509 = 1.34 ms; 791 x 2577 = 2.04; 945 x 2629 = 2.48. B: 715 x 2509 = 1.79; 957 x 2577 = 2.47; 954 x 2629 = 2.51 | part of the frame's 54 / 75 / 904 allocs (11.5 / 14.6 / 72 KB) | renderer counter `draws` (ms and calls); sampled: Draw's own code 13.2% / 8.6% / 4.4% of the process | opt1 | in progress |
| 2 | Command recording and submission: `RecordJob` renderer.cpp:3782, `Submit` renderer.cpp:4230 (the NVIDIA driver's recording shows as nvoglv64!vkGetInstanceProcAddr) | city / gpu / exports, lane A | submit 0.22 / 0.40 / 0.36 ms (1 a frame + batches); driver recording sampled 0.08 / 0.32 / 0.93 ms | none measured | renderer counter `submit`; sampled share x processors / FPS; split since gpu-fn-submit into `ms.submit_parts` (hand-off, flush wait/upload/reset, submit thread, recording threads) and gfx_submit_tests --bench (ns/draw against the driver's raw replay of the same calls) | gpu-fn-submit | at limit (docs/perf/archive/2026-12-10-gpu-fn-submit/NOTES.md): `submit` was the renderer thread's per-draw hand-off + Flush (B city: 3.92 of 4.28 ms = fence wait, GPU-bound). Recording 1.1-1.35x the driver's raw replay (A 208 vs 151-155 ns/draw, B 140-153 vs 127-130), vkQueueSubmit 1.3-1.6x one empty submit, hand-off 59-64 ns/draw with diagnostics on, ~45 off (~16 of it the job fill's tail, ~29 its own) against a floor of ~22 (wake 7.9 + `MarkWritten` 13-14 (row 5) + the 256 B copy ~1), the 7 ns gap itemised (key, pass check, queue: L1 loads, no atomics); 100x = 0.6 ns, below the wake alone. Jobs 768 -> 256 B: full bench -Lane AB (both lanes, 5 alternating runs, lows/CPU/GPU/MB) PENDING; stream, pixels and the textured split pinned by gfx_submit_tests |
| 3 | Lock hand-off on the renderer thread (ntdll RtlReleaseSRWLockExclusive, 13% of that thread on city); which mutex is not attributed yet | city / gpu / exports, lane A | 0.22 / 0.21 / 0.18 ms (per draw: 89 / 81 / 67 ns) | none | sampled share x processors / FPS; needs a stack sample to name the mutex | open | open |
| 2 | Command recording and submission: `RecordJob` renderer.cpp:3782, `Submit` renderer.cpp:4230 (the NVIDIA driver's recording shows as nvoglv64!vkGetInstanceProcAddr) | city / gpu / exports, lane A | submit 0.22 / 0.40 / 0.36 ms (1 a frame + batches); driver recording sampled 0.08 / 0.32 / 0.93 ms | none measured | renderer counter `submit`; sampled share x processors / FPS | open | open |
| 3 | Lock hand-off on the renderer thread: `done_mutex_` in `VulkanRenderer::LandMemExports` renderer.cpp:6480 (ede8ba5), called from `Draw` :3240 on every indexed draw | city / gpu / exports, lane A | before 0.22 / 0.21 / 0.18 ms (89 / 81 / 67 ns a draw); after city 0.0027 ms (1.1 ns a draw) | none | sampled share of the renderer thread (12.9% -> 0.18%); micro gfx_rthread_bench lock+scan 6.6 ns vs acquire load 0.124 ns | opt2 (65b5187, code); gpu-fn-rthread (proof) | at limit, 85x in situ (docs/perf/archive/2026-12-10-gpu-fn-rthread/NOTES.md) |
| 4 | `DRAW_INDX` packet in `CommandProcessor::ExecutePacket`, layer/gfx/src/command_processor.cpp:762 | A; B | A: 96 ns x 2504 = 0.24 ms; 111 x 2572 = 0.29; 110 x 2509 = 0.28. B: 136 / 146 / 139 ns = 0.34 / 0.38 / 0.35 ms | none | `--packet-stats` packet table | open | open |
| 5 | `VulkanRenderer::MarkWritten` (surface written ranges per draw), renderer.cpp:852 | city / gpu / exports, lane A | 42 / 77 / 45 ns x ~2550 = 0.11 / 0.20 / 0.12 ms | none | sampled (1.8% / 1.8% / 0.8%) x processors / FPS, divided by draws | open | open |
| 6 | memmove on the renderer thread (9% of it on city): mostly memcmp/memmove inside `Draw` (constant compare :3030, job push_back :3520); AsyncRenderer shadow copy 0.5% | city / gpu / exports, lane A | 0.18 / 0.20 / 0.19 ms (70 / 77 / 72 ns a draw) | none | sampled by calling line | opt1 (under row #1) | handed over |
| 7 | `SET_CONSTANT` packet, command_processor.cpp:770 | A; B | A: 33 ns x 5046 = 0.17 ms; 26 x 4926 = 0.13; 39 x 5422 = 0.21. B: 43 / 33 / 41 ns = 0.22 / 0.16 / 0.22 ms | none | `--packet-stats` | open | open |
| 8 | Register hand-over to the renderer thread: `AsyncRenderer::SendRegisters` layer/gfx/src/async_renderer.cpp:102, `Execute`, `Run` | city / gpu / exports, lane A | before 0.12 ms on city (48 ns a draw); after 0.061 ms (24.5 ns a draw) | none (stack run table moved to a member) | sampled share x processors / FPS; micro gfx_rthread_bench; floor 224 B a draw through an SPSC ring ~14 ns | gpu-fn-packets (596c476, code); gpu-fn-rthread (proof) | at limit, 1.75x the copy floor (docs/perf/archive/2026-12-10-gpu-fn-rthread/NOTES.md) |
| 9 | Shader loads: `IM_LOAD` command_processor.cpp:800, `LOAD_ALU_CONSTANT` :783, `VulkanRenderer::GetModule` renderer.cpp:1955 | gpu, A; B | A: IM_LOAD 48 ns x 1531 = 0.07 ms, LOAD_ALU_CONSTANT 39 ns x 1836 = 0.07, GetModule 0.06 ms (sampled), shaders 0.024 ms. B: 62 / 53 ns = 0.10 / 0.10 ms | none | `--packet-stats`, renderer counter `shaders`, sampled | open | open |
| 10 | Resolves on the GPU: `ResolveOnGpu` renderer.cpp:5090 (recording; MSAA sample copies excluded, see below) | city / gpu / exports, A; B | A: 16 us x 2 = 0.03 ms; 11.7 us x 10 = 0.12; 21 us x 2 = 0.04. B: 22 / 15 / 28 us = 0.04 / 0.15 / 0.06 ms; GPU ms (city, B) 0.94 | none | renderer counters `resolves` (CPU) and GPU timestamps | open | open |
| 11 | Pipeline lookup: `BytesHash<PipelineKey>`, pipeline map, `CreatePipeline` renderer.cpp:2228 (no creation once warm) | gpu, A; B | A: 0.056 ms (22 ns a draw); B: 0.074 ms | none warm | renderer counter `pipelines`; sampled hash 0.3% | open | open |
| 12 | `GetSurface` renderer.cpp:744 (the surfaces' unordered_map) | gpu, A | 0.055 ms (21 ns a draw) | none | sampled (0.5%) | open | open |
| 13 | `TextureSetLayout` renderer.cpp:1987 (std::map lookup a draw) | city, A | 0.018 ms (7 ns a draw) | none | sampled (0.3%) | open | open |
| 14 | Present: `Swap` renderer.cpp:6636 and the presenter | all, A; B | < 0.001 ms CPU (counter `swaps`); driver present 0.2% sampled | none | renderer counter `swaps` | open | open |

Lane A = NVIDIA RTX 5070 Ti with cores 0-7; lane B = the Radeon iGPU with cores 14-15. Measured 2026-12-10 at Any360 0.1.622
(abfe41c), `--scale 2`, uncapped, 600 frames for the counters and 20 s sampled (`tools/cpu_profile.ps1`) for the shares;
a share becomes ms a frame as share x the processors the process used / FPS of the sampled run (city 3.22 / 545.6,
gpu 4.36 / 395.3, exports 2.13 / 144.6). Builds of other sessions ran on cores 8-13 during the lane A runs. Lane B is
GPU-bound on all three scenes (GPU 99-100%, 66% on exports): its CPU rows are what each function costs, not what limits
the frame. Raw files: docs/perf/archive/2026-12-10-gpu-functions-inventory/.

Titles' full-screen shader passes, listed here and owned elsewhere:

| function | where | cost | owner | status |
|---|---|---|---|---|
| Crackdown's full-screen passes F97F (shadows), B3D1 and 9147 | their translated pixel shaders | city replay 720p, title's 2x MSAA as one sample, Radeon: 2.0, 1.2, 0.9 ms/frame (2 draws each) of 30.5 ms; NVIDIA 0.09, 0.04, 0.02 ms (ANY360_DRAW_TIMING, every draw timed) | n100-gpu (local_03659035) | in progress: their cost is the fetch translation below |
| Depth resolves of overlapping predicated-tile bands (newest band wins each row) | textures.cpp (depth band compose) | Crackdown city median frame: NVIDIA 1440p 24.9 to 10.2 ms, Radeon 2 cores 720p 56.2 to 46.0 ms | n100-gpu (local_03659035) | done 0.1.606 (docs/perf/archive/2026-12-09-n100-depth-compose) |
| The title's 2x MSAA drawn as one sample (opt-in, off by default: no edge smoothing) | renderer.cpp: SetGuestMsaaOneSample, CopyViews, views resolve | Crackdown city median frame: Radeon 2 cores 720p 47.0 to 35.7 ms, Radeon 1440p 167.0 to 115.8 ms, NVIDIA 1440p 10.3 to 9.3 ms | n100-gpu (local_03659035) | done 0.1.614, an option (docs/perf/archive/2026-12-09-n100-guest-msaa-one-sample) |
| MSAA resolves (sample layer copies) | renderer.cpp: ResolveSamples, CopyViews | 5.9 ms/frame on Radeon in Crackdown, up to 84 ms in Split/Second | gfx-hdr-resolves (local_1ec531dc) | in progress there |
| 2x depth layers loaded whole (correctness: partial depth loads left stale tiles on AMD, Radeon replays not deterministic) | renderer.cpp: UseViews, CopyViews | city 720p replay, kind "MSAA resolves": NVIDIA 11.3 -> 12.9 ms (scale 1), 48.4 -> 56.8 (scale 2); Radeon 133 -> 152, 610 -> 706 | ss-resolve | done (docs/perf/archive/2026-12-10-radeon-2x-depth-load); the copies themselves stay with the row above |
| The Simpsons Game's bloom/blur passes 988E9512ACADBAB9, A5AE89199CFCE1D0, 42444F7176BF2326 (one full-screen draw each) | their translated pixel shaders | Radeon, 2 cores, gameplay: 2.09, 1.21, 0.65 ms/frame since 0.1.615 (3.51, 1.45, 0.89 before); N100: 9.33, 3.85, 2.44 ms before 0.1.615 | simpsons-linux | open: next, a limit proof against their texture taps' bandwidth |
| The Simpsons Game's F358BCB1A7A70FB5 (28 draws), A22FE0F87A0F048D (38 draws), 81BD4F028234FF53 (165 draws) | their translated pixel shaders | Radeon, 2 cores, gameplay: 0.96, 0.89, 0.59 ms/frame | simpsons-linux | open |

Shader translation, generic (any title):

| function | where | cost | owner | status |
|---|---|---|---|---|
| Guest control flow with jumps or calls (the program counter switch in a loop); loop-only shaders are structured since 0.1.615; forward jumps as guards on a pending target with `ANY360_STRUCTURED_JUMPS=1` (off by default) | `SpirvShaderTranslator` (layer/gfx/third_party/xenos_shader) | The Simpsons Game: 26 of its 73 shaders take the switch, all for forward jumps only (none uses calls, returns or loops besides). Jumps as guards, 5 alternating pairs a GPU, gameplay: Radeon on cores 12+14, 110.6 FPS with them against 113.0 without (rank 3/25), GPU time 7.56 against 7.52 ms/frame, F358 0.94 against 0.95, A22F 0.86 against 0.90 ms/frame (within one launch's noise: 81BD, translated the same either way, moved 0.14 ms); NVIDIA on cores 4+6, 413 against 484 FPS (rank 6/25, CPU bound: 0.26 ms/frame of GPU time either way) | simpsons-linux | open: the N100 (Mesa) pair decides the default; the desktop drivers already see through the switch |
| Texture fetch: sign (unsigned, signed, biased, gamma) and dimension (2D, 3D, stacked) read from the fetch constant at run time, each fetch an unsigned and a signed sample in exclusive branches plus per-component sign switches; to be specialized per fetch constant at pipeline creation | `SpirvShaderTranslator` texture fetch (spirv_translator_fetch.cpp), pixel shader modification (renderer.cpp) | Crackdown B3D1: 10 guest fetches, 1412 AMD instructions, 20 samples; F97F: 15 fetches, 3139 instructions, 78 samples (the three passes above, 4.1 ms/frame on Radeon) | n100-gpu (local_03659035) | in progress (after simpsons-linux's structured ifs and calls, or rebased on them) |

## Data path (owner: opt2)

Texture and resolve data conversion: untiling, endian swaps, format conversion, uploads, write-backs to guest memory.

| rank | function | scene / lane | ns/call x calls a frame = ms/frame | allocs / bytes a frame | method | owner | status |
|---|---|---|---|---|---|---|---|
| 1 | Memory exports without rasterization and their store log: `VulkanRenderer::MemExportWithoutRasterization` layer/gfx/src/vulkan/renderer.cpp:3559 (the compute dispatch, the log's fill and readback), `FinishMemExportLogs` :6526 (stores into guest memory at the batch's end), `ApplyMemExportLogs` :6845 (logs applied again over pages uploaded before they landed) | exports / exports-stream; A and B | GPU (kind "other"): A 12.9 us x 125 = 1.61 ms, 9.5 us x 130 = 1.23 ms; B 6.3 us x 125 = 0.79 ms, 7.2 us x 130 = 0.94 ms. CPU: dispatch 0.018 / 0.014 ms (A), landing 0.036 / 0.033 ms (B) | 908 / 556 allocs a frame (66 / 40 KB) against 54 on city: the batch's log vectors copied per batch | renderer GPU timestamps by kind; sampled shares x processors / FPS; host allocation counter | opt2 | in progress: city regression of the log fixed first (gfx-memexport-city 913e85c, city A 642 -> 775 FPS, in-game check); Split/Second's session owns logging the rasterized exports |
| 2 | Texture level loads, untiling and endian swap: `TextureCache::LoadLevel` layer/gfx/src/vulkan/textures.cpp:381 with `TiledOffset2D`, timed in `TextureCache::View` :851 (counter `load`) | city / stream / exports / exports-stream; A and B | A: 81 us x 1.02 = 0.083 ms; 52 us x 2.00 = 0.103; 91 us x 1.73 = 0.158; 89 us x 1.80 = 0.160. B: 87 us x 1.02 = 0.089; 53 us x 2.00 = 0.105; 104 us x 1.02 = 0.106; 87 us x 1.02 = 0.089 | none attributed | renderer counters `load` and `texture uploads` | gpu-fn-texcache | limit proof ([2026-12-10-gpu-fn-texcache](archive/2026-12-10-gpu-fn-texcache/)): untiled a tile at a time by the pitch-independent tile pattern + SSSE3 swap, bit-exact on 46,500 levels; 256² city level 45.1 -> 17.9 us (2.5x), 1.9-4.4x over 9 levels, 1.3-2.5x the gather floor; 100x would need 580 GB/s (memcpy of the bytes alone caps it at 9x); bench `load` A 0.088 -> 0.020 ms (city) |
| 3 | Watched guest writes (page guard): the fault handler (`GuestSpace::OnFault` bench/src/guest_space.cpp:74 in the bench, the host's watch in the titles), `NtProtectVirtualMemory`, `KiUserExceptionDispatcher` | city / stream / exports / exports-stream; A | ~1.2 us x 64-80 = 0.077 / 0.106 / 0.084 / 0.082 ms (opt1's run: 2.7 us a write, 0.17-0.19 ms) | none attributed | sampled shares x processors / FPS, divided by the `watched writes` counter | open | open |
| 4 | Resolve write-back into guest memory: `WriteBackTiled` layer/gfx/src/vulkan/write_back.cpp:142 (with `TiledOffset2D`), called from `FinishWriteBacks` renderer.cpp:6555 | all four; A and B | CPU: A 48-52 us x 1.0 = 0.048-0.052 ms; B 52-113 us x 1.0 = 0.052-0.113 ms. GPU write-back copies: A 0.012-0.013 ms, B 0.040-0.081 ms | none attributed | renderer counter `written back later ... in X ms`, GPU timestamps (kind write-backs) | open | open |
| 5 | Texture content hash: `TextureCache::View` textures.cpp:1176 (counter `hash`) | all four; A and B | A: 0.035 / 0.039 / 0.041 / 0.039 ms; B: 0.018 / 0.023 / 0.022 / 0.034 ms (per texture upload checked: 20-40 us) | none | renderer counter `hash` | gpu-fn-texcache | limit proof ([2026-12-10-gpu-fn-texcache](archive/2026-12-10-gpu-fn-texcache/)): 64-B-a-step 8-lane hash, AVX2/SSE2 by cpuid; 256 KB 11.6 -> 4.9 us (2.4x), 1.4-2.3x the read floor (83 GB/s); 100x would need 2.2 TB/s; bench `hash` A 0.035 -> 0.013 ms (city) |
| 6 | Texture lookup per draw: `TextureCache::View` textures.cpp:851 (outside load and hash) and `TextureFetch::Parse` | all four; A | 16-23 ns x ~2500 draws = 0.04-0.06 ms (View 0.020-0.041, Parse 0.010-0.017) | none | sampled shares x processors / FPS | gpu-fn-texcache | limit proof ([2026-12-10-gpu-fn-texcache](archive/2026-12-10-gpu-fn-texcache/)): hit path split from the miss (`ViewMiss`); View watched 13.2-14.6 -> 11.4-13.5 ns, unwatched 64 textures 45-48 -> 29-31 ns; Parse 5.5 ns; 100x = 0.12 ns, under one cycle and below the key's two dependent loads; an open-addressed key table was faster alone, slower in View, dropped |
| 7 | Texture staging: `TextureCache::AcquireStaging` textures.cpp:1718 and the copy into staging (counter `staging`), then the GPU copy into the image | all four; A and B | CPU: A 0.009-0.015 ms, B 0.008-0.011 ms (8-9 us an upload); GPU texture copies: A 0.013-0.023 ms, B 0.017-0.051 ms | none | renderer counter `staging`; GPU timestamps (kind texture copies) | gpu-fn-texcache | done on the CPU ([2026-12-10-gpu-fn-texcache](archive/2026-12-10-gpu-fn-texcache/)): unconverted formats untiled straight into write-combined staging, the copy gone (counter 8-17 us -> 0.000 ms a frame, >100x); converted formats keep the copy; GPU copy into the image unchanged (PCIe / iGPU bandwidth bound, not in this change) |
| 8 | Landing checks of logged exports before reads: `VulkanRenderer::LandMemExports` renderer.cpp:6462 (a lock per indexed draw, texture read and upload) | city / stream / exports / exports-stream; A | 0.009 / 0.009 / 0.007 / 0.006 ms own code, plus the completion lock's contention: city A 793 -> 642 FPS since 9dbd52d | none | sampled; bisect 0.1.603..0.1.618 (5 alternating runs) | opt2 | fixed in gfx-memexport-city (913e85c), in-game check before the push |
| 9 | Guest memory uploads for the shaders (`upload_regions_` copied into the batch's staging, renderer.cpp:4560-4620) | all four; A and B | 0.000 ms (counter `guest memory`): nothing uploaded this way in these scenes | none | renderer counter `guest memory`, `guest_upload_bytes` | open | not measured by these scenes: needs a scene with CPU-written vertex or constant buffers outside the write watch |
| 10 | Index copies and swaps (`ns_draw_indices`), vertex fetch conversion | all | not reported by the bench (index time is inside `draws`; vertex fetch conversion runs in the translated shaders, inside GPU draw time) | - | needs `ns_draw_indices` in the bench's report; the shader's fetch cost needs a GPU timestamp split | open | not measured yet |

Lane A = NVIDIA RTX 5070 Ti with cores 0-7; lane B = the Radeon iGPU with cores 14-15. Measured 2026-12-10 at Any360
0.1.625 (509f047), `--scale 2`, uncapped, each scene ~25 s with 15 s sampled by `tools/cpu_profile.ps1` (pinned to cores
8-13); a share becomes ms a frame as cycles / (cycle rate x sampled frames). The sampler lowers lane A's FPS (city 548
under it, 775 without, after 913e85c), so the sampled ms are upper bounds; counter rows are from the same runs. Lane B
is GPU-bound on city and stream (GPU 100%): its CPU rows are costs, not limits. The stream scene's LZX decode (0.22 ms
on lane A) and file reads are any360::sys, not this path. Raw files: docs/perf/archive/2026-12-10-data-path-inventory/.

Lane B rebaselined 2026-12-11 on the small profile 0x5000 (logical cores 12 and 14, one per physical core; the 0xC000
of the rows above is one SMT core and stays for reference only), same build 509f047: FPS city / stream / exports /
exports-stream 170.8 / 171.6 / 84.5 / 100.8, 1% lows 133.6 / 136.2 / 66.8 / 74.7 (0xC000: 168.9 / 170.1 / 75.7 / 85.3,
1% lows 133.0 / 136.9 / 66.8 / 75.3); memexport GPU other 0.776 / 0.913 ms on exports / exports-stream (0xC000: 0.790 /
0.942); FinishMemExportLogs 0.010 / 0.020 ms (0xC000: 0.036 / 0.033); WriteBackTiled 0.002-0.008 ms (0xC000:
0.010-0.023). Ranks unchanged. The stream scene's sample failed to load symbols; its FPS and counters stand. Raw files:
small5-* in the same folder.

Measured by opt1's inventory and listed here for opt2 (lane A, sampled):
- Texture loads: `TiledOffset2D`, `TextureCache::LoadLevel`, `ShuffleBytes`, `TextureCache::View`: 0.21 / 0.18 / 0.19
  ms a frame (city / gpu / exports); renderer counter `textures` 0.13 / 0.16 / 0.24 ms.
- Watched guest writes (the page-guard path: KiUserExceptionDispatcher, NtProtectVirtualMemory, _NLG_Return2):
  0.17 / 0.19 / 0.18 ms for ~64 writes a frame, about 2.7 us a write.
