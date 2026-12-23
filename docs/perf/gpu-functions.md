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

## Ranking at 0.1.983 (2026-12-22): the whole render pipeline, GPU and CPU

Inventory owner: gpu-opt-inventory. Row owners: gpu-opt-drawpath (renderer-thread draw path, packets, submit),
gpu-opt-resolves (EDRAM and MSAA resolves on the GPU), gpu-opt-shaders (shader translation, per-shader GPU time),
gpu-opt-datapath (textures, uploads, write-backs, memexports), hdr-resolves (Far Cry 3's HDR EDRAM resolves; the
resolves session coordinates with it before touching the same functions). Rows are ranked by ms a frame on lane B
(Radeon iGPU, the small-hardware target), lane A beside it; a row's earlier rank is in the old tables below.

Measured at Any360 0.1.983 (7cbdb7ca), `--scale 2`, uncapped, 5 alternating runs a scene or capture (medians):
- Lane A: RTX 5070 Ti, cores 8-11 (0xF00, the lane rule's bench mask; 0.1.622 ran on cores 0-7, so lane A FPS and
  CPU ms are not comparable with the old rows: the sampled run, with the whole lane held, gave city 685 FPS against
  548 in the 5 runs beside unlocked builds).
- Lane B: Radeon iGPU (2 RDNA 2 CUs, the 7800X3D's; a Steam Deck has 8 at a lower clock, about 3x the shader
  throughput), cores 12 and 14 (0x5000) for the bench, 0xF000 for replays.
- Bench title v2: city, gpu, exports. Capture replays (`gfx_replay --bench --async --repeat 3`, last pass, ms a frame =
  the pass's GPU time / the frames it presents): Crackdown city (21 frames), Mirror's Edge elevator (12), Split/Second
  race (5), Far Cry 3 in game 0.1.968 (8). GPU time by kind from the renderer's timestamps; per-shader time from
  `ANY360_DRAW_TIMING=1` (separate runs: timing slows the GPU); CPU parts from a diagnostics run (no `--bench`) and a
  15 s `tools/cpu_profile.ps1` sample of each bench scene (lane A).
- Raw files: [archive/2026-12-22-gpu-functions-inventory](archive/2026-12-22-gpu-functions-inventory/NOTES.md).

### GPU time by kind of work (capture replays, scale 2)

| rank | work | where | lane B ms/frame (city / ME / SS race / FC3) | lane A ms/frame (same order) | owner | status |
|---|---|---|---|---|---|---|
| G1 | Resolves (colour, on the GPU) | `ResolveOnGpu` and the resolve passes, renderer.cpp | 10.7 / 19.4 / 28.4 / **344.9** | 0.79 / 0.59 / 1.20 / 1.35 | gpu-opt-resolves with hdr-resolves (FC3) | open. FC3 on Radeon is 255x its NVIDIA time (draws are 21x): a Radeon-only path to find first. FC3 also resolves three HDR formats on the CPU (row C1) |
| G2 | Draws: the translated shaders | the pipelines' shaders (per shader: table below) | 120.4 / 105.7 / 84.0 / 90.2 | 3.56 / 3.44 / 4.42 / 4.25 | gpu-opt-shaders | open |
| G3 | 2x layer copies (the title's 2x MSAA drawn as views: copies between a surface's layers and rows) | `CopyViews`, `SyncAliases`, `AliasLayers`, renderer.cpp | 49.5 / 46.8 / 65.3 / 0 | 3.73 / 3.59 / 4.24 / 0 | gpu-opt-resolves | open; as much GPU as the draws on lane A in three captures of four |
| G4 | Other, split below by the interval it falls in (lane B, SS race / FC3 ms/frame, the old 22.3 / 22.4 shared by the split's proportions) | renderer.cpp | 2.9 / 2.2 / 22.3 / 22.4 | 0.11 / 0.18 / 3.02 / 2.25 | see G4a-G4d | split 2026-12-22 (NOTES.md, "G4 split"). Lane B pass totals vary between locks: the same binary gave 1052 and 1678 ms a SS race pass. Compare lane B only within one lock. |
| G4a | Between a pass's end and the next timed work: the targets' layout transitions and barriers after `vkCmdEndRendering` | renderer.cpp EndRendering, Transition | - / - / ~8.0 / ~9.5 | | gpu-opt-drawpath | open |
| G4b | From a batch's start to its first timed work: the batch's opening barrier and the first pass's transitions | renderer.cpp batch open (~4950), Transition | - / - / ~8.0 / ~7.5 | | gpu-opt-drawpath | open |
| G4c | Memexport dispatches without rasterization | renderer.cpp MemExportWithoutRasterization | - / - / ~6.2 / 0 | | gpu-opt-datapath | in progress: dispatches before the pass (exports 1.89x lane A, 1.32x lane B; SS race memexports 42.4 -> 30.4 ms a pass; 2026-12-22-memexport-prologue); next: the 40 drawn synchronous memexports of a race pass (255 ms of 1794 waiting, lane B) |
| G4d | EDRAM words copied between formats | renderer.cpp CopyFormatWords | - / - / 0 / ~5.4 | | gpu-opt-resolves (with hdr-resolves) | open |
| G5 | Depth resolves | the depth resolve passes, renderer.cpp, textures.cpp (band compose) | 7.0 / 8.0 / 4.0 / 1.5 | 0.32 / 0.85 / 0.15 / 0.06 | gpu-opt-resolves | dispatch at its limit (2026-12-22-depth-resolve-one-sample, LIMITS.md); the time booked here on ME was mostly the resolve's depth clear: colour words converted into depth by `CopyColourWords` (three passes, 1.9 ms a frame Radeon scale 1) and the 2x layers reloaded after it (0.67): open, see that NOTES.md |
| G6 | Write-backs into guest memory (GPU copies) | `FinishWriteBacks` renderer.cpp, write_back.cpp | 0.6 / 2.4 / 0.7 / 8.1 | 0.22 / 0.31 / 0.29 / 1.34 | gpu-opt-datapath | CPU part at limit (old data-path row 4); the GPU copies open |
| G7 | Texture copies (staging into images) | `TextureCache` uploads, textures.cpp | 4.2 / 4.6 / 7.9 / 7.7 | 0.19 / 0.42 / 0.57 / 1.46 | gpu-opt-datapath | open (bandwidth-bound copies; how many are reloads of resolved textures: row C3) |
| | all GPU work | | 195.1 / 189.2 / 212.9 / 474.7 | 8.94 / 9.47 / 14.24 / 10.90 | | |

Lane B is GPU-bound on every capture at scale 2 (and the bench scenes: GPU 99-100%, 71% on exports).

### Per-shader GPU time (ANY360_DRAW_TIMING, scale 2, the five costliest a capture)

| rank | pixel shader | capture | lane B ms/frame (draws a frame, us a draw) | lane A ms/frame | owner | status |
|---|---|---|---|---|---|---|
| S1 | 6A6AA56007BC90BF | Crackdown city | 18.70 (339, 55.2) | 0.87 | gpu-opt-shaders | open |
| S2 | F97FFAB436756000 (shadows, full screen) | Crackdown city | 9.93 (1, 9930) | 0.29 | gpu-opt-shaders | open (fetch specialization: old shader-translation row) |
| S3 | B3D1B16292C5D46B (full screen) | Crackdown city | 9.73 (1, 9733) | 0.33 | gpu-opt-shaders | open (same) |
| S4 | 7C3D42C452ACE709 | Mirror's Edge | 5.85 (0.5, 11700) | 0.14 | gpu-opt-shaders | open |
| S5 | 914787DFDA3B1D07 (full screen) | Crackdown city | 5.52 (1, 5523) | 0.08 | gpu-opt-shaders | open |
| S6 | 694ECE4C71D9AE20 | Crackdown city | 5.43 (615, 8.8) | 0.91 | gpu-opt-shaders | open |
| S7 | 2F97DCEA91AE8085 | Mirror's Edge | 4.42 (1.5, 3032) | 0.09 | gpu-opt-shaders | open |
| S8 | 25153FB78296722F | Far Cry 3 | 4.13 (0.4, 9442) | 0.09 | gpu-opt-shaders | open |
| S9 | 630A5D989B7FA5A8 | Mirror's Edge | 3.96 (1.5, 2639) | 0.10 | gpu-opt-shaders | open |
| S10 | 91FDFE9A20521704 | Mirror's Edge | 3.81 (1.8, 2125) | 0.07 | gpu-opt-shaders | open |
| S11 | 511753CCBD5D7721 | Split/Second race | 3.68 (0.5, 7366) | 0.09 | gpu-opt-shaders | open |
| S12 | 8E5885013AB1B275 | Mirror's Edge | 3.55 (1.8, 1938) | 0.07 | gpu-opt-shaders | open |
| S13 | 09DA63A2140B4CB7 | Far Cry 3 | 2.99 (30, 98) | 0.08 | gpu-opt-shaders | open |
| S14 | 327FCAE278D1EAFE | Split/Second race | 2.80 (6, 467) | 0.06 | gpu-opt-shaders | open |

The timed draw time a frame (all shaders) is below the "draws" kind of G2 (city 65 of 120 ms on lane B): timing
serialises draws, and the kind also holds the passes' load and store of their targets. Lists of 25 shaders a capture
on each lane are in the raw files (`replay-<capture>-timing.txt`).

### CPU functions (render pipeline threads)

| rank | function | where | lane A ms/frame | lane B ms/frame | method | owner | status |
|---|---|---|---|---|---|---|---|
| C1 | Resolves done on the CPU for HDR formats (k_2_10_10_10_FLOAT and k_16_16_16_16 with an exponent bias to formats 7 and 26; 3 paths x 7 a pass) | resolve path selection, renderer.cpp | FC3: 61.7 (renderer `resolves` counter, diagnostics run) | FC3: 211 | renderer counters | hdr-resolves (with gpu-opt-resolves) | in progress (hdr-resolves) |
| C2 | Synchronous waits in the race: submit with its fence waits (memexports drawn and read back, 40 a pass; waits on logged exports, 117 a pass) | `Submit`, `MemExportWithoutRasterization`, `LandMemExports` | SS race: submit 133 (diagnostics); bench mode: renderer thread 29.1 against GPU 14.2, so the replay is held by the CPU-GPU chain | GPU-bound | renderer counters, memexport phases | gpu-opt-datapath (memexports) with gpu-opt-drawpath (submit) | open |
| C3 | Texture setup in titles' frames: textures read over a GPU resolve they cannot use (offset, pitch, format, rows), loaded again from guest memory | `TextureCache::View` / `LoadLevel`, textures.cpp | FC3 9.9, SS race 10.3, ME 3.0, city 2.9 | FC3 45, SS (no output), ME 4.4, city 3.6 | renderer `textures` counter (diagnostics run) and the replay's "texture over a GPU resolve, not using it" lines | gpu-opt-datapath | open |
| C4 | `VulkanRenderer::Draw` with its lambda (state, descriptors, batching of one draw), renderer.cpp | bench | 0.81 / 1.01 / 0.53 (sampled: Draw + lambda; counter `draws` 1.49 / 2.20 / 2.92) | counter 1.17 / 1.67 / 1.80 | sampled share x processors / FPS; renderer counter | gpu-opt-drawpath | open: this pass (2026-12-22) renderer draws -1..-14% lane A, -4..-24% lane B; FPS +0.2..+16.9% lane A; old row 1; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| C5 | GPU driver command recording (nvoglv64 on the recording threads and submit) | `RecordJob`, `Submit` | 0.12 / 0.35 / 1.16 (sampled); counter `submit` 0.45 / 0.75 / 0.70 | counter `submit` 4.76 (city: fence wait, GPU-bound) / 0.78 / 0.64 | sampled | gpu-opt-drawpath | at limit (old row 2, archive 2026-12-10-gpu-fn-submit); exports' 1.16 ms is the memexport batches |
| C6 | `VulkanRenderer::MarkWritten` | renderer.cpp | 0.13 / 0.26 / 0.11 | | sampled | gpu-opt-drawpath | at limit on the scenes' path (old row 5); [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| C7 | memmove on the renderer thread (draw constants, register copies) | renderer.cpp | 0.12 / 0.17 / 0.11 | | sampled | gpu-opt-drawpath | open (old row 6: system constants keyed on their inputs); [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| C8 | `DRAW_INDX` packet | command_processor.cpp | 0.208 / 0.255 / 0.201 (83 / 99 / 80 ns x ~2500) | 0.122 / 0.135 / 0.143 | `--packet-stats` | gpu-opt-drawpath | near its bound (old row 4: 47.4 ns against an estimated 30-40); [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| C9 | `IM_LOAD_IMMEDIATE` packet with 367 shader loads a frame in the exports scene | command_processor.cpp | exports 0.174 (474 ns a call) | exports 0.116 (316 ns) | `--packet-stats` | gpu-opt-drawpath | open (new: 4 a frame in city) |
| C10 | `SET_CONSTANT` packet | command_processor.cpp | 0.124 / 0.120 / 0.128 | 0.057 / 0.060 / 0.070 | `--packet-stats` | gpu-opt-drawpath | open (old row 7); [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| C11 | Memexport logs: host allocations a frame on exports (896 allocs, 63 KB; city 38) | `MemExportWithoutRasterization`, `FinishMemExportLogs` | exports | exports | host allocation counter | gpu-opt-datapath | in progress: 0 allocations a memexport dispatch (exports 882 -> 632 a frame, 66 -> 44 KB; 2026-12-22-memexport-prologue); left: CP stores (StoreAfterDraws) |
| C12 | `TiledOffset2D` and the texture untiling the bench's CPU-written textures need | textures.cpp | 0.07 / 0.08 / 0.04 | | sampled | gpu-opt-datapath | at limit (old data-path row 2) |
| C13 | Shader loads: `IM_LOAD`, `LOAD_ALU_CONSTANT` (gpu scene) | command_processor.cpp | 0.068 + 0.056 | 0.030 + 0.026 | `--packet-stats` | gpu-opt-drawpath | at limit (old row 9) |
| C14 | Pipeline lookup and surface map (`BytesHash<PipelineKey>`, `GetSurface`) | renderer.cpp | gpu: 0.03 + 0.03 | | sampled | gpu-opt-drawpath | open (old rows 11-12); [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |

Below the sampling floor at 0.1.983 (each < 0.3% of the process): the renderer thread's lock hand-off (old row 3,
0.18-0.22 ms at 0.1.622), `TextureSetLayout` (old row 13), the register hand-over (old row 8, 0.3-0.4%).

Bench scenes at 0.1.983 (FPS, median ms, 10% / 1% lows, CPU%, GPU%, private MB):

| scene | lane A | lane B |
|---|---|---|
| city | 548.2, 1.74, 455.0 / 356.8, 285%, 15%, 997 | 167.7, 5.91, 152.8 / 87.0, 119%, 100%, 948 |
| gpu | 373.0, 2.58, 318.0 / 238.4, 308%, 20%, 1108 | 164.8, 6.00, 142.5 / 111.3, 184%, 99%, 1056 |
| exports | 128.7, 7.50, 112.1 / 82.5, 174%, 33%, 1094 | 80.9, 11.98, 70.6 / 51.6, 124%, 71%, 1219 |

### Mirror's Edge in game (lane B, Radeon, cores 0xF000, route2, 130 s launches)

Why the Deck runs it at 22-30 FPS with "uncapped" chosen: the catalog has no `options` for mirrorsedge, so the
launcher's frame limit, vsync, scale and MSAA never reach the title. It runs its defaults: the guest vblank at 60 Hz
(the title presents every second vblank: 30 FPS), `--mirrorsedge_frame_rate=-1` (UE3 smoothing) and render targets
at 1x. The catalog fix is the Release handler's; the launcher side ("unlimited" passes `--any360_gpu_vblank_hz=1000`)
is the Steam Deck session's. Measured here, periods after the first (load) one, median over the periods:

| Variant | Launches (periods) | FPS | Median frame | 10% / 1% low (median) | Worst 1% low | Peak private MB |
|---|---|---|---|---|---|---|
| default (30 FPS cap) | 1 (11) | 30.0 | 33.3 ms | 29.3 / 28.6 | 18.5 | 2366 |
| `--mirrorsedge_frame_rate=0 --any360_gpu_vblank_hz=1000` | 5 (13) | 27.1 | 30.1 ms | 22.6 / 18.5 | 3.9 | 2454-2872 |
| the same plus `--any360_gpu_scale=2` | 5 (18) | 6.3 | 158.7 ms | 5.2 / 4.7 | 2.8 | 3212-3627 |

- The cap goes: no variant sits on 30/60 once uncapped. On this 2-CU iGPU the title is GPU-bound (the report names
  the command processor's thread, which waits on the GPU) at about 30 ms a frame at scale 1 and 159 ms at scale 2,
  in line with the replay (44 / 189 ms of GPU time a frame, above). A Deck (8 CUs) has about 3x the shader
  throughput, which puts scale 2 near 50-60 ms: scale 2 stays out of reach of 30 FPS until G2/G3/G1 come down.
- Uncapped launches on the Radeon are not stable: 5 of 10 logged "batch N not finished by the GPU after 1 s" with a
  renderer stall (1% lows of 3.9 FPS), and 7 of 10 ended before the 130 s with no error line, no exit trace and no
  Windows crash event. The default launch did neither. Rerun on 0.1.995 (3 launches): 2 of 3 lost the device
  (`vkQueueSubmit` returned VK_ERROR_DEVICE_LOST, 46 s in, a GPU hang the driver reset), logged in `any360_exit.txt`.
  An open GPU blocker of the GPU handler.

## Rows as measured 2026-12-10 (0.1.622 / 0.1.625): detail and status history

The tables below keep each row's detail, archive links and statuses; their ranks are those of 2026-12-10. New
measurements go to the ranking above.

## Draw path (owner of the inventory: opt1)

PM4 and packet processing, shader translation, pipeline lookup and creation, state and descriptor binding, the draw
itself, EDRAM and resolves on the GPU, presentation.

| rank | function | scene / lane | ns/call x calls a frame = ms/frame | allocs / bytes a frame | method | owner | status |
|---|---|---|---|---|---|---|---|
| 1 | `VulkanRenderer::Draw` with its lambda (state, descriptors, batching of one draw), layer/gfx/src/vulkan/renderer.cpp:2426 | city A / gpu A / exports A; city B / gpu B / exports B | A: 532 ns x 2509 = 1.34 ms; 791 x 2577 = 2.04; 945 x 2629 = 2.48. B: 715 x 2509 = 1.79; 957 x 2577 = 2.47; 954 x 2629 = 2.51 | part of the frame's 54 / 75 / 904 allocs (11.5 / 14.6 / 72 KB) | renderer counter `draws` (ms and calls); sampled: Draw's own code 13.2% / 8.6% / 4.4% of the process | gpu-opt-drawpath | open (gpu-opt-drawpath, 2026-12-22): renderer draws -1..-14% lane A (city 1.303 -> 1.151 ms), -4..-24% lane B; bench Draw 391 -> 386 ns against a 55 ns floor (100x out of reach: 7.1x at most), the gap itemised; next: one path for a draw whose registers did not change; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md), [LIMITS](archive/2026-12-22-gpu-opt-drawpath/LIMITS.md) |
| 2 | Command recording and submission: `RecordJob` renderer.cpp:3782, `Submit` renderer.cpp:4230 (the NVIDIA driver's recording shows as nvoglv64!vkGetInstanceProcAddr) | city / gpu / exports, lane A | submit 0.22 / 0.40 / 0.36 ms (1 a frame + batches); driver recording sampled 0.08 / 0.32 / 0.93 ms | none measured | renderer counter `submit`; sampled share x processors / FPS; split since gpu-fn-submit into `ms.submit_parts` (hand-off, flush wait/upload/reset, submit thread, recording threads) and gfx_submit_tests --bench (ns/draw against the driver's raw replay of the same calls) | gpu-fn-submit | at limit (docs/perf/archive/2026-12-10-gpu-fn-submit/NOTES.md): `submit` was the renderer thread's per-draw hand-off + Flush (B city: 3.92 of 4.28 ms = fence wait, GPU-bound). Recording 1.1-1.35x the driver's raw replay (A 208 vs 151-155 ns/draw, B 140-153 vs 127-130), vkQueueSubmit 1.3-1.6x one empty submit, hand-off 59-64 ns/draw with diagnostics on, ~45 off (~16 of it the job fill's tail, ~29 its own) against a floor of ~22 (wake 7.9 + `MarkWritten` 13-14 (row 5) + the 256 B copy ~1), the 7 ns gap itemised (key, pass check, queue: L1 loads, no atomics); 100x = 0.6 ns, below the wake alone. Jobs 768 -> 256 B: full bench -Lane AB, lane A avg FPS -0.9..+6.3% (city +6.3%), lane B within +-1.3% (GPU-bound); 1% and 10% lows by median within -2.7..+1.9% on both lanes, pooled 1% low 504 -> 511 FPS (A, 65 runs) and 113 -> 113 (B); -8 to -17 MB a scene; stream, pixels and the textured split pinned by gfx_submit_tests |
| 3 | Lock hand-off on the renderer thread (ntdll RtlReleaseSRWLockExclusive, 13% of that thread on city); which mutex is not attributed yet | city / gpu / exports, lane A | 0.22 / 0.21 / 0.18 ms (per draw: 89 / 81 / 67 ns) | none | sampled share x processors / FPS; needs a stack sample to name the mutex | gpu-opt-drawpath | named, open (gpu-opt-drawpath, 2026-12-22): `record_cv_.notify_one()` in `DispatchChunk`, one wake a 128-draw chunk (producer side 9.9 us asleep, 36 ns awake, lane B; 0.08 ms a frame on city A); next: fewer wakes; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| 4 | `DRAW_INDX` packet in `CommandProcessor::ExecutePacket`, layer/gfx/src/command_processor.cpp:762 | A; B | A: 96 ns x 2504 = 0.24 ms; 111 x 2572 = 0.29; 110 x 2509 = 0.28. B: 136 / 146 / 139 ns = 0.34 / 0.38 / 0.35 ms | none | `--packet-stats` packet table | gpu-opt-drawpath | near its bound (gpu-opt-drawpath, 2026-12-22): asynchronous hand-off 55.9 -> 47.4 ns (A), 54.6 -> 47.6 (B) against an estimated 30-40 (three cache lines back from the renderer core), 1.2-1.6x; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md), [LIMITS](archive/2026-12-22-gpu-opt-drawpath/LIMITS.md) |
| 5 | `VulkanRenderer::MarkWritten` (surface written ranges per draw), renderer.cpp:852 | city / gpu / exports, lane A | 42 / 77 / 45 ns x ~2550 = 0.11 / 0.20 / 0.12 ms | none | sampled (1.8% / 1.8% / 0.8%) x processors / FPS, divided by draws | gpu-opt-drawpath | at limit on the scenes' path (gpu-opt-drawpath, 2026-12-22): a repeated write skipped (99.4-99.7% of marks), 28.7 -> 2.96 ns against ~2.2; overlapping surfaces written in turn 30.0 -> 21.8 ns, open; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md), [LIMITS](archive/2026-12-22-gpu-opt-drawpath/LIMITS.md) |
| 6 | memmove on the renderer thread (9% of it on city: draw constants and register copies) | city / gpu / exports, lane A | 0.18 / 0.20 / 0.19 ms (70 / 77 / 72 ns a draw) | none | sampled (3.0% / 1.8% / 1.3%); attributed by line + rdtsc timers: system-constants compare (544 B) ~60 ticks, float-constant writes ~45+45, DrawJob init + hand-over 38+60 | gpu-opt-drawpath | open (gpu-opt-drawpath, 2026-12-22): system constants keyed on their inputs, 20.4 -> 12.4 ns a draw on a hit (99.9% of draws) against 9.5; the gather goes with row 1's register key; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md), [LIMITS](archive/2026-12-22-gpu-opt-drawpath/LIMITS.md) |
| 7 | `SET_CONSTANT` packet, command_processor.cpp:770 | A; B | A: 33 ns x 5046 = 0.17 ms; 26 x 4926 = 0.13; 39 x 5422 = 0.21. B: 43 / 33 / 41 ns = 0.22 / 0.16 / 0.22 ms | none | `--packet-stats` | gpu-opt-drawpath | open (gpu-opt-drawpath, 2026-12-22): flat dispatch, 4 / 16 / 64 dwords 9.82 / 10.46 / 14.36 -> 9.35 / 10.14 / 13.86 ns (A) against 2.6 / 3.5 / 6.5; the rest listed in gpu-fn-packets; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md), [LIMITS](archive/2026-12-22-gpu-opt-drawpath/LIMITS.md) |
| 8 | Register hand-over to the renderer thread: `AsyncRenderer::SendRegisters` layer/gfx/src/async_renderer.cpp:102, `AsyncRenderer::Execute`, `Run` | city / gpu / exports, lane A | 0.09 / 0.12 / 0.10 ms (~36-47 ns a draw) | none | sampled (1.5% / 1.1% / 0.7%) | gpu-opt-drawpath | open (gpu-opt-drawpath, 2026-12-22): one Reserve/Publish a draw, the producer's half within row 4's 47.4 ns; `Execute` and `Run` on the renderer thread not measured on their own; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| 9 | Shader loads: `IM_LOAD` command_processor.cpp:800, `LOAD_ALU_CONSTANT` :783, `VulkanRenderer::GetModule` renderer.cpp:1955 | gpu, A; B | A: IM_LOAD 48 ns x 1531 = 0.07 ms, LOAD_ALU_CONSTANT 39 ns x 1836 = 0.07, GetModule 0.06 ms (sampled), shaders 0.024 ms. B: 62 / 53 ns = 0.10 / 0.10 ms | none | `--packet-stats`, renderer counter `shaders`, sampled | gpu-fn-packets | at limit (gap itemised): LOAD_ALU_CONSTANT 16 / 64 dwords 20.5 / 45.3 -> 12.1 / 15.6 ns (1.7x / 2.9x); IM_LOAD reloads 64 / 256 dwords 24.3 / 41.1 -> 17.9 / 35.9 ns, bound = the guest compare (no generic write-watch); immediate loads by content in a follow-up (2.4-3.9x on the captures); [archive/2026-12-10-gpu-fn-packets](archive/2026-12-10-gpu-fn-packets/NOTES.md), [LIMITS](archive/2026-12-10-gpu-fn-packets/LIMITS.md) |
| 10 | Resolves on the GPU: `ResolveOnGpu` renderer.cpp:5090 (recording; MSAA sample copies excluded, see below) | city / gpu / exports, A; B | A: 16 us x 2 = 0.03 ms; 11.7 us x 10 = 0.12; 21 us x 2 = 0.04. B: 22 / 15 / 28 us = 0.04 / 0.15 / 0.06 ms; GPU ms (city, B) 0.94 | none | renderer counters `resolves` (CPU) and GPU timestamps | open | open |
| 11 | Pipeline lookup: `BytesHash<PipelineKey>`, pipeline map, `CreatePipeline` renderer.cpp:2228 (no creation once warm) | gpu, A; B | A: 0.056 ms (22 ns a draw); B: 0.074 ms | none warm | renderer counter `pipelines`; sampled hash 0.3% | gpu-opt-drawpath | open (gpu-opt-drawpath, 2026-12-22): behind the targets memo, reused on 99.9% of city's and exports' draws but 41% of gpu's; next: a memo of two targets; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| 12 | `GetSurface` renderer.cpp:744 (the surfaces' unordered_map) | gpu, A | 0.055 ms (21 ns a draw) | none | sampled (0.5%) | gpu-opt-drawpath | open (gpu-opt-drawpath, 2026-12-22): as row 11; [archive](archive/2026-12-22-gpu-opt-drawpath/NOTES.md) |
| 13 | `TextureSetLayout` renderer.cpp:1987 (std::map lookup a draw) | city, A | 0.018 ms (7 ns a draw) | none | sampled (0.3%) | gpu-opt-drawpath | open (gpu-opt-drawpath, 2026-12-22): not touched; next: an array indexed by the two counts |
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
| MSAA resolves (sample layer copies, EDRAM alias copies) | renderer.cpp: ResolveSamples, CopyViews, SyncAliases, AliasLayers | 5.9 ms/frame on Radeon in Crackdown; Split/Second race replay (NVIDIA): kind "MSAA resolves" 182 of 277 GPU ms a frame, 18954 alias copies | copyviews (local_1ec531dc) | EDRAM alias copies done: taken in down to the rows needed, race replay NVIDIA GPU 269 -> 72 ms a frame (alias copies 56876 -> 146), Radeon 1370 -> 245 ms, same frames (docs/perf/archive/2026-12-11-edram-alias-rows-needed). One-sample resolves read that sample's layer (no copy back): race replay scale 2 NVIDIA 104.2 -> 60.6 ms a frame, Radeon 876 -> 817, copies back 193 -> 58, same frames (docs/perf/archive/2026-12-14-one-sample-resolves-from-layers). Rows <-> layers copies by one draw (depth with stencil export, unorm colour): Radeon scale 2, 2x layer copies race 623.8 -> 87.7 ms a pass (7.1x), city 1987.5 -> 344.6 (5.8x); NVIDIA race 21.3 -> 18.4, city 78.3 -> 57.6; same frames. Single-sample depth alias rows by draw (SyncAliases): Radeon GPU a frame Far Cry 3 212.1 -> 204.3, city 209.9 -> 200.8, race 235.3 -> 222.3 (docs/perf/archive/2026-12-22-edram-draws). Left open: race layer copies 17.5 ms a frame against a 2.5-3.5 ms bandwidth floor (22.4 Mpixels a frame); lead: whole-image layout changes decompress HTILE on AMD |
| 2x depth layers loaded whole (correctness: partial depth loads left stale tiles on AMD, Radeon replays not deterministic) | renderer.cpp: UseViews, CopyViews | city 720p replay, kind "MSAA resolves": NVIDIA 11.3 -> 12.9 ms (scale 1), 48.4 -> 56.8 (scale 2); Radeon 133 -> 152, 610 -> 706 | ss-resolve | superseded 2026-12-22: depth loads by draw take only the stale rows (no stale AMD tiles with a depth write by draw); the copy fallback still loads whole, after copying back the rows its layers hold newer (docs/perf/archive/2026-12-22-edram-draws) |
| Colour clears over other surfaces (`ClearColourOverDepth`, kind "resolves") | renderer.cpp: ClearColourOverDepth, ClearRects | Far Cry 3 Radeon scale 2: vkCmdClearAttachments 6-13 ms a call with tens of rectangles, 76% of the timed GPU work | gpu-opt-edram | done: one scissored draw a rectangle from 8 rectangles; Far Cry 3 Radeon GPU 693.5 -> 204.6 ms a frame (resolves kind 517.8 -> 29.7, 17.4x), city and race unchanged; same frames (docs/perf/archive/2026-12-22-edram-draws) |
| Depth clears outside [0, 1] (D24FS8 0xFFFFFF = 1.999999, VUID-VkClearDepthStencilValue-depth-00022) | renderer.cpp: ClearDepth; device.cpp | correctness | gpu-opt-edram | done: kept with VK_EXT_depth_range_unrestricted, clamped without; AliasLayers' and DepthWordsDraw's draws still clamp above 1 (Far Cry 3 frames differ draw vs image): GPU handler |
| The Simpsons Game's bloom/blur passes 988E9512ACADBAB9, A5AE89199CFCE1D0, 42444F7176BF2326 (one full-screen draw each) | their translated pixel shaders | Radeon, 2 cores, gameplay: 2.09, 1.21, 0.65 ms/frame since 0.1.615 (3.51, 1.45, 0.89 before); N100: 9.33, 3.85, 2.44 ms before 0.1.615 | simpsons-linux | Radeon replay since the texture specialization: 988E 15488 -> 11414, A5AE 8812 -> 7499, 4244 6004 -> 4695 us a draw (docs/perf/archive/2026-12-22-texture-specialization); open: their exact result waits on the point snap's derivatives (GPU handler) |
| The Simpsons Game's F358BCB1A7A70FB5 (28 draws), A22FE0F87A0F048D (38 draws), 81BD4F028234FF53 (165 draws) | their translated pixel shaders | Radeon, 2 cores, gameplay: 0.96, 0.89, 0.59 ms/frame | simpsons-linux | open |

Shader translation, generic (any title):

| function | where | cost | owner | status |
|---|---|---|---|---|
| Guest control flow with jumps or calls (the program counter switch in a loop); loop-only shaders are structured since 0.1.615; forward jumps as guards on a pending target with `ANY360_STRUCTURED_JUMPS` (on by default on RADV, off elsewhere; 0/1 forces either) | `SpirvShaderTranslator` (layer/gfx/third_party/xenos_shader) | The Simpsons Game: 26 of its 73 shaders take the switch, all for forward jumps only (none uses calls, returns or loops besides). Jumps as guards, 5 alternating pairs a GPU, gameplay: Radeon on cores 12+14, 110.6 FPS with them against 113.0 without (rank 3/25), GPU time 7.56 against 7.52 ms/frame, F358 0.94 against 0.95, A22F 0.86 against 0.90 ms/frame (within one launch's noise: 81BD, translated the same either way, moved 0.14 ms); NVIDIA on cores 4+6, 413 against 484 FPS (rank 6/25, CPU bound: 0.26 ms/frame of GPU time either way) | simpsons-linux | on by default on RADV from the Mesa ISA (21 shaders about 20% fewer instructions, 40 -> 32 VGPRs; docs/perf/archive/2026-12-22-texture-specialization); Windows AMD replay 1.005x; Steam Deck (RADV, Mirror's Edge uncapped, 5+5): 67.6 against 67.1 FPS, 1% low 47.3 against 46.6 (z -1.49, within the spread: docs/perf/archive/2026-12-22-deck-structured-jumps) |
| Xenos zero-multiply and dot rule (`min` form or comparisons) | `SpirvShaderTranslator`, `folds_zero_multiply` (renderer.cpp) | RADV Mesa 23.2 ISA, min form vs comparisons: F97F 1362 vs 1403, B3D1 613 vs 624, 9147 1233 vs 1284, 6A6A 1181 vs 1233 instructions | gpu-opt-shaders | done: min form on RADV (Mesa 26.2.8 on the Deck folds it to fmulz, source proof), comparisons on the Windows AMD driver (docs/perf/archive/2026-12-22-texture-specialization) |
| Texture fetch: sign (unsigned, signed, biased, gamma), dimension, resolution scale, whole-target 1:1 read and point snap, specialized per fetch constant at pipeline creation (`ANY360_TEXTURE_SIGNS_DYNAMIC=1` reads them at run time) | `SpirvShaderTranslator` texture fetch (spirv_translator_fetch.cpp), pixel shader modification and `PipelineKey` (renderer.cpp) | Radeon replays, draws GPU ms, scale 2: Crackdown 2752.8 -> 2051.4 (1.342x), Simpsons 96.11 -> 69.59 (1.381x), Split/Second 445.4 -> 343.9 (1.295x), FC3 721.0 -> 449.3 (1.605x), Mirror's Edge 1524.9 -> 1172.8 (1.300x); B3D1 VALU 1206 -> 310, F97F image ops 78 -> 27 | gpu-opt-shaders | done (docs/perf/archive/2026-12-22-texture-specialization); limit (docs/perf/archive/2026-12-22-texture-fetch-limit): 100x is below an empty full-screen pass, the guest's taps cap B3D1/F97F/9147 at 4.6/3.1/4.4x over the old translation; open: B3D1 still 2.6x above its tap floor (310 VALU for 25 guest ALU instructions) |

## Data path (owner: opt2)

Texture and resolve data conversion: untiling, endian swaps, format conversion, uploads, write-backs to guest memory.

| rank | function | scene / lane | ns/call x calls a frame = ms/frame | allocs / bytes a frame | method | owner | status |
|---|---|---|---|---|---|---|---|
| 1 | Memory exports without rasterization and their store log: `VulkanRenderer::MemExportWithoutRasterization` layer/gfx/src/vulkan/renderer.cpp:3559 (the compute dispatch, the log's fill and readback), `FinishMemExportLogs` :6526 (stores into guest memory at the batch's end), `ApplyMemExportLogs` :6845 (logs applied again over pages uploaded before they landed) | exports / exports-stream; A and B | GPU (kind "other"): A 12.9 us x 125 = 1.61 ms, 9.5 us x 130 = 1.23 ms; B 6.3 us x 125 = 0.79 ms, 7.2 us x 130 = 0.94 ms. CPU: dispatch 0.018 / 0.014 ms (A), landing 0.036 / 0.033 ms (B) | 908 / 556 allocs a frame (66 / 40 KB) against 54 on city: the batch's log vectors copied per batch | renderer GPU timestamps by kind; sampled shares x processors / FPS; host allocation counter | opt2 | in progress: city regression of the log fixed first (on main 0.1.652, city A 642 -> 775 FPS); log sized to the exports on branch gfx-memexport-log (Split/Second oversized exports 2 -> 0, -65 MB every scene), in-game check; Split/Second's session owns logging the rasterized exports |
| 2 | Texture level loads, untiling and endian swap: `TextureCache::LoadLevel` layer/gfx/src/vulkan/textures.cpp:381 with `TiledOffset2D`, timed in `TextureCache::View` :851 (counter `load`) | city / stream / exports / exports-stream; A and B | A: 81 us x 1.02 = 0.083 ms; 52 us x 2.00 = 0.103; 91 us x 1.73 = 0.158; 89 us x 1.80 = 0.160. B: 87 us x 1.02 = 0.089; 53 us x 2.00 = 0.105; 104 us x 1.02 = 0.106; 87 us x 1.02 = 0.089 | none attributed | renderer counters `load` and `texture uploads` | gpu-fn-texcache | limit proof ([2026-12-10-gpu-fn-texcache](archive/2026-12-10-gpu-fn-texcache/)): untiled a tile at a time by the pitch-independent tile pattern + SSSE3 swap, bit-exact on 46,500 levels; bases stepped by their period (1/2-byte blocks too), tile row unrolled; 256² city level 45.1 -> 7.8-9.1 us (5-5.8x), 2.8-8.2x over 9 levels, 0.8-1.3x the gather floor; 100x would need 580 GB/s (memcpy of the bytes alone caps it at 9x); bench `load` (city) A 0.078 -> 0.013 ms, B 0.050 -> 0.009 ms |
| 3 | Watched guest writes (page guard): the fault handler (`GuestSpace::OnFault` bench/src/guest_space.cpp:74 in the bench, the host's watch in the titles), `NtProtectVirtualMemory`, `KiUserExceptionDispatcher` | city / stream / exports / exports-stream; A | ~1.2 us x 64-80 = 0.077 / 0.106 / 0.084 / 0.082 ms (opt1's run: 2.7 us a write, 0.17-0.19 ms) | none attributed | sampled shares x processors / FPS, divided by the `watched writes` counter | gpu-fn-writeback | at limit (600a2589): `gfx::WatchSpans` opens a texture's span at its first write, exact pages stay pages. Watched writes 64-80 -> 1-3 a frame on both lanes (full bench); micro: a 256 KB texture rewritten a frame 200 -> 36.6 us, 1.04-1.06x the protect+fault floor (35 us); one exact page 4.4 us = floor; 100x would be below one exception round trip (2.1 us). Simpsons/TDU gameplay 1.3-6.2 a frame, all exact pages. Follow-up: second faults through another physical view ("not ours", loading only). Proof: docs/perf/archive/2026-12-10-gpu-fn-writeback/ (NOTES.md, LIMITS.md) |
| 4 | Resolve write-back into guest memory: `WriteBackTiled` layer/gfx/src/vulkan/write_back.cpp:142 (with `TiledOffset2D`), called from `FinishWriteBacks` renderer.cpp:6555 | all four; A and B | CPU: A 48-52 us x 1.0 = 0.048-0.052 ms; B 52-113 us x 1.0 = 0.052-0.113 ms. GPU write-back copies: A 0.012-0.013 ms, B 0.040-0.081 ms | none attributed | renderer counter `written back later ... in X ms`, GPU timestamps (kind write-backs) | gpu-fn-writeback | at limit for the CPU part (600a2589): constant row tables, row pairs, SSSE3 span loop, SIMD depth. Write-back CPU a frame: lane A city 53 -> 27 us, gpu 150 -> 73; lane B city 46 -> 31, gpu 102 -> 74. Micro 0.09-0.32x main warm; warm 720p 0.73-1.01x a memcpy of its bytes, cold 1.35-1.4x; 1.1-1.35x its own core loop; 100x needs ~500 GB/s. Open: Radeon exports-stream cold source (47 -> 51 us, source prefetch follow-up); Radeon GPU copy fixed floor not measured. Proof: docs/perf/archive/2026-12-10-gpu-fn-writeback/ |
| 5 | Texture content hash: `TextureCache::View` textures.cpp:1176 (counter `hash`) | all four; A and B | A: 0.035 / 0.039 / 0.041 / 0.039 ms; B: 0.018 / 0.023 / 0.022 / 0.034 ms (per texture upload checked: 20-40 us) | none | renderer counter `hash` | gpu-fn-texcache | limit proof ([2026-12-10-gpu-fn-texcache](archive/2026-12-10-gpu-fn-texcache/)): 64-B-a-step 8-lane hash, AVX2/SSE2 by cpuid; 256 KB 11.6 -> 4.9 us (2.4x), within 1.2x of its ALU bound (14 uops a 64 B step, ~18 B a cycle; 1.4-2.3x the bare read floor); 100x would need 2.2 TB/s; bench `hash` (city) A 0.035 -> 0.013 ms, B 0.017 -> 0.006 ms |
| 6 | Texture lookup per draw: `TextureCache::View` textures.cpp:851 (outside load and hash) and `TextureFetch::Parse` | all four; A | 16-23 ns x ~2500 draws = 0.04-0.06 ms (View 0.020-0.041, Parse 0.010-0.017) | none | sampled shares x processors / FPS | gpu-fn-texcache | limit proof ([2026-12-10-gpu-fn-texcache](archive/2026-12-10-gpu-fn-texcache/)): hit path split from the miss (`ViewMiss`); View watched 13.2-14.6 -> 11.4-13.5 ns, unwatched 64 textures 45-48 -> 29-31 ns; Parse 5.5 ns; 100x = 0.12 ns, under one cycle and below the key's two dependent loads; an open-addressed key table was faster alone, slower in View, dropped |
| 7 | Texture staging: `TextureCache::AcquireStaging` textures.cpp:1718 and the copy into staging (counter `staging`), then the GPU copy into the image | all four; A and B | CPU: A 0.009-0.015 ms, B 0.008-0.011 ms (8-9 us an upload); GPU texture copies: A 0.013-0.023 ms, B 0.017-0.051 ms | none | renderer counter `staging`; GPU timestamps (kind texture copies) | gpu-fn-texcache | done on the CPU ([2026-12-10-gpu-fn-texcache](archive/2026-12-10-gpu-fn-texcache/)): unconverted formats untiled straight into write-combined staging, the copy gone (counter 8-17 us -> 0.000 ms a frame, >100x); converted formats keep the copy; GPU copy into the image unchanged (PCIe / iGPU bandwidth bound, not in this change) |
| 8 | Landing checks of logged exports before reads: `VulkanRenderer::LandMemExports` renderer.cpp:6462 (a lock per indexed draw, texture read and upload) | city / stream / exports / exports-stream; A | 0.009 / 0.009 / 0.007 / 0.006 ms own code, plus the completion lock's contention: city A 793 -> 642 FPS since 9dbd52d | none | sampled; bisect 0.1.603..0.1.618 (5 alternating runs) | opt2 | closed: on main 0.1.652 (Simpsons 0x5000 + Radeon no loss). Limit: with no export logged or unlanded the call returns after a range compare, an empty check and one acquire load (plain loads on x86), so a draw pays a few ns; with exports pending it scans that batch's few ranges before the wait it exists for. 0.006-0.009 ms a frame of own code left, under the sampling floor |
| 9 | Guest memory uploads for the shaders (`upload_regions_` copied into the batch's staging, renderer.cpp:4560-4620) | all four; A and B | 0.000 ms (counter `guest memory`): nothing uploaded this way in these scenes | none | renderer counter `guest memory`, `guest_upload_bytes` | open | not measured by these scenes: needs a scene with CPU-written vertex or constant buffers outside the write watch |
| 10 | Index copies and swaps: `ConvertGuestIndices` layer/gfx/src/vulkan/guest_indices.cpp (counter `ns_draw_indices`, timed while diagnosing); vertex fetch conversion runs in the translated shaders | all eight; A | 0.048-0.054 ms a frame, ~20 ns x ~2482 draws (148-179 KB a frame) | none | bench counter `indices`; gfx_index_tests micro-bench against memcpy | opt2 | limit proof ([2026-12-11-index-conversion](archive/2026-12-11-index-conversion/)): SSSE3 swap 64 bytes a loop, every mode 0.51-1.00x memcpy on the same 4 MB (memory bound), 13-16.5x the scalar code with reset and 32-bit halves; what is left a draw is the call; vertex fetch cost still needs a GPU timestamp split |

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
