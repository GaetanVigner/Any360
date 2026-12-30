# Any360: design

Any360 is a toolkit for turning an Xbox 360 game into a **portable native codebase**: a decompilation project in the
sense of [awesome-decomp-games](https://submitgame.github.io/awesome-decomp-games/), that builds for Windows, Linux,
macOS, Android, x86-64, ARM64 and, in the end, WebAssembly, from reconstructed source and the player's own copy of the
game's data. It is to Xbox 360 titles what [AnyPS5](https://boykopovar.github.io/AnyPS5/progress.html) is to PS5
titles: the system calls, GPU and CPU semantics a game needs, implemented once and reused title after title, with a
progress page that says how much of each title is native.

[ReXGlue](https://github.com/rexglue/rexglue-sdk) is the **starting point, not the destination**. A ReXGlue static
recompilation gives a running game on day one: that running game is Any360's scaffold and its oracle, the thing every
native replacement is checked against. The goal is a game that no longer links the ReXGlue runtime, the GPU emulation
or the generated PowerPC-context code at all.

Started from the [Crackdown port](https://github.com/GaetanVigner/CrackdownRewrite) (ReXGlue v0.10.0); fourteen titles
are on Any360 now (`titles/`). This document says what the path is, what Any360 holds, what each game's repository
holds, and how progress is counted. Where each title and each function stands: the [progress page](progress.html),
[ROADMAP.md](ROADMAP.md) and [NATIVES.md](NATIVES.md).

Rules that do not change: Any360 holds no game data (no executables, assets, ISOs, extracted files) and no recompiled
output. The reconstructed source of a title lives in that title's own repository, as decompilation projects do; Any360
holds the toolkit, the system layer, the renderer, and reports made of counts, hashes, addresses and public API names.
ReXGlue is BSD 3-Clause and so is Any360 ([LICENSE](../LICENSE), [NOTICE.md](../NOTICE.md)).

## 1. The path: from static recomp to native codebase

```text
stage 0  static recomp (ReXGlue)     generated PPC-context C++ + rexruntime (kernel) + rexgpu-xenos (Xenos emulation)
            |  the oracle: behaviour to match, functions to test against, coverage of what the game needs
stage 1  native system layer         any360::sys replaces the kernel / XAM imports; any360::gfx replaces the GPU
            |  emulation (draw records -> Vulkan); the generated code still runs, nothing of ReXGlue's runtime does
stage 2  decompilation               function by function, sub_XXXXXXXX -> readable C++ with recovered types, each
            |  checked against the recompiled original in the sandbox; engine libraries recognised and replaced
stage 3  portable native codebase    no PPC context, no 4 GB guest memory, data converted at install time; builds for
                                     every target the platform layer supports, WebAssembly included
```

Each stage is measurable per title, and the stages overlap: a title runs on stage 1 for its system calls and graphics
while its own code is still the recompiled one.

### Stage 0: the static recomp as scaffold and oracle

ReXGlue translates the XEX into C++ that manipulates a PowerPC register context and a big-endian guest memory, and
links a runtime that emulates the kernel (`xboxkrnl`, `xam`) and a plugin that emulates the Xenos GPU from the PM4
stream the title's statically linked XDK D3D runtime writes. Everything the game does is visible from here:

- **what it needs**: its kernel / XAM imports and the instructions its code uses ([tools/coverage.py](../tools/coverage.py),
  reports in [coverage/](coverage/)); its GPU features at run time (census, 4.2);
- **what it does**: every function can be run in isolation in the guest sandbox against recorded inputs and outputs,
  which is how a decompiled or hand-written replacement is proven equal before it replaces the original;
- **where the time goes**: the Crackdown profiler, frame stats and draw traces found that the GPU emulation, not the
  recompiled code, is the limit (a 2007 game on four Zen 2 cores spends its frame parsing PM4 and emulating EDRAM).

The Crackdown SDK patch series (120 patches) belongs to this stage: it keeps the scaffold fast and correct while the
later stages are built on it, and it is where ReXGlue upstream can take fixes back. It is not the product.

### Stage 1: a native system layer, `any360::sys` and `any360::gfx`

The 248 (Crackdown) and 317 (Simpsons) imports are the whole surface between a title and the console. Stage 1
implements them once, portably, in Any360:

| Area | Imports (both titles) | Native implementation |
|---|---|---|
| threads, synchronisation, APCs, timers (`Ke*`, `Nt*Event`, `Rtl*CriticalSection`) | ~60 | a scheduler over host threads with Xbox semantics (priorities, affinity, alertable waits), the clock at 50 MHz time base |
| memory (`MmAllocatePhysicalMemory`, `NtAllocateVirtualMemory`, `ExAllocatePool`) | ~15 | guest address space manager (stage 1-2), then plain allocators (stage 3) |
| files and storage (`NtCreateFile`, `NtReadFile*`, `IoCompleteRequest`, STFS, `XamContent*`) | ~40 | virtual file system over the installed game data, saves and DLC in a user folder, STFS/ XContent packages read natively |
| audio (`XAudio*`, `XMA*`) | ~20 | XMA decoder (from FFmpeg's `wmapro`/`xma2`) feeding a platform mixer (SDL3 audio) |
| input (`XamInput*`, `XInputGetKeystroke`) | ~8 | SDL3 gamepads, keyboard and mouse mapping |
| video (`Vd*`) | ~15 | the renderer's ring: swaps, fences, `WAIT_REG_MEM` honoured by `any360::gfx` |
| user, profile, achievements, UI (`XamUser*`, `XamShow*UI`, `XamEnumerate`) | ~45 | local profile store, offline achievements, host dialogs |
| Xbox Live, voice (`NetDll_*`, `XNet*`, `XamVoice*`) | ~45 | the console's sockets on the host's, kept on the machine by default (a title reaches itself: Call of Duty runs a local server even in solo play); Xbox Live, voice and the rest of the network answered as offline |
| CRT and strings (`sprintf`, `Rtl*String`, `XeCrypt*`) | ~25 | the host CRT, SHA/HMAC from a small crypto library |

The coverage reports list each import with its state; stage 1 is done for a title when its import table resolves
to `any360::sys` and the binary no longer links `rexruntime`.

The GPU is the larger half. `any360::gfx` ([GFX.md](GFX.md)) reads the title's command stream in its own command
processor and renders it with Vulkan: host render targets per surface instead of EDRAM emulation, the Xenos microcode
translated to SPIR-V once and cached, textures untiled at load. The current direction ([D3D.md](D3D.md)) replaces each
title's XDK D3D runtime with native code that writes no PM4 at all (draw records, `layer/xdk/include/any360/xdk/d3d_records.h`,
submitted directly), toward a native Vulkan renderer whose primary target is small hardware (Steam Deck class).

### Stage 2: decompilation, function by function

The reconstructed source replaces the generated code one function at a time, through the same hook mechanism the
ports use (`ANY360_XDK_BIND` / `ANY360_D3D_BIND` for Any360's natives, the port's own bind macro for its own code:
the generated `sub_X` jumps to the C++ handler, which can still call the original). The workflow, run with REA (reverse-engineer-anything) on the decrypted XEX image:

1. **Structure first**: functions (ReXGlue's analysis plus `find-missing-functions.py` for pointer-only targets),
   vtables and RTTI class names (the Crackdown image has them: the engine's classes, Havok, XAudio, the XDK), the
   call graph, string references, the data layout. Output: a symbol map (address → name, class, module) kept in the
   title's repository as data, never bytes.
2. **Recognise libraries**: the XDK D3D runtime (209 functions in Crackdown, matched by signature in the Simpsons
   project), Havok, XAudio2, the CRT, zlib and friends. They are not decompiled: they are replaced by Any360's
   implementation (D3D → `any360::gfx`) or by the real library (zlib) or by a decompiled shared copy (Havok 4.x once,
   reused by every title that ships it).
3. **Decompile the game's own code** module by module (Ghidra's PowerPC decompiler, cleaned up with the recovered
   types), bind each function, prove it in the sandbox against the recompiled original on recorded inputs, and keep
   the golden file. The guest sandbox already runs leaf functions in a lazily committed 4 GB guest space; stage 2 grows
   it to functions that call others (the callees still recompiled) and to recorded memory snapshots.
4. **Count**: functions decompiled and verified / total, per module (progress page).

The pipeline that does this is [PIPELINE.md](PIPELINE.md) (`pipeline/any360.py`).

### Stage 3: the portable codebase

When the generated code is gone, so are the PowerPC context and the guest memory, and with them the two things that
keep a recomp on x86-64: the 4 GB reservation and the VMX-to-SSE intrinsics (SIMDe already covers ARM64; WebAssembly
cannot reserve 4 GB nor fault pages in). Big-endian asset data is converted once at install (the launcher already
extracts the ISO and installs updates). The platform layer is small: SDL3 for windows, input and audio; Vulkan with a
WebGPU or Metal (via MoltenVK) backend for the renderer; the CRT. Targets: Windows, Linux (Steam Deck first), macOS,
Android, WebAssembly.

## 2. What Any360 holds, what a game's repository holds

| | Any360 (this repository) | A title's repository (CrackdownRewrite and the other ports) |
|---|---|---|
| stage 0 | the pinned ReXGlue baseline and SDK patch series; the build scripts; the coverage and census tools | the game manifest, the generated code (local, never committed), the title's own patches |
| stage 1 | `any360::sys` (portable kernel / XAM semantics), `any360::gfx` (records, PM4 decoder, native renderer), the frame ABI, platform layer | the import binding table, render pass names and hooks, settings, launcher, achievements data |
| stage 2 | the symbol-recovery and decompile pipeline (REA scripts, sandbox, golden format, binding macros), shared decompiled libraries (Havok, XDK D3D) | the title's symbol map, its reconstructed source and goldens |
| stage 3 | the platform layer, asset converters' framework | the title's asset converters and build targets |
| always | progress page, per-title reports (counts, names, addresses, hashes) | the game-specific code |

## 3. How a title uses Any360

A title's repository builds against an Any360 checkout it is given (`<TITLE>_ANY360_DIR`, for example
`SIMPSONS_ANY360_DIR`), always at `origin/main` (CLAUDE.md, "Repository and sessions"). Any360 describes the title in
`titles/<title>/`: `pipeline.json` (image, generated code, port sources, for [PIPELINE.md](PIPELINE.md)), `modules.json`
(library ranges), `d3d_names.json` / `crt_names.json` and `d3d_layout.json` (what its builds of the XDK hold), and
`own_code.json` (rows proven against its own code). The title binds Any360's natives with `ANY360_XDK_BIND` /
`ANY360_D3D_BIND` and switches its system calls group by group ([SYS_BINDING.md](SYS_BINDING.md)); each switch
can be turned off at run time, so A/B comparisons against the reference stay possible.

## 4. Measuring

### 4.1 Statically: `tools/coverage.py`

Inputs: a recomp's generated code (import table and the one `// mnemonic` comment per instruction) and an SDK tree.
Outputs per title: imports by library and state (implemented / stub / variable / missing in the runtime), the stubs a
native port must handle first, the `Vd*` imports, instruction families, mnemonics without a recompiler builder,
functions and how many the port replaces natively. `--compare` writes what only one title needs. At stage 1 the same
tool reports the state against `any360::sys` instead of the ReXGlue runtime.

### 4.2 At run time: the GPU census

PM4 opcodes, shader instruction families, render target and texture formats, MSAA, EDRAM aliasing, predicated tiling,
occlusion queries, memexport: collected by the stage 0 scaffold (Crackdown patches 0107 `gpu_frame_stats`, 0108/0113
draw trace) into `db/gpu.json` and `db/gpu_usage.json`, shown on the progress page as emulated / native per feature.

### 4.3 Counting rules

The unit of progress is the platform surface, not a title: `db/` lists every function a native port of any Xbox 360
game must provide (the exports of xboxkrnl / xam / xbdm, the CPU instruction ids, the statically linked XDK library
functions known by name) and the progress page counts them globally. A title contributes its imports and its
instruction mix (so that what matters first comes first) and tracks its own game-specific progress in its own repository.

- *Native* entry: implemented in this repository (`any360::sys`, `any360::gfx`, the decompilation rules;
  `layer/sys/native.json` until the sources carry the names) and verified against the reference. *Ported*: implemented
  natively in a known title's repository (`__imp__X` provided by the port), to be moved here. *Reference*: runs today only
  through ReXGlue's implementation. *Stub* / *missing*: runs nowhere. The headline percentage counts native and ported.
- *Provided* import: `REX_EXPORT` or `REX_HOOK_RAW(__imp__X)` in the runtime, or a mapped kernel variable; a stub counts
  as a stub even when the title never notices. *Native* import: implemented in `any360::sys`.
- *Handled* instruction: the opcode id the disassembler assigns to the mnemonic has a builder; extended mnemonics and
  macros count under their base opcode; branch hints are stripped; counts are static.
- *Native* function: bound to reconstructed or hand-written C++ (`REX_HOOK`, `REX_FUNC`, `*_BIND*`). *Verified*: a
  golden test proves it equal to the recompiled original. Stage 2 progress is verified native functions / total.
- *Native* render pass: validated against the emulated image at its resolve, then shown from the native renderer.
- *Component done*: in this repository, buildable, used by at least one title from here rather than from a copy.

## 5. Repository layout

The full index of the repository, its database and its tools: [REPOSITORY.md](REPOSITORY.md).

```text
any360/
  README.md  LICENSE  NOTICE.md  CONTRIBUTING.md  CLAUDE.md  VERSION
  docs/            design, rules and generated pages (progress, ROADMAP, NATIVES, perf/FUNCTIONS); archive/ for retired notes
  db/              the database: system calls, instructions, XDK functions, GPU units, natives, proofs (build_db.py)
  layer/sys/       stage 1: any360::sys, the portable kernel / XAM semantics, and the test suite (test.ps1)
  layer/gfx/       stage 1: any360::gfx, the command processor and the Vulkan renderer
  layer/cpu/       Any360's PowerPC translator (CPU.md)
  layer/xdk/       native XDK library functions (CRT, XAPI, XAudio, D3D, zlib, libpng): models, natives, tests, benches
  layer/engines/   studios' shared engine code, keyed by engine and version
  layer/host/      the glue a ReXGlue-built title links (binds, self-tests, settings)
  bench/           any360_bench, Any360's own benchmark title (BENCH.md)
  pipeline/        stage 2: the REA / Ghidra pipeline (PIPELINE.md)
  sdk/             stage 0: rexglue-sdk/baseline.env and the patch series (SDK.md)
  titles/<title>/  per-title data: pipeline.json, modules.json, names, layouts, own_code.json
  tools/           build_db.py, progress_page.py, push.py, perf_index.py and the other tools
  cmake/           shared CMake helpers (test classes, title icons)
  packaging/       docker-stream (the N100 container)
```
