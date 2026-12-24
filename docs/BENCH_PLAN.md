# The bench over every native: coverage and plan

What `bench/` exercises of Any360's natives today, what an extensive run has to report, the scenes to add, and the
command that runs it all. Read at commit `da53b53d` (2026-12-23), the figures at `7b4dd9ea` (33 messages and 4 stubs in the database). `docs/BENCH.md` describes the bench as it is.

Marks used below: **read** (in the code, the database or an archive), **inferred** (computed or estimated from what
was read), **open** (not established). The coverage figures are those `tools/bench_coverage.py` printed on 2026-12-24 (its
unit test: `tools/test_bench_coverage.py`, ctest `tools_bench_coverage_tests`). A unit the database gives as "stub" is listed apart and never counted; an
application message (kind "message") is a unit of its own, found by the number the bench sends.

## 1. Coverage

| Section | Native | Exercised | Timed | Not found | Cannot tell |
|---|---:|---:|---|---:|---:|
| GPU units | 285 | 41 | 21 by packet kind (`--packet-stats`), 20 by the frame only | 122 | 122 |
| XDK library functions | 297 | 30 | 30 by group, 0 by call | 265 | 2 |
| System calls | 872 | 142 | 142 by call (`--call-stats`; on by default in `jobs` only), 78 of them also by group | 730 | 0 |
| System calls a known title imports | 443 | 137 | 137 by call | 306 (80 of them network) | 0 |
| CPU instructions | 0 of 1,842 | - | - | - | - |

"Not found" is certain only as far as the sources name what they use: see "What static reading cannot tell".

### GPU units

| Family | Native | Exercised | Not found | Cannot tell | Exercised units |
|---|---:|---:|---:|---:|---|
| command processor | 43 | 21 | 22 | 0 | type 0, type 2 and XE_SWAP (written by `VdSwap`), INDIRECT_BUFFER, SET_CONSTANT, DRAW_INDX, DRAW_INDX_2, IM_LOAD_IMMEDIATE, MEM_WRITE (every scene); EVENT_WRITE_ZPD, SET_BIN_MASK, SET_BIN_SELECT (`msaa`); IM_LOAD, LOAD_ALU_CONSTANT, REG_RMW, WAIT_REG_MEM, INVALIDATE_STATE, SET_BIN_{MASK,SELECT}_{LO,HI} (`gpu`) |
| vertex formats | 15 | 9 | 6 | 0 | k_32_32_32_32_FLOAT, k_32_32_FLOAT (every scene); k_32_32_32_FLOAT, k_32_FLOAT, k_8_8_8_8, k_2_10_10_10, k_16_16_16_16, k_16_16_FLOAT, k_16_16 (`gpu`) |
| vector ALU | 30 | 4 | 26 | 0 | kMax, kMul, kDp4, kMad |
| scalar ALU | 50 | 1 | 49 | 0 | kRetainPrev (the idle form) |
| control flow | 16 | 4 | 12 | 0 | kNop, kExec, kExecEnd, kAlloc |
| shader fetch | 9 | 2 | 7 | 0 | kVertexFetch, kTextureFetch |
| texture formats | 42 | - | - | 42 | about 12 by reading `docs/BENCH.md` and the comments |
| render target formats | 14 | - | - | 14 | about 7 by the same reading |
| primitive types | 11 | - | - | 11 | 5 by the same reading: point, triangle and rectangle lists, triangle strip, quad list |
| render features | 55 | - | - | 55 | not counted |

Missing units the captures of 7 titles use most (`db/gpu_usage.json`): k_10_11_11 vertices (38,685 uses, 1 title),
k_16_16_16_16_FLOAT vertices (23,814, 3 titles), EVENT_WRITE (23,292, 7), EVENT_WRITE_EXT (18,448, 4), EVENT_WRITE_SHD
(4,351, 7), INTERRUPT (649, 7). `city.cpp` names the three EVENT_WRITE packets only where `records` parses PM4. The
captures do not count shader opcodes, so the ALU and control flow units have no usage rank.

### XDK library functions

| Library | Native | Exercised | Cannot tell | Unit bench in `docs/perf/functions.json` |
|---|---:|---:|---:|---:|
| D3D | 210 | 5: resource AddRef, Release, GetType, texture dimensions, format block | 0 | 39 |
| CRT | 59 | 20 | 1 (`strlen (words)`) | 34 |
| XAudio | 11 | 0 | 0 | 10 |
| XAPI | 10 | 4: XMemCpy, XMemSet, GetLastError, SetLastError | 0 | 6 |
| Lionhead | 3 | 0 | 0 | 3 |
| Havok | 2 | 1 (`strcmp`) | 1 (`strlen`) | 2 |
| libpng, zlib | 2 | 0 | 0 | 0 |

- All of them run in the `xdk` scene, as C++ calls. The binding a title goes through (registers, checks, fallback to
  the original) is not on the path.
- The unit bench column counts what the index joins by name or by the `perf` lists of `db/xdk_seed.json`. It is a
  lower bound: `host_d3d_limit_bench` has rows under other names, and `xdk_zlib_bench` and `xdk_libpng_bench` exist
  though the index has no row under the database's names.
- `records` writes 0x7E records by hand. It does not call the D3D natives that write them in a title.

### System calls

Imported by a known title, native, and exercised, by group: network 0 of 80, threading 40 of 64, io 9 of 28, video 10
of 26, rtl 12 of 23, ui 0 of 21, memory 9 of 21, crypt 0 of 20, XMA 17 of 20, user 6 of 18, info 5 of 13, content 4 of
13, objects 4 of 12, strings 2 of 9, audio 3 of 8, modules 1 of 8, messages 4 of 7, input 3 of 7, USB camera 0 of 6,
voice 0 of 5, debug 0 of 4, notify 2 of 4, content device 1 of 4, io info 3 of 3, enumerators 1 of 3, tasks 0 of 3,
media 0 of 3, devices 0 of 2, background download 0 of 2, xconfig 1 of 1, and 0 of 5 in five groups of one.
`sys_abi_bench`'s archives have a measure for 123 of the 443, and for 312 of the 872.

### What static reading cannot tell

- Texture, render target and primitive formats, and render features: the bench writes them as numbers in registers.
- Which of two natives a shared function stands for (`xdk::CrtStrlen`).
- Whether a call in the sources is reached with the options of a run, and how often.
- Which path inside a native ran: a call the native declines, a format the renderer converts on the CPU.
- The scene of a GPU unit: `city.cpp` builds every scene, so the tool holds a short table for the units one scene adds.

A run's counts settle these. The bench gets `--unit-counts FILE`: system calls from `call_count`, packets from the
command processor, and the draw and resolve state read as `gfx_replay --features` reads it
(`TracingRenderer::Fingerprint`, moved to a shared file). `tools/bench_coverage.py --counts FILE` takes them over the
static reading. Counting is a diagnostic: a counted run is never a timed one.

A scene that calls library functions names them in a `kNativeNames` table with the database's names, as the kernel
scenes name system calls in `kImportNames`. The tool joins on it, so a new native with no scene shows as "not found".

## 2. What an extensive run reports

Piece 0 writes the options and JSON fields named below (`docs/BENCH.md`, "Sizes, switches and counts"); it is not
built yet. "Before" is the bench before it.

| Figure | Before | Piece 0 |
|---|---|---|
| Average, median, 10% and 1% lows, slowest frame | printed and in the JSON | - |
| CPU% (of a core, of the allowed ones), GPU% (system, batches) | printed and in the JSON | - |
| FPS per CPU%, FPS per GPU% | printed | in the JSON |
| Private and peak memory | printed and in the JSON | - |
| Host allocations and bytes a frame | printed and in the JSON | - |
| ns a system call | `--call-stats` prints it | on in a separate, untimed-FPS run; in the JSON |
| ns a call of a library function | by group in `xdk`, `kernel`, `load` | by group in the JSON; by function in the scenes to come |
| Bytes and allocations a call | missing in every scene | `ThreadAllocations()` around each batch, as the unit benches do |
| 1440p | `--scale 2` (the 1280x720 guest frame at twice its size) | - |
| 1080p | **missing**: the guest size is fixed and the scale is a whole number | `--size 1920x1080` |
| Uncapped: frame limiter | the title has none | say so in the JSON |
| Uncapped: vblank | fixed at 60 Hz; the title counts interrupts and does not wait on them | `--vblank-hz`, reported; the `d3d` scene's swap must not wait on it |
| Uncapped: present mode | headless runs present nothing; `--window --present-immediate` prefers IMMEDIATE | report the mode obtained, and fail a timed run that got FIFO |
| NVIDIA, Radeon iGPU | `--any360_gpu_device` | - |
| Small configuration | `--any360_cpu_affinity=0x5000`, Radeon | - |
| Switches in force | missing | every `ANY360_*` variable set and every switch's value, in the JSON |
| Steam Deck | later | the same JSON |

**1080p is drawn in bands (decided 2026-12-24).** A 1920x1080 guest frame at 32-bit colour and depth needs 15.8 MB of EDRAM's 10 MB, so
it renders in 2 predicated bands, as `msaa` does at 2x: a real 1080p frame, but not the same command stream as the
1440p one. A/Bs at one resolution stay valid; the two resolutions are not one curve. The alternative, a 720p frame
presented at 1080p, measures 720p rendering. Every report says that the two resolutions are not the same scene at
another size. The hdr, gpu, exports, records and msaa scenes have no 1080p frame yet.

**The small configuration's mask** is the lock file's `0x5000` (two physical cores of the Radeon's lane), where
`docs/BENCH.md` and `tools/bench_history.py` said `0x3`. Results under `0x3` are kept, not comparable, and
`bench_history.py` refuses to put them on one chart with the new ones.

**The bench's switches are not the titles' (read).** `any360_bench` keeps any360::sys's own defaults. The titles' options
(`layer/host/rexglue/src/settings.cpp`) turn spin pacing, idle backoff and yield pacing on and look at a sleeping wait
every 16 ms instead of every 1. The extensive run passes `--as-titles`; v1 and v2 results keep the bench's.

## 3. Scenes

Order: measured calls a second where a profile has them (Crackdown's `hot_functions.csv` is the only one that counts
calls; Fable II's has times only), then titles holding the function, then uses in the captures. `docs/ROADMAP.md`
ranks only what is not native yet, so it gives no order here. Sizes are lines of C++, **inferred** from the existing
scenes: about 6 a system call (`kernel_calls.cpp`, `load_calls.cpp`), 15 a library function with its model
(`xdk_calls.cpp`).

| # | Piece | What it exercises | Size | Check |
|---|---|---|---:|---|
| 0 | Report and counters | section 2's missing figures, `--unit-counts`, switches in the JSON | 500 | unit test of the JSON; counts of `city` against its known draws |
| 1 | `d3d`, state and constants | 117 render and sampler state functions, constants (B, F, I), textures, streams, shaders, declarations, viewport, targets: about 145 functions, through the PowerPC ABI | 900 | device memory hashed after each batch, against the portable reference models; the `city` picture |
| 2 | `d3d`, draws and command buffer | DrawIndexedVertices, DrawVertices, Begin*Vertices, DrawVerticesUP, the flushes, shader linking, ring, segments, fences, swap, queries: about 45 functions | 1,200 | command stream hash, in PM4 and in records; the last frame against `city.txt` |
| 3 | `d3d`, tiling, resolves, clears, locks | BeginTiling to EndTiling, Resolve, Clear, locks, CreateTexture: about 20 functions | 700 | the last frame against `msaa2.txt` |
| 4 | `gpu`, packets and vertex formats | EVENT_WRITE, _EXT, _SHD, INTERRUPT, WAIT_*, COND_WRITE, SET_CONSTANT2, SET_SHADER_CONSTANTS, the 6 vertex formats | 450 | values the packets write, read back; the picture |
| 5 | `formats` | every native texture format sampled, every render target format drawn and resolved, primitive types, in a grid of probes | 700 | each probe resolved to memory and compared with a value computed on the CPU |
| 6 | `shaders` | 26 vector and 49 scalar opcodes, 12 control flow forms, 7 fetches, in the scene's pixel load | 600 | probes against values computed on the CPU, one small evaluator an opcode (**open**: whether `gfx_render_tests` can share its tables) |
| 7 | `kernel`, second half | threading, memory, io, objects, rtl, strings, video, messages, tasks: about 100 calls | 700 | known answers and round trips, as today |
| 8 | `audio` | XAudio mix, ramp, fills, reverbs, I3DL2, XMA submit, driven from the audio callback | 500 | output hashed and compared with the reference models |
| 9 | `middleware` | CRT math, parsing, character classes, XMemDecompressStream, inflate, PNG filters, fibers, Lionhead decoders on generated streams | 500 | round trips and reference models |
| 10 | `net` | 84 socket and XNet calls on the loopback, beside the frame | 500 | bytes echoed; no outside host |
| 11 | `load`, second half | user, content, info, crypt, voice, input: about 60 calls | 400 | known answers; published test vectors for crypt |

In all about 7,650 lines, more than the bench has today (5,838 in `bench/src`). Pieces 0, 1 and 2
cover what titles call most.

**Why `d3d` comes first (read).** Calls a second in Crackdown's profile: dirty float constants 136,349, dirty words
106,505, XMemSet 65,310, SetSamplerState Mag and MinFilter 64,588 each, SetPixelShaderConstantF 62,669, window scissor
packets 61,328, FlushFetchConstants 52,553, AlphaBlendEnable 37,550, resource AddRef 31,195 and Release 29,188,
DrawIndexedVertices 29,025, FlushShaders 23,696, BeginVertices 22,774. Of these the bench calls XMemSet, AddRef and
Release.

**What the `d3d` scene needs.** The draw natives live in the ReXGlue host layer (`d3d_draw.h`), take the device's
layout from `SetD3dLayout` and call the title's runtime through `g_runtime`, a table of guest functions. The scene
defines a synthetic device in the default `D3dLayout`, fills the table with Any360's own natives and small guest
functions of the bench, and generates its own shaders and tables. `host_d3d_ring_bench` already runs part of this on
plain memory.

**The table can be filled without a title's code (read, not yet linked or run).**
- The state setters and getters, constants and binders (piece 1) do not go through the table. `D3dState<Kind>`, the
  handler a title's binding runs, needs the guest memory, the native mode, the layout, the registers and an `original`.
- The table's entries are plain `void(PPCContext&, uint8_t*)` pointers and guest addresses. The host layer's own tests
  already fill 14 of them with stand-ins (`host_d3d_ring_tests`, `host_d3d_ring_bench`) and none checks where a pointer
  comes from.
- The tables and floats a title has in its image (the sampler filter table, the zero, the blend scales, the whole-screen
  viewport and scissor, the resolve's and the clear's shaders) are layout fields or guest addresses: the bench writes
  its own in its memory and points to them.

That covers piece 1. Piece 2 needs a list entry by entry (Any360's native, a stand-in and what it does, or data the bench
makes): a stand-in that does nothing fills the table without running what a title runs.

So piece 1 calls the title's handlers, through a function pointer, on the PowerPC registers. It differs from a title in
two ways the report must state: `original` is a function of the bench that counts the call as declined (never as
exercised), and the constants a title reads from its image are the bench's. **Open:** the draws written as records.
`DrawRecords()` asks `GraphicsBound()`, which only the host layer's own start sets, so through the handlers the bench
gets PM4 unless it calls the natives with `records` itself. Linking `any360_host_rexglue` into the bench is untried.

**Not in any scene:** calls that end or stop the title (KeBugCheck, HalReturnToFirmware, XamLoaderLaunchTitle,
ExTerminateThread outside a thread's end), dialogs (the 21 ui calls), and devices the machine may not have (USB
camera). They stay in the per-call table, or are listed as excluded with the reason.

### Frame scene or per-call table

A function goes in a frame scene when titles call it each frame and its cost depends on its neighbours (caches, locks,
the GPU). Its cost alone goes in the per-call table, which runs the existing unit benches and adds none.

| Functions | Frame scene | Per-call table |
|---|---|---|
| D3D state setters, constants, binders | `d3d`: the title's mix | `host_d3d_limit_bench` (the original through the ABI, on a title image of the owner), `xdk_d3d_bench` |
| D3D state getters (48) | a few in `d3d` | `host_d3d_limit_bench` |
| D3D draws, flushes, ring, segments, tiling, resolves | `d3d` | `host_d3d_ring_bench`, `host_d3d_limit_bench` |
| D3D creation and locks | `d3d`, a few a frame | `host_d3d_texture_tests` bench |
| memcpy, memset, XMemCpy, XMemSet, strings | `xdk` (exists) | `xdk_crt_bench`, `xdk_crt_limit_bench` |
| CRT math | `middleware` | `xdk_crt_math_bench` |
| Character classes, parsing, `_add_exp` family | no: a few ns, no shared state | `xdk_crt_limit_bench` |
| XAudio | `audio` | `xdk_xaudio_*_bench` |
| XAPI fibers, last error | `middleware`; last error in `xdk` | `xdk_xapi_bench` |
| XMemDecompressStream, inflate, PNG, Lionhead | `middleware` | `xmem_stream`, `xdk_zlib_bench`, `xdk_libpng_bench`, `lionhead_*_builds_tests` benches |
| System calls in contention (locks, waits, io) | `jobs`, `stream`, `kernel` | `sys_abi_bench`, `sys_kernel_bench`, `sys_step12_bench` |
| One-shot system calls (user, content, info, ui) | `load`, except ui | `sys_abi_bench`, `xam_abi_bench` |
| Crypt | `load` | `host_crypt_bench` |
| PM4 packets | `gpu`, `records` | `gfx_cp_packet_tests --bench` |
| Renderer paths | all | `gfx_bind_bench`, `gfx_draw_bench`, `gfx_texture_view_bench`, `gfx_fsr_bench` |
| Formats and shader opcodes | `formats`, `shaders` | no: they have no call |

The original code never enters `bench/` (no game code there): scenes check against hashes and reference models, and the
comparison with the original, through the PowerPC ABI, stays in the unit benches that take a title image.

### CPU instructions

0 of 1,842 are native, so there is nothing to run. The room left: the tool has the section and lists an instruction as
soon as one is native; `--unit-counts` takes any unit id; the report has a CPU section that says "none native".

## 4. Switches

One A/B is the base against one switch, same scene, runs alternating. `on` and `off` name the optimisation.

**Reachable by the bench today**, an option or a variable read by the renderer or the decoder:

| Switch | Off when | Scene that shows it |
|---|---|---|
| asynchronous renderer | `--sync-renderer` | all |
| asynchronous pipelines | `--sync-pipelines` | city, first seconds |
| pipeline cache | no `--pipeline-cache` | city, first seconds |
| asynchronous io | `--sync-io` | stream |
| LZX decompression | `--stream-uncompressed` | stream |
| texture conversion on the GPU | `--preconverted` (removes the work) | city |
| resolves kept on the GPU | `--read-resolves` (forces reads) | hdr |
| host MSAA | `--host-msaa N` | msaa |
| records instead of PM4 | scene `records` against `city` | city |
| 2x surfaces as views | `ANY360_2X_AS_ROWS` | msaa 2x |
| view resolves | `ANY360_VIEWS_RESOLVE_ROWS` | msaa 2x |
| view loads by draw | `ANY360_VIEWS_LOAD_COPY` | msaa 2x |
| rows copied by draw | `ANY360_ROWS_COPY_IMAGE` | msaa 2x |
| clears by draw | `ANY360_CLEAR_ATTACHMENTS` | msaa |
| depth copies | `ANY360_DEPTH_COPY_IMAGE` | gpu |
| half-bias resolve in one pass | `ANY360_HALF_BIAS_TWO_PASSES` | hdr |
| sample pool | `ANY360_NO_SAMPLE_POOL` | msaa |
| fused depth | `ANY360_NO_FUSED_DEPTH` | city |
| unrestricted depth range | `ANY360_NO_DEPTH_UNRESTRICTED` | gpu |
| texture index | `ANY360_TEXTURE_INDEX=linear` | stream, hdr |
| static texture signs | `ANY360_TEXTURE_SIGNS_DYNAMIC` | city |
| implicit LOD sampling | `ANY360_EXPLICIT_GRADIENTS` | city |
| structured loops, jumps | `ANY360_STRUCTURED_LOOPS=0`, `ANY360_STRUCTURED_JUMPS=0` (jumps are on by default on RADV only: elsewhere `=1` turns them on) | shaders (new) |
| multiply and dot rules | `ANY360_ZERO_MULTIPLY=min` or `compare`, `ANY360_DOT_RULE=0` or `1` (the default follows the driver) | shaders (new) |
| D24S8 depth | `ANY360_DEPTH_D32S8` | city |
| guest MSAA | `ANY360_GUEST_MSAA_ONE_SAMPLE` | msaa |
| upscaler | `ANY360_UPSCALE`, `ANY360_FSR_SHARPNESS` | city, in a window |
| SIMD in XMA | `ANY360_XMA_SCALAR`, `ANY360_XMA_NO_SIMD` | xma |

A variable with no value shown is set to 1. Some of these change the picture as well as the cost (multiply rules, guest MSAA, sampling, upscaler): their
A/B reports the picture's difference beside the times.

**In `any360::sys` but out of the bench's reach**: each is a setter the ReXGlue host calls from a setting. The bench
needs one generic option, `--set name=value`, onto the same setters (in piece 0):
`SetWaitLook` (sys_wait_look_ms, sys_wait_first_look_ms), `SetIdleBackoff`, `SetYieldPacing`, `SetSpinPacing`,
`SetKeepHostFiles`. Scenes: jobs, kernel, stream.

**Reachable with the `d3d` scene**: any360_d3d_native_draws, d3d_records, d3d_native_draw_helpers, direct_submit,
native_segments, native_tiling, d3d_native_refcounts, d3d_wait_sleep, d3d_wait_longest_us. `any360_xdk_natives` off
means the title's own code, which the bench does not have: it stays an in-game A/B.

## 5. The single command

```
python -I tools/bench_all.py --step <name> [--profile full|quick] [--config nvidia,radeon,small] [--ab all|<switch>,...]
                             [--exe PATH] [--resume]
```

- **Runs**: per configuration, every scene at 1080p and 1440p, 5 runs, round-robin over the scenes so that the
  machine's drift spreads over all of them. Frames a run are set per scene and configuration to last about 15 s, then
  fixed. Then one untimed pass with `--call-stats --packet-stats --unit-counts`, then the unit benches, then the A/Bs
  asked for (base and switch alternating, rank test of `tools/frame_lows.py`).
- **Built on** `tools/bench_history.py`'s runner and JSON records, whose machine table moves to a shared module with
  the lock file's masks. It builds nothing: it takes an executable, and refuses one whose version is not the
  checkout's.
- **Validity**: a run fails if its check fails, a present mode is FIFO, the mask or the GPU is not the one asked, or
  its FPS sits on a cap (30, 60, the vblank rate). Failed runs are listed in the report, never dropped in silence.
- **Interrupted**: each run writes its own JSON; `--resume` skips those already there. A stop ends the current child
  process by its id.
- **Report**: `docs/perf/archive/<date>-<step>/NOTES.md` (conditions, version, drivers, masks, switches; one table a
  configuration and resolution; the per-call table: ns, bytes, allocations, original when measured; A/Bs with their
  rank tests; the coverage summary and what is missing), `runs/*.json`, `summary.json`, and the line in
  `docs/perf/README.md`. `tools/perf_index.py` learns to read `summary.json`.
- **Size**: about 600 lines of Python and 250 of tests.

### Lanes and duration

| Configuration | Processors, GPU | Lane | Full profile |
|---|---|---|---:|
| nvidia | 0xFF, NVIDIA | A | 73 min |
| radeon | 0xF000, Radeon | B | 73 min |
| small | 0x5000, Radeon | B | 73 min |
| per-call table | 0x00F0 | A | 15 min |

- **Inferred**: 22 scene variants (15 today, 7 new) x 2 resolutions x 5 runs x 20 s (15 s measured, 5 s to start and
  warm up). Nothing was timed for this plan. The 5 s and the per-call table's 15 min are guesses until the first run.
- **By GPU**: NVIDIA 1 h 30 with the per-call table, Radeon 2 h 30. Together about 4 h.
- **Booking**: the final figures take `-Lane AB` for the whole time. Lane A's and lane B's runs share the memory and
  the iGPU renders from it, so running the two at once would change both. `quick` (1440p, 3 runs) is 22 min a
  configuration and can take one lane.
- **Today's scenes only**, 1440p, 5 runs: 25 min a configuration.
- **A/Bs**: 200 s a switch, scene and configuration (2 x 5 runs of 20 s). The 28 rows above on one scene each: about
  1 h 35 a configuration. They are booked apart from the full run.
- Speeds the frame counts start from (**read**, archives of 2026-12-07 to 12-22, `--scale 2`): NVIDIA city 640-890
  FPS, gpu 420-720, exports 303, exports-stream 275; Radeon with 2 processors city 170-182, gpu 172-197, exports 113.

## 6. Order of work

1. Run the coverage tool and its test, correct the figures above, land them.
2. Piece 0 and `tools/bench_all.py` on today's scenes: the first complete report, and measured durations.
3. Pieces 1 and 2, then 4, then the others in the table's order. Each lands with its expected values, its suite entry,
   its validation-layer run on both GPUs and a new run of the command.
4. Scenes are added to a new bench version, `v3`: `v1` and `v2` keep their meaning and their history.
