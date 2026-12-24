# any360_bench: Any360's own benchmark title

`bench/` is an original program that runs on Any360 the way a recompiled Xbox 360 title runs on it. It holds no
game code and no game data: geometry, textures, sounds and files are generated from seeds. It exists to measure and
optimise Any360's generic subsystems on a workload that repeats exactly, without launching a game.

What it covers of the natives, and the plan to cover the rest: [BENCH_PLAN.md](BENCH_PLAN.md)
(`python -I tools/bench_coverage.py`).

## How it binds

- It is its own host on `any360::sys`; no ReXGlue runtime runs. Its guest address space is laid out as a title's
  host lays it out: 4 GB reserved, the virtual part committed on first touch, the 512 MB of physical memory behind
  the three physical views (0xA0000000, 0xC0000000, 0xE0000000 with its 0x1000 offset), and a fourth view for the GPU
  side. CPU writes to memory the texture cache watches are caught by page protection and reported to the renderer,
  as the runtime's physical memory callbacks report them.
- The title code is written in the recompiled form, functions of `(PPCContext&, uint8_t* base)` at guest addresses
  (0x82000000 on). The scheduler runs them through its dispatcher, so the title's threads are `any360::sys` threads
  with their KTHREAD, PCR and stack in guest memory.
- Every system call goes through `any360::sys::kExports` with its arguments in r3 onwards, as a title's import thunk
  makes it: memory (`NtAllocateVirtualMemory`, `MmAllocatePhysicalMemoryEx`), threads (`ExCreateThread`), events,
  semaphores, critical sections and waits, `Vd*` (engines, ring buffer, read pointer write-back, interrupt
  callback, `VdSwap`) and `XAudio*`.
- Graphics: the title writes its frame's PM4 into a command buffer in physical memory the way an XDK D3D runtime does
  (registers, constants, fetch constants, indexed draws, resolves), puts an `INDIRECT_BUFFER`, `VdSwap`'s packet and
  a fence into the ring and kicks it through `CP_RB_WPTR`. any360::gfx's command processor is the `GpuBackend`, in
  front of the Vulkan renderer through the asynchronous renderer, as titles run by default.
- What transfers to games: everything on Any360's side of the exports and the ring. The title code is native C++,
  not recompiled PowerPC, so the cost of translated instructions is not measured here.

## Scenes

| Scene | What it runs | State |
|---|---|---|
| `city` | A grid of procedural buildings (2,000 objects by default, about 1,300 visible a frame plus 512 in a minimap pass), 16 textures (8 DXT1, 4 DXT5, 4 8888, all tiled), one rewritten by the CPU every frame and a DXT1 one every 60 frames (watched writes), a 256x256 minimap pass resolved to a texture and sampled by a billboard, a depth-tested 1280x720 main pass resolved to the front buffer with colour and depth clears, `VdSwap`. Two animation workers driven by events, a render thread fed through semaphores, a critical section, allocation churn. Audio: a render driver client mixing procedural voices, 6 channels, at the audio clock | done |
| `msaa` | The city with its main pass at 2x or 4x MSAA (`--samples 2\|4`), larger than EDRAM, so in predicated tiles as the XDK splits it: 2 bands at 2x (384 + 336 rows), 3 at 4x (256 + 256 + 208; a 256-row band's colour and depth fill EDRAM's 10 MB). Each band: SET_BIN_SELECT, the surface at its sample count with the window offset moving the band's rows to EDRAM's top, a clear (a full-screen rectangle at the far plane), the ground and billboard, every building's SET_BIN_MASK (the bands its projected box reaches, computed by the animation workers) and its predicated draw, an occlusion query (EVENT_WRITE_ZPD) around each texture's buildings, then its depth resolved (k_24_8, sample 0) and its colour resolved with its samples averaged (as D3D resolves a multisampled target) to the band's rows of the front buffer. The title polls the queries as D3D's GetData does: the last frame's when it writes a frame, and the frame before's until every one is answered (a query lands with its draws' batch, which may be after the frame's fence), before it reuses their blocks | done |
| `hdr` | The city into an HDR target, as titles render their scene: k_2_10_10_10_FLOAT at 1280x720 (`--hdr-format 7e3`, the default) or k_16_16_16_16 at 960x544 (`--hdr-format 16`, what EDRAM holds at 8 bytes a pixel with its depth), the buildings three times as bright. The pass is resolved to a k_16_16_16_16_FLOAT (or k_16_16_16_16) texture with an exponent bias of -2, its colour and depth cleared by the resolve. Then a bloom chain: 4 passes at 640x360, 320x180, 160x90 and 80x45, each sampling the level before (filtered) into the HDR format and resolved. A tonemap pass draws the scene times its exposure into the 8888 target (clamped by it) and adds every bloom level with blending (one, one); it is resolved to the front buffer as the city is. The k_2_10_10_10_FLOAT target is never cleared in its own format: its sky is the front buffer's clear, drawn last over the same EDRAM, read as 7e3 words (white), as the console reads it. The chain samples each level from its own texture, not from mip levels of one | done |
| `jobs` | The city with a job system beside it, the CPU side titles stress: each frame the main thread publishes 64 jobs in a ring guarded by a spin lock and wakes N job workers (`--job-workers`, 4) through a semaphore; a worker spins on the ring (`KeTryToAcquireSpinLockAtRaisedIrql`) before it waits; a job reads the frame's table under a read/write lock (`ExAcquireReadWriteLockShared`; the main thread writes it exclusive), takes its scratch block from a TLS slot (`KeTlsGetValue`), allocates a pool block (`ExAllocatePool`, and every eighth job 64 KB through `NtAllocateVirtualMemory`), hashes generated data, counts itself done under a contended critical section (and tries another, `RtlTryEnterCriticalSection`); the last sets the frame's done event. A timer thread waits on a 2 ms periodic timer (`NtCreateTimer`, `NtSetTimerEx`) and delays itself 1 ms (`KeDelayExecutionThread`) every fourth expiry. The report adds every system call's count a frame and ns a call. (`RtlAllocateHeap` is not in any360::sys.) | done |
| `stream` | The city, its CPU-rewritten textures replaced by streaming: a 39 MB pack (64 frames of entries) the title writes once into its `cache:` device (a host folder, `bench_cache` beside the executable or `--cache DIR`, mounted as `\Device\Harddisk0\Partition1`) with 16 level files. Each frame: four asynchronous `NtReadFile` of 64-256 KB issued before any wait, an 8888 texture read straight into the texture, a DXT5 texture's LZX chunks read into a staging buffer and decompressed into the texture with `LDIDecompress` (the two signal events, waited with `NtWaitForMultipleObjectsEx`), a mesh blob and a sound-bank blob on a second handle bound to an I/O completion port (`NtRemoveIoCompletion`); then `NtQueryFullAttributesFile` on a level file and a missing one, and a level file opened and closed | done |
| `xma` | The city with 32 XMA voices in its audio, driven as a game's sound engine drives the decoder (`bench/src/xma_voices.h`) through `XMACreateContext`, `XMAInitializeContext` (input buffers, output ring, loop data), `XMASetInputBuffer0/1` and their valid flags, `XMAEnableContext` kicks and the output ring's offsets. 16 streaming voices hold two one-packet input buffers each and refill the one the decoder consumed from their clip, round and round; 16 looping voices play their clip once, then its loop forever. Every audio frame each voice is kicked and 256 of its samples are mixed into the frame over the city's own mix. The clips are procedural (the city's mix, noise bursts, a chirp, a plucked note, looping tones) encoded at start by the bench's own XMA2 encoder; any360::sys's XMA decoder (`XmaDecoder`, FFmpeg's xmaframes decoder) decodes them. The check hashes the first 256 audio frames, decoded on FFmpeg's C paths (`ANY360_XMA_NO_SIMD=1` for `--check` and `--write-expected` runs: its SIMD paths round differently), and requires every voice to have had its 256 samples every frame | done |
| `records` | The city with every command written as Any360's native D3D records (the 0x7E packets of `any360/xdk/d3d_records.h`, run by the command processor's ExecuteRecord) instead of PM4: registers and constants as register records, draws, bins, occlusion query events and shaders as theirs, as the D3D natives write them. The same frames as the city: its check also compares the last frame with the city's expected picture. It measures the command processor without PM4 (D6) on the city's workload | done |

## Running it

```
bench\build.ps1                       # out\bench\bench\any360_bench.exe
any360_bench --frames 1200            # headless, uncapped
any360_bench --window --frames 0      # in a window (frames 0: until closed)
any360_bench --gpu Radeon --objects 4000 --workers 4 --json run.json
any360_bench --any360_cpu_affinity=0x5000 --any360_gpu_device=Radeon   # the small configuration
any360_bench --size 1920x1080 --as-titles --json run.json   # a 1920x1080 guest frame, the titles' switches
any360_bench --scene msaa --samples 2  # the city at 2x MSAA in 2 predicated tiles
any360_bench --scene xma               # the city with 32 XMA voices in its audio
```

## The XMA2 encoder

No game audio is used: the xma scene's streams come from `bench/src/xma_encoder.h`, a minimal XMA2 encoder written
from FFmpeg's WMA Pro decoder (the xmaframes path any360::sys decodes with) and the packet parsing of
`layer/sys/src/xma.cpp`. Mono only. Each 512-sample frame is one full-length WMA Pro subframe: a sine-windowed MDCT of
samples [(f - 1) * 512, (f + 1) * 512), one quantiser step for the frame (raised until the frame fits 16,000 bits,
so a frame spans at most two packets), flat scale factors, every coefficient vector-coded with WMA Pro's vec4 / vec2 /
vec1 tables and their escapes. Frames are packed back to back into 2048-byte XMA2 packets (frame count, first frame's
bit offset, metadata 1, skip 0); a frame header never straddles a packet. A frame decodes one frame late (512
samples), a context's output 192 samples earlier (the decoder's start padding). At the default step (72 dB) tones come
back at 47-54 dB SNR, noise at 38 dB, for 80-410 kbit/s.

Options: `--bench v1|v2` (the bench version: a fixed set of scenes, so a score names the set it comes from; v1, the default, has city, msaa, xma, stream, jobs, hdr and records and runs as before versions; v2 adds scenes on top: kernel, the city with 203 kernel calls a frame the titles import and the city never makes (IRQL and spin locks, the Xam heap, object references, Rtl strings and memory, sprintf/_vsnprintf, time, events / mutant / timer / critical region, memory queries and physical churn, controller input; `bench/src/kernel_calls.cpp`), each answer checked, each group timed as a batch, the frame the same as the city's (`bench/expected/kernel.txt`); xdk, the city with 220 calls a frame to the library functions 4-7 of the ported titles contain and any360::xdk replaces (memcpy/memmove/memset, XMemCpy/XMemSet, str* and toupper/tolower, wcs* and mbtowc, _finite/_isnan/_get_exp, XAPI's last error, D3D resource AddRef/Release, types, texture sizes and format blocks; `bench/src/xdk_calls.cpp`), the natives on one half of a scratch block and their reference models on the other, the answers and bytes compared, the frame the same as the city's (`bench/expected/xdk.txt`); load, the city after 16 rounds at load of the calls the titles make while loading (ExGetXConfigSetting, region, language, XexGetModuleHandle, the video mode and display, the signed-in user and profile settings, XMsg and notifications, a save created, written, enumerated and deleted through XamContent under `<cache>/load_content`, file and folder queries on `cache:\load_dir`; `bench/src/load_calls.cpp`), 55 checks a round against what Any360 returns, each group timed (`bench/expected/load.txt`); `exports`, the city with 125 memexport draws a frame in the three ways titles consume them: (a) 120 exports of 64 vertices each drawn right after as points (the GPU reads them, no CPU readback; the last frame read back once the run ends), (b) 4 small exports the CPU reads after the frame's fence, (c) one export of 256 elements into a 65536-element stream whose other words the CPU writes once the GPU has taken the export (a `MEM_WRITE` marker after it): only the exported words may change (Call of Duty: Black Ops's streamed textures); its report line gives memexports, batches submitted and waits for every batch a frame, and the wrong elements of each case, all checked (`bench/expected/exports.txt`); `exports-stream`, 130 exports a frame each declaring one 32 MB stream (as Split/Second's 66 MB one) and writing 128 elements (2 KB) at its own offset: 20 drawn as points, 110 read by the CPU after the fence, and a guard band after each window the CPU writes once the GPU has taken the frame's exports, which must stay as written; its report line adds the MB of streams sent to the GPU again and read back a frame (`bench/expected/exports-stream.txt`); `gpu`, the city submitted with the PM4 packets the titles use and the other scenes do not: each frame opens with INVALIDATE_STATE, the four bin packets (SET_BIN_SELECT_LO/HI, SET_BIN_MASK_LO/HI) and a REG_RMW, loads its shaders by address (IM_LOAD from a 64 KB blob in physical memory) and each box's matrix from the object slots (LOAD_ALU_CONSTANT, the slots in physical memory and rewritten once the fence of two frames ago passed), and closes with a MEM_WRITE fence the command processor waits on (WAIT_REG_MEM, memory, equal); its boxes are drawn in five ways by object index, as the titles draw theirs: triangle strips with primitive reset between faces (the reset index a vertex above the box, so uncut strips would show), and triangle lists whose vertices are k_32_32_32_FLOAT positions with k_8_8_8_8 texture coordinates, three k_32_FLOAT fetches into one register with k_2_10_10_10, k_16_16_16_16 integers (exponent -1) with k_16_16_FLOAT, and a quad list of k_32_32_32_FLOAT with k_16_16, each the same box to the pixel; the boxes are drawn with back faces culled and, from the billboard on, write stencil 1, and three draws after them are hidden by the state alone and paint over the picture if it is lost: the ground again where the stencil is 0 (depth always), the ground in red offset toward the viewer under a greater-equal depth test, and a full-screen quad of alpha 0.25 under an alpha test greater than 0.5 (culling drops back faces that won depth ties at a distance: 15 of 921600 pixels differ from the city, within the thumbnail check); after the minimap it draws a texture probe: 16 cells of 64x64 texels, one pixel a texel, point-sampled, in a 512x128 target resolved to memory (256 KB, a resolve the renderer reads back for the CPU): k_8, k_5_6_5, k_16_16, DXT2_3 and DXN textures, a k_24_8_FLOAT depth surface the frame draws (16 rectangles of known depths) and resolves as a texture, the six faces of a k_8_8_8_8 cube (tfetchCube) and four z slices of a 3D texture, every texture tiled in the titles' byte orders, the blocks on their end points so every decoder agrees, one of the seven CPU-written textures rewritten every 10 frames; then a render-target probe: one draw of 16 rectangles a frame into four 64x64 targets at once (oC0-oC3, a write mask nibble and an EDRAM base each) of k_8_8_8_8, k_2_10_10_10, k_16_16_16_16_FLOAT and k_32_FLOAT, values new every frame, each target resolved by its copy source (RB_COPY_CONTROL), the k_32_FLOAT resolve fetched as a texture into a k_16_16_16_16_FLOAT target and resolved, and a D24S8 surface the frame draws read as a k_8_8_8_8 target over the same EDRAM (its 24-bit depths, within one unit); the check compares every texel of the last frame's resolves (`City::CheckRt`, texels wrong per cell; aliasing between two colour formats is not checked, and the k_32_FLOAT resolve stays on the GPU, so it is checked through a texture fetch, not a CPU read); the check reads the last frame's resolve and compares every texel with what its texture held (`City::CheckProbe`, texels wrong per cell); its checks add the fence word read back (every frame's) and the last frame against the city's expected picture (`bench/expected/gpu.txt`); every run prints `bench vN on Any360 <version>` and writes both into its JSON, and `tools/bench_history.py run --bench` records them), `--scene city|msaa|xma|stream|jobs|hdr|records|kernel|exports|exports-stream|xdk|gpu|load` (the last six: v2), `--hdr-format 7e3|16` (hdr: the target's format), `--memexport` (city: a vertex shader writes 1024 elements (index, frame, 20, 30) into a buffer through memexport each frame, drawn without rasterization; the title reads each frame's buffer back once its fence has passed and the check requires every element right: `bench/expected/memexport.txt`), `--cache DIR` (stream: the pack's folder), `--job-workers N` (jobs: the job system's threads, 4 by default), `--sync-io` (every file read completed inside its call), `--stream-uncompressed` (stream: the pack's LZX texture stored decompressed and read straight into its texture: assets decompressed ahead of time), `--preconverted` (the CPU textures and the stream pack's written as PC assets: linear and little-endian, fetched untiled with no swap, the renderer's untiling and swap left out; an upper bound for converting textures ahead of time), `--call-stats` (every system call counted and timed, with the table at the end; on in the jobs scene), `--packet-stats` (the command processor's ms a frame by packet and the packets a frame, the costliest first, from the ticks it counts while diagnosing, also in the JSON as `packets`; on in the gpu scene), `--samples 2|4` (msaa, 4 by default), `--pipeline-cache FILE` (the renderer's pipeline cache and its recipes beside it: the warm-up of earlier runs' pipelines, reported at the start and when every recipe is queued), `--host-msaa N` and `--scale N` (the renderer's host MSAA and resolution scale), `--gpu-latency-ms N` (each batch's completion held N ms after its submission: a GPU that far behind, deterministic), `--read-resolves` (the billboard reads the minimap's resolve through memory, a linear fetch over its destination, so each frame's texture read waits for that resolve's write into guest memory), `--any360_cpu_affinity=MASK` (kept on those processors, as the titles' option),
`--any360_gpu_device=NAME` (as `--gpu`), `--frames N`, `--warmup N` (frames before the measure, 120), `--objects N`, `--workers N`
(1-4), `--window` (each period also logs the batches' average time from submission to completion, the swapchain's recreations and the window's flags), `--startup-resize` (window: smaller, minimized, restored and its size back during the first second, each step a swapchain recreate), `--present-immediate` (window: presents without waiting for vblank), `--minimized` (window: minimized 300 ms after it opens, for the rest of the run), `--gpu NAME`, `--sync-renderer` (no asynchronous renderer), `--sync-pipelines` (every pipeline
compiled before its draw), `--report-seconds S`, `--json FILE`, `--check FILE`, `--write-expected FILE`.

## The report

- Every period (5 s): the two lines titles write, so `tools/frame_lows.py` reads a bench run as it reads a game's:
  `Any360: <fps> FPS; per frame: <n> draws, ...` and `Any360: <fps> FPS with the diagnostics off (bench); frame times:
  median ..., 10% low ..., 1% low ...; slowest frame ...; <n> MB private; CPU <n>% of a core, <n>% of the <n> allowed
  (mask ...); GPU <n>% (system), <n>% (batches)`, the usage text every runtime writes (`any360/host/usage.h`), which
  `tools/frame_lows.py` turns into CPU%, GPU% and FPS per CPU% and per GPU%.
- At the end, a line of the renderer's paths a frame: resolves by kind (on the GPU, read back, depth, written back
  later), the MSAA sample paths (host samples resolved, dropped and given back; 2x drawn as views: copies between
  rows and layers), EDRAM copies between surfaces and the GPU's time by kind of work. The msaa scene adds its tiles,
  its queries a frame, those the title read, those already answered a frame later, and the samples they passed.
- At the end, over the measured frames: FPS, median, 10% and 1% lows, slowest frame; the same usage (CPU% of a core and
  of the allowed processors, GPU% as the system counts it and as the renderer's batches measure it), FPS per CPU% and per GPU%, private memory; ms a frame of
  the title's main and render threads (their waits excluded), the command processor, the renderer's thread, the
  renderer's draws (textures, shaders, pipelines, guest memory, submit), resolves, swaps and the GPU; per frame the
  draws, resolves, texture uploads, pipelines, system calls, watched writes and host allocations; the hashes of the
  command stream and the audio. `--json` writes the same figures (`per_frame.host_allocations`,
  `per_frame.host_allocated_bytes`).
- Host allocations: `operator new` calls and their requested bytes, every thread of the process (the title's, the
  command processor's, the renderer's, audio), per frame over the measured frames, and per frame in each period's
  first line (`<n> host allocations (<bytes> bytes)`, warm-up included in the first periods). They come from
  `any360/sys/alloc_meter.h` (`ProcessAllocations`). The C runtime's `malloc` called directly and the Vulkan driver's
  own allocations are not counted.
- A/B runs follow `docs/perf/` and the `any360-perf-step` skill: 5 or more runs a variant, alternating, the same
  options, on the resources the session was given, and also on the small configuration (2 cores, the Radeon iGPU).

## Tests

`any360_bench --frames 240 --check bench/expected/<scene>.txt` runs in `layer\sys\test.ps1` for each scene (`city.txt`,
`msaa2.txt`, `msaa4.txt`, `stream.txt`, `jobs.txt`), and each scene again under the Vulkan validation layer on each GPU given (0 validation
messages). The msaa scene also checks that the title read every occlusion query; the stream scene, that no read, wait, completion, decompression or attribute/open/close call failed, that every frame made its four reads and its LZX texture, that every byte the title received (after decompression) hashes as expected, and that the streamed textures were uploaded again; the jobs scene, that every job of every frame was done, its results the same as computed
again without the job system (they depend only on the frame and the job, not on which worker ran it or when), and
that the periodic timer expired. It checks that every frame was swapped and no draw failed,
that the title is deterministic (the command stream's and the audio's hashes), that the CPU's texture writes reached
the renderer through the write watch, that the last frame matches the expected picture (a 32x18 thumbnail, 12 of 255
at most apart: GPUs filter differently) and that the process's memory stays bounded.
`--write-expected FILE` writes a scene's expected values after a change that is meant to change them.
The xma scene runs the same way (`xma.txt`), and also checks that every voice had its 256 samples every audio frame
and that the streaming voices refilled their buffers. Two unit tests run without the bench: `bench_xma_tests` (the
encoder's streams decoded frame by frame and through a context: SNR bounds for tones, noise and a mix, silence decoded
to zeros, packet headers, a frame spanning two input buffers, a loop played three more times) and
`bench_xma_voices_tests` (the sound engine through any360::sys's exports for 600 audio frames: no voice short, every
voice within an SNR bound of its clip at the decoder's delay, two runs mixing the same frames).

## Sizes, switches and counts

**The small configuration is `0x5000`** (processors 12 and 14, two cores of the Radeon's lane) since 2026-12-24. Results
before that ran on `0x3` and are not comparable with it. `tools/bench_history.py` records each run's mask, keeps the old
results as they are (no mask recorded: `0x3` on the small lane) and never puts two masks on one chart.

| Option | Effect |
|---|---|
| `--size WxH` | The guest frame's size (1280x720). 1920x1080 needs 15.8 MB of EDRAM's 10 MB, so it is drawn in 2 predicated bands of 544 and 536 rows, each cleared, drawn and resolved in turn. For the scenes that draw the plain city: city, jobs, xma, stream, kernel, xdk, load. The others refuse it |
| `--scale N` | The renderer's resolution scale: `--scale 2` shows the 1280x720 frame at 2560x1440 |
| `--vblank-hz N` | The vertical blank's rate (60). The title counts the interrupts and never waits for one: the frame rate does not follow it |
| `--window --present-immediate` | A swapchain that does not wait. The report gives the present mode obtained; the run fails when it is FIFO |
| `--set SWITCH=VALUE` | One switch of any360::sys, under its option's name without `any360_`; `--list-switches` prints them with the bench's value and the titles' |
| `--as-titles` | Every switch as a title runs with it. Without it the bench keeps any360::sys's own defaults: spin pacing, idle backoff and yield pacing off, waits looking every millisecond, where the titles' options turn them on and look every 16 |
| `--unit-counts FILE` | The GPU units and system calls the run used, for `tools/bench_coverage.py --counts FILE...`. A diagnostic: the run is not a timed one |

Every check that needs no expected file runs in every run and fails it (exit code 1), with or without `--check`: every
frame swapped, no draw failed, every answer right, no native declined to the original, every export and probe texel as
written. `--check` adds the hashes, the picture and the memory bound. A run with a failed check writes no `--unit-counts`
file.

**The 1920x1080 frame is not the 1280x720 frame at another size.** Its command stream differs: two bands, predicated
draws, some of them in both bands. Compare 1920x1080 with 1920x1080 and 2560x1440 (720p at scale 2) with itself. The
bench prints it with every such run.

The JSON holds, besides the figures printed: the guest and shown sizes, the bands, the present mode, the processor mask,
FPS per CPU% and per GPU%, every switch and `ANY360_*` variable, and the tables of calls (`system_calls`,
`kernel_groups`, `load_groups`, `xdk_groups`: count, ns, bytes and allocations of the calling thread) and of packets.
`bench_report_tests` checks these pieces without a GPU.

## Progress across commits

`tools/bench_history.py` builds the bench at each milestone of `docs/perf/bench-history/commits.txt`, runs them
round-robin under the same conditions and charts FPS, 1% low and median frame time per commit:
[docs/perf/bench-history/README.md](perf/bench-history/README.md). Add a milestone line when a step lands, build it,
run it with the others and chart again.
