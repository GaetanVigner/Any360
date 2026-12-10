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
| 2 | Command recording and submission: `RecordJob` renderer.cpp:3782, `Submit` renderer.cpp:4230 (the NVIDIA driver's recording shows as nvoglv64!vkGetInstanceProcAddr) | city / gpu / exports, lane A | submit 0.22 / 0.40 / 0.36 ms (1 a frame + batches); driver recording sampled 0.08 / 0.32 / 0.93 ms | none measured | renderer counter `submit`; sampled share x processors / FPS | open | open |
| 3 | Lock hand-off on the renderer thread (ntdll RtlReleaseSRWLockExclusive, 13% of that thread on city); which mutex is not attributed yet | city / gpu / exports, lane A | 0.22 / 0.21 / 0.18 ms (per draw: 89 / 81 / 67 ns) | none | sampled share x processors / FPS; needs a stack sample to name the mutex | open | open |
| 4 | `DRAW_INDX` packet in `CommandProcessor::ExecutePacket`, layer/gfx/src/command_processor.cpp:762 | A; B | A: 96 ns x 2504 = 0.24 ms; 111 x 2572 = 0.29; 110 x 2509 = 0.28. B: 136 / 146 / 139 ns = 0.34 / 0.38 / 0.35 ms | none | `--packet-stats` packet table | open | open |
| 5 | `VulkanRenderer::MarkWritten` (surface written ranges per draw), renderer.cpp:852 | city / gpu / exports, lane A | 42 / 77 / 45 ns x ~2550 = 0.11 / 0.20 / 0.12 ms | none | sampled (1.8% / 1.8% / 0.8%) x processors / FPS, divided by draws | open | open |
| 6 | memmove on the renderer thread (9% of it on city: draw constants and register copies) | city / gpu / exports, lane A | 0.18 / 0.20 / 0.19 ms (70 / 77 / 72 ns a draw) | none | sampled (3.0% / 1.8% / 1.3%); caller to attribute by stack sample | open | open |
| 7 | `SET_CONSTANT` packet, command_processor.cpp:770 | A; B | A: 33 ns x 5046 = 0.17 ms; 26 x 4926 = 0.13; 39 x 5422 = 0.21. B: 43 / 33 / 41 ns = 0.22 / 0.16 / 0.22 ms | none | `--packet-stats` | open | open |
| 8 | Register hand-over to the renderer thread: `AsyncRenderer::SendRegisters` layer/gfx/src/async_renderer.cpp:102, `AsyncRenderer::Execute`, `Run` | city / gpu / exports, lane A | 0.09 / 0.12 / 0.10 ms (~36-47 ns a draw) | none | sampled (1.5% / 1.1% / 0.7%) | open | open |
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
| Crackdown's full-screen passes F97F (shadows), B3D1 and 9147 | their translated pixel shaders | 7.6 ms/frame on Radeon (the three together) | tessellation (local_03659035) | in progress there |
| MSAA resolves (sample layer copies) | renderer.cpp: ResolveSamples, CopyViews | 5.9 ms/frame on Radeon in Crackdown, up to 84 ms in Split/Second | gfx-hdr-resolves (local_1ec531dc) | in progress there |
| The Simpsons Game's bloom/blur passes 988E9512ACADBAB9, A5AE89199CFCE1D0, 42444F7176BF2326 (one full-screen draw each) | their translated pixel shaders | Radeon, 2 cores, gameplay: 2.09, 1.21, 0.65 ms/frame since 0.1.615 (3.51, 1.45, 0.89 before); N100: 9.33, 3.85, 2.44 ms before 0.1.615 | simpsons-linux | open: next, a limit proof against their texture taps' bandwidth |
| The Simpsons Game's F358BCB1A7A70FB5 (28 draws), A22FE0F87A0F048D (38 draws), 81BD4F028234FF53 (165 draws) | their translated pixel shaders | Radeon, 2 cores, gameplay: 0.96, 0.89, 0.59 ms/frame | simpsons-linux | open |

Shader translation, generic (any title):

| function | where | cost | owner | status |
|---|---|---|---|---|
| Guest control flow with jumps or calls (the program counter switch in a loop); loop-only shaders are structured since 0.1.615 | `SpirvShaderTranslator` (layer/gfx/third_party/xenos_shader) | The Simpsons Game: 26 of its 73 pixel shaders still take the switch; the loop-only ones gave +22% FPS on Radeon (94.9 to 115.5), +4% on NVIDIA, 28.6 to 36.9 FPS on the N100 (one pair) | simpsons-linux | open: structured ifs and calls next |

## Data path (owner: opt2)

Texture and resolve data conversion: untiling, endian swaps, format conversion, uploads, write-backs to guest memory.

| rank | function | scene / lane | ns/call x calls a frame = ms/frame | allocs / bytes a frame | method | owner | status |
|---|---|---|---|---|---|---|---|
| | (rows to come from opt2) | | | | | | |

Measured by opt1's inventory and listed here for opt2 (lane A, sampled):
- Texture loads: `TiledOffset2D`, `TextureCache::LoadLevel`, `ShuffleBytes`, `TextureCache::View`: 0.21 / 0.18 / 0.19
  ms a frame (city / gpu / exports); renderer counter `textures` 0.13 / 0.16 / 0.24 ms.
- Watched guest writes (the page-guard path: KiUserExceptionDispatcher, NtProtectVirtualMemory, _NLG_Return2):
  0.17 / 0.19 / 0.18 ms for ~64 writes a frame, about 2.7 us a write.
