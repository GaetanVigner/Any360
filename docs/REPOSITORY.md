# What is in this repository

The pieces of Any360 and how to run its tools. The overview is in the [README](../README.md); the path from static recomp to native codebase in [DESIGN.md](DESIGN.md).

## Contents

| | |
|---|---|
| [CONTRIBUTING.md](../CONTRIBUTING.md) | How to write a change that meets the project's bar: migrating a function, tests, benches, proofs, the database, landing |
| [AGENTS.md](../AGENTS.md) | The rules every agent shares, in short: the current phase, what a finished item has, trees, coordination, the machine |
| [CLAUDE.md](../CLAUDE.md) | The owner's working rules for every session (people and agents) |
| [docs/DESIGN.md](DESIGN.md) | The path from static recomp to native codebase; what Any360 holds and what a game's repository holds; how a title uses it; counting rules |
| [db/](../db/) | **The database**: every function of the Xbox 360 platform surface a native port must provide, whatever the title: [system_calls.json](../db/system_calls.json) (2,947 exports of xboxkrnl / xam / xbdm) with what each call was checked by, recorded by family in `db/system_call_proofs/` ([tools/system_call_proofs.py](../tools/system_call_proofs.py)), [instructions.json](../db/instructions.json) (1,842 CPU instruction ids), [xdk.json](../db/xdk.json) (statically linked XDK library functions, from [xdk_seed.json](../db/xdk_seed.json)), [gpu.json](../db/gpu.json) and [gpu_usage.json](../db/gpu_usage.json) (GPU units), [natives.json](../db/natives.json), [native_bindings.json](../db/native_bindings.json) and [native_proofs.json](../db/native_proofs.json) (what each title binds and what proves it), [library_progress.json](../db/library_progress.json), [roadmap.json](../db/roadmap.json); built by [tools/build_db.py](../tools/build_db.py). [db/libs/](../db/libs/) holds the library inventories and each title's queue (`QUEUE-<title>.md`, [tools/library_inventory.py](../tools/library_inventory.py)) |
| [docs/progress.html](progress.html) | Global progress page: one square per system call, instruction id, XDK function and GPU unit, the known titles as sources, toolkit by stage, history ([progress.json](progress.json), [progress.svg](progress.svg)) |
| [docs/ROADMAP.md](ROADMAP.md) | Everything not native yet (ReXGlue's `reference` included), most called first, by area ([tools/native_roadmap.py](../tools/native_roadmap.py)) |
| [docs/NATIVES.md](NATIVES.md) | Every native a port can bind, with its bind line, its proofs per title and the traps per build ([tools/native_catalogue.py](../tools/native_catalogue.py)) |
| [docs/ENGINES.md](ENGINES.md) | Engines and middleware of each title, and the functions with a known name ([tools/engines.py](../tools/engines.py), `db/engines.json`) |
| [docs/NATIVES_TRACKING.md](NATIVES_TRACKING.md) | Every Any360 native a title does not run yet, why, and who brings it back (CLAUDE.md, "Doing the work") |
| [docs/NATIVE_FUNCTIONS.md](NATIVE_FUNCTIONS.md) | The rule every native library function follows: model, tests, bench, proof, registration |
| [docs/perf/](perf/README.md) | The 100x-or-limit rule and the archive of every measured step; [FUNCTIONS.md](perf/FUNCTIONS.md) lists each measured function's latest time and memory a call ([tools/perf_index.py](../tools/perf_index.py)); [gpu-functions.md](perf/gpu-functions.md) the GPU functions' cost a frame |
| [docs/coverage/](coverage/) | Source reports per known title (what feeds the database), one per title, and [BLOCKERS.md](coverage/BLOCKERS.md), the functions blocking a title ([tools/coverage.py](../tools/coverage.py)) |
| [layer/sys/](../layer/sys/) | **`any360::sys`**, the native system layer: portable C++ implementations of the system calls ([include/any360/sys/](../layer/sys/include/any360/sys/)), their PowerPC ABI adapters ([ppc/exports.cpp](../layer/sys/ppc/exports.cpp)), their oracles and the whole test suite ([test.ps1](../layer/sys/test.ps1)) ([docs/SYS.md](SYS.md), [SYS_BINDING.md](SYS_BINDING.md), [SYS_STUBS.md](SYS_STUBS.md)) |
| [layer/gfx/](../layer/gfx/) | **`any360::gfx`**: the command processor and the Vulkan renderer ([docs/GFX.md](GFX.md)); captures and replays ([docs/CAPTURE.md](CAPTURE.md)) |
| [layer/xdk/](../layer/xdk/) | Native XDK library functions shared by every title: C runtime, XAPI, XAudio, D3D, zlib, libpng; their reference models, unit tests and benches ([docs/NATIVE_FUNCTIONS.md](NATIVE_FUNCTIONS.md), [docs/D3D.md](D3D.md), [docs/D3D_PERF.md](D3D_PERF.md)) |
| [layer/engines/](../layer/engines/) | Studios' engine code several of their titles share, keyed by engine and version |
| [layer/cpu/](../layer/cpu/) | **`any360::cpu`**, Any360's PowerPC translator ([docs/CPU.md](CPU.md)) |
| [layer/host/rexglue/](../layer/host/rexglue/) | What a title still built on the ReXGlue runtime links: the binds (`ANY360_XDK_BIND`, `ANY360_D3D_BIND`), the system-call groups, the D3D self-test, settings, input and glyphs ([docs/GLYPHS.md](GLYPHS.md)) |
| [bench/](../bench/) | `any360_bench`, Any360's own benchmark title ([docs/BENCH.md](BENCH.md)) |
| [sdk/](../sdk/) | **Stage 0**: the pinned ReXGlue baseline and Any360's patch series ([docs/SDK.md](SDK.md)) |
| [pipeline/](../pipeline/) | The decompile, bind, verify pipeline, one `titles/<title>/pipeline.json` per game ([docs/PIPELINE.md](PIPELINE.md)) |
| [titles/](../titles/) | Per-title data: pipeline.json, modules.json, names, D3D layouts, own_code.json |
| [layer/status.json](../layer/status.json) | Components by stage, where each comes from, its state |
| [docs/TITLE_BUNDLE.md](TITLE_BUNDLE.md) | A ported title's bundle for launchers ([tools/title_art.py](../tools/title_art.py), [tools/title_metadata.py](../tools/title_metadata.py)) |
| [docs/RELEASE.md](RELEASE.md) | Releasing a title: tag, title, packages, icon, catalog entry, checks ([tools/release_check.py](../tools/release_check.py)) |
| [docs/STEAMDECK.md](STEAMDECK.md) | The Linux deliverables on SteamOS, and building the Flatpaks |
| [packaging/docker-stream/](../packaging/docker-stream/) | A container that runs a title's Linux build on a headless server and streams it with Sunshine ([GUIDE.fr.md](../packaging/docker-stream/GUIDE.fr.md), a TrueNAS guide in French) |
| [docs/archive/](archive/) | Retired studies, comparisons and dated journals, kept for later passes |

## Running the tools

Standard-library Python 3.11+, run from the repository root with `python -I`. The paths below are examples: the title
checkouts next to this repository (`titles/<title>/pipeline.json` names each one).

```bash
python tools/coverage.py --name crackdown --generated ../crackdown-xbox360-recompiled/generated/default --sdk ../crackdown-xbox360-recompiled/out/rexglue-sdk-src --port-src ../crackdown-xbox360-recompiled/src
```

```bash
python tools/coverage.py --name simpsons --generated ../TheSimpsonsGameRewrite/simpsons/generated/default --sdk ../TheSimpsonsGameRewrite/tools/rexglue-sdk --port-src ../TheSimpsonsGameRewrite/simpsons/src
```

```bash
python tools/coverage.py --compare docs/coverage/crackdown.json docs/coverage/simpsons.json
```

```bash
python tools/patch_inventory.py --name crackdown --patches ../crackdown-xbox360-recompiled/patches/rexglue-sdk --purposes ../crackdown-xbox360-recompiled/docs/rexglue-patches.md --game-words crackdown
```

```bash
python tools/inventory.py --name crackdown --generated ../crackdown-xbox360-recompiled/generated/default --port-src ../crackdown-xbox360-recompiled/src --golden ../crackdown-xbox360-recompiled/tests/golden
```

```bash
python tools/progress_page.py
```

The pipeline (Ghidra project, decompile, bind, verify) is described in [docs/PIPELINE.md](PIPELINE.md):

```bash
python pipeline/any360.py crackdown status
```

The system layer builds with the titles' toolchain (Visual Studio's clang++) against a ReXGlue SDK install named by
`reference_sdk` in a `titles/<title>/pipeline.json`, and verifies every system call it provides against that runtime:

```bash
powershell -File layer/sys/test.ps1
```

After a change to the database's sources: `python -I tools/build_db.py` then `python -I tools/progress_page.py`; before
every commit, the whole suite (`layer\sys\test.ps1`); landing only with `python -I tools/push.py`
([CONTRIBUTING.md](../CONTRIBUTING.md)).

Native replacements of the library functions titles link (`layer/xdk`) are Any360's, shared by every title; the titles
are where they are checked and measured. They follow one rule, [docs/NATIVE_FUNCTIONS.md](NATIVE_FUNCTIONS.md): a
reference model, unit tests against it, a benchmark, the proof on each title's own code, and optimization only with the
tests passing and the benchmark confirming it.

```bash
out/sys/xdk/xdk_crt_tests      # and xdk_xapi_tests: run by layer/sys/test.ps1
out/sys/xdk/xdk_crt_bench      # and xdk_xapi_bench: nanoseconds a call, size by size and on the titles' measured mixes
```

Each title's own repository carries its progress report (a picture, the tables, a roadmap of what is missing and the
state of every function), generated from here and described by `titles/<title>/progress.json`:

```bash
python tools/title_progress.py crackdown     # writes <title repo>/docs/progress and refreshes its README block
```

`--generated` is the ReXGlue codegen output (`*_init.cpp` for the import table, `*_recomp.*.cpp` for the instruction
comments); `--sdk` an SDK source tree. Generated code is never committed here: run the tools against your local tree
and commit the reports.
