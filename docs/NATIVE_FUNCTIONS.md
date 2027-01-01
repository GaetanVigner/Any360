# Native functions: the rule

A native function is host code that does the work of a function titles link statically from the XDK's libraries
(the C runtime first, `layer/xdk`). It is Any360's, written once for every title: a title only says at which address
its build of the library has the function (`ANY360_XDK_BIND`, the address found by library recognition,
`tools/library_scan.py`), and keeps the function's recompiled code as the fallback.

**The titles are test benches, not targets.** Test Drive Unlimited, Crackdown and The Simpsons Game are where a
native function is checked and measured; none of them is what it is written for. So:

- nothing in `layer/xdk` knows a title: no address, no size, no behaviour that only one title's build has, unless
  the function's own code has it in every build read so far;
- a function is chosen because titles in general link it and call it often (`db/xdk_seed.json` lists them with
  their address in each title), not because one title needs it;
- a title's own copy of a native function is replaced by the shared one, never kept beside it; and a function
  that is the title's own code, in no library and in no other title (The Simpsons Game's copy of whole 64-byte
  blocks), is not a native function of Any360: it stays in the title;
- an optimization is judged on every title measured, and one that gains on a title and loses on another is not
  kept.

Titles call the critical ones millions of times a minute, and a wrong one corrupts a title's memory silently. So
every native function, from the first line, follows the same five steps, in this order. A function that skips one is
not bound in any title.

| Step | What | Where | Passes when |
|---|---|---|---|
| 1 | a reference model | `layer/xdk/include/any360/xdk/<library>_reference.h` | it is the function's work written the plainest way, read from the function's own code (what it writes, what it returns, what it leaves on the stack) |
| 2 | unit tests against the model | `layer/xdk/tests/xdk_<library>_tests.cpp`, run by `layer/sys/test.ps1` | every accepted call leaves memory exactly as the model does, every declined call leaves it untouched, and a call is declined only for the reasons the header gives |
| 3 | a benchmark | `layer/xdk/tests/xdk_<library>_bench.cpp` | it prints nanoseconds a call, size by size, for the model, the version first written (kept in the benchmark as the fixed point) and the current one, then one figure for each measured title's mix, and the host memory allocated a call (`xdk_bench::PrintAllocated`, from `any360/sys/alloc_meter.h`): 0 B is the rule |
| 4 | the check in game | `--any360_xdk_verify=true` | each title that binds it runs with every call done both ways and compared (the bytes written, the value returned, the stack slot of a leaf function, and the bytes next to the destination, which neither side should change), and its log reports 0 different |
| 5 | the measure in game | `--any360_xdk_bench=true` | the log gives, size class by size class, the calls and the nanoseconds of the function's own code and of the native one, and the sizes the title passes most |

Every C runtime, XAPI and XAudio fill address a title binds is also compared with that title's own recompiled function,
without a game: `xdk_own_code_tests_<title>` (rows from `tools/own_code_checks.py`: the automatic picks, the port's
bind lines, and `titles/<title>/own_code.json` for the lines a port wants proven before it binds them). A row passes
with 0 different, at least one call taken by the native, and every way of the function's branches taken or explained;
an address without a row is printed as not proven, with the reason
(docs/perf/archive/2026-12-24-crt-own-code-checks/NOTES.md).

XAPI's functions over one kernel or xam call (`any360/host/xapi_natives.h`) have no verify mode: a second run would
make the kernel call twice. Their proof is `xdk_xapi_kernel_tests` (each title's own code against the native: the
imports called, their arguments, r1 and the frame at each call, the last error, r3, the registers kept), and a
handler logs its first call and its count at exit, so a title's log shows the bind is live.

Lua 5.1.1's `luaC_step` (`ANY360_XDK_BIND_LUA_STEP_511`, `any360/host/lua_natives.h`) calls thirteen functions the
title keeps, so a step cannot run twice either. `xdk_lua_gc_tests` holds the model against the title's code and
`host_xdk_lua_tests` the handler against the model; a bound title runs it only with `any360_xdk_unchecked`.
Its verify needs the thirteen bound as well (`ANY360_XDK_BIND_LUA_STEP_511_VERIFIABLE`, Windows): under
`any360_xdk_verify` the native runs on a copy of the memory it reaches and stops at each of those calls, the title's
code runs on the real memory, and the arguments and every byte of the pages reached are compared at each call and at
the end. One step in `any360_lua_gc_verify_step` is verified. A page the title writes and the native never reaches is
not compared. A byte another thread wrote meanwhile is reported as written by the title only.

Then, and only then, optimization:

- A change to a native function is kept when the benchmark shows it faster on the measured titles' mixes (all of
  them: see above) **and** the unit tests still pass **and** the check in game still reports 0 different. The unit
  tests run before the benchmark is read.
- A native function allocates nothing on the host heap per call: buffers it needs are the caller's, reused members or
  pools (the target devices have little memory). The benchmarks and the in-game D3D self-test report the bytes and
  allocations a call; anything above 0 is explained or removed.
- A change the benchmark does not confirm is taken out, however reasonable it looks. Measured numbers, not expected
  ones, go in commit messages and in this file.
- The mixes come from step 5, not from a guess: the sizes titles really pass decide which path is worth writing by
  hand. One title's mix is one sample: while a single title has been measured, what was tuned on it is to be
  measured again on the next title before it counts as settled.
- The benchmark's `first` version is never edited: it is what later versions are measured against.
- The benchmark's `first` version and the current one must differ by one thing at a time when a gain is given a
  cause: `memcpy`'s gain was first put down to its hand-written short copies, and measuring the host's `memmove`
  behind the same test of plain memory showed that test alone to be most of it.
- A difference the check in game finds is first written as a unit test that fails (the model was wrong, or the
  tests did not reach the case), then fixed. The model is only as good as the reading of the function's code: the
  check in game is what ties it to the title.

## What a native function may and may not do

- It does the common case and declines the rest by returning `false` **before writing anything**; the binding then
  runs the function's own code. What it declines is written in its header comment and tested (step 2 fails a
  function that declines a call its header says it takes: no passing by declining).
- It leaves everything the function's own code leaves that a caller could see: the bytes written, the value
  returned, and what the function stores on the stack. A store into the function's own dead frame need not be
  reproduced once it is shown that no caller reads it: a static check of the callers, and the in-game comparison
  leaving out that exact range, with the range written in the native's record. Everything else stays compared.
  Unknown means the store is kept. Until a title has been checked, such a native stays behind its switch there.
- It is portable C++ with no dependency, header-only so that a title's binding inlines it. Nothing of a host runtime
  in `layer/xdk`; the host's part (reading the registers, the settings, the two in-game modes) is
  `layer/host/rexglue/include/any360/host/xdk_natives.h`.
- Guest memory is reached through `any360::xdk::Memory` only (the physical view's host offset), and only ranges that
  `IsPlainMemory` accepts: nothing that holds the GPU's registers, nothing that wraps or crosses into the physical
  view.

## Adding one

1. Find the function in the titles (`tools/shared_functions.py tdu crackdown simpsons --leaf` for the ones that
   are the same instructions in all, `tools/library_scan.py`, the call counts of a trace) and look its address up
   in each title's `titles/<title>/modules.json`: it must sit in a range of kind `library`. The same instructions
   in every title is not enough: Havok is in all three, and its own `strlen` and `strcmp` were bound for a few
   hours as if they were a library's (State, below). Then read its generated
   code in each build at hand: every store and every exit, the registers it returns. The native function does what
   all of them do; where builds differ, it declines the case or the difference is a parameter of the handler.
2. Write the model, then the tests (exhaustive where sizes and alignments are small, random above, the declined
   cases, the physical view), then the function in the plainest way that passes.
3. Add it to the benchmark with its `first` version, to `xdk_natives.h` (a handler, a `Function` value: the verify
   and bench modes cover it from there) and to `layer/sys/native.json`.
4. Bind it in a title (`ANY360_XDK_BIND(address, handler)`), run the title with `--any360_xdk_verify=true` until
   the function has been called in every part of the game that can be reached, then with `--any360_xdk_bench=true`.
   Then the next title: the function is done when every title at hand binds the shared one.
5. Put each title's mix in the benchmark, optimize under the rule above, and record the numbers below.

Each title's library build differs (no function is byte-identical across the three titles so far): the address is
per title, the native function is shared, and the check in game is run again for every title that binds it.

The build of a title that calls one of the `any360_bind_<library>` functions with its generated folder checks its
`ANY360_XDK_BIND_XAUDIO_MIX`, `_MIX_RAMP` and `_I3DL2` lines: a `kFused` or `kSplit` that is not the generated code's
stops it with the line to use (`any360_check_binds(<target> <generated folder>)`, which a title that calls none
of them adds itself). The same check covers D3D_TextureLevelBytes: `TextureLevelBytes`, or `TextureLevelBytes32` for the
older runtimes, which align a line texture's height to 32 blocks too (`tools/d3d_level_bytes.py --list <title>` prints
the form); a function of neither form is left unbound.

## A title's own function

It stays in the port, bound with `ANY360_TITLE_BIND(address, native, writes)` (`any360/host/title_natives.h`, which says
how), under the same steps: a model of its code (`tools/ppc_model.py`), tests against it, a benchmark, the check in game
with `--any360_xdk_verify=true` (0 different, the native called) and the measure, with `--any360_title_skip=<address>` as
the other side. `writes` names all the memory the function's stores reach, read from its code: the verify compares those
ranges and the 256 bytes beside them, and nothing further away.

## In a guest DLL module

A title whose code is in guest DLLs (Burnout Paradise's BURNOUTUPDATE.XEX, Split/Second's SPLITSECOND1.DLL and
SKIPPER.DLL) has one shared library a module, each with its own copy of the XDK's functions. An executable's binding
does not replace a module's function: the module binds its own, with the same macros, in a source of its library.

1. `any360_bind_module_targets(<executable>)` once, after the title's targets exist.
2. The generated bindings, with `MODULE` and the module's generated folder:

   ```cmake
   any360_bind_xdk_crt(<module> <generated folder> MODULE)        # [addresses left out], as for an executable
   any360_bind_d3d_textures(<module> <generated folder> MODULE)
   any360_bind_d3d_gpu_wait(<module> <generated folder> MODULE)   # an executable's comes with any360_bind_xdk_crt
   any360_bind_xapi_fibers(<module> <generated folder> MODULE)
   ```

3. The others in a source of the module's library (`target_sources(<module> PRIVATE ...)`, `SKIP_PRECOMPILE_HEADERS
   ON`): `ANY360_XDK_BIND`, `ANY360_XDK_BIND_WITH`, the `ANY360_XDK_BIND_XAUDIO_*` lines `tools/xaudio_bindings.py
   <title> --generated <generated folder>` writes, `ANY360_D3D_BIND` for the handlers of `d3d_draw.h`.
   `ANY360_MODULE_XDK_BIND` is `ANY360_XDK_BIND`.
4. The module's D3D runtime is not the executable's: the same source calls `SetD3dLayout` with the module's layout
   (`tools/d3d_layout_header.py`) and fills `d3d_draw::g_runtime` and `d3d_state::g_...` with the module's functions.
   These are the module's own; the executable's stay as they are.

The handler is compiled into the module. What the process has one of (settings and mode, guest memory's base,
counters, verify and bench, the graphics, the XMA registers, fibers) stays in the executable: the module calls it
through the table the executable exports (`any360_module_host`, module_host.h), made from `module_host.inc`. A handler
that calls a new function out of line needs its line there; `tools_module_host_tests` compares the list with the
headers. An unknown handler does not compile ("no member named ..."); an executable without the table, or built from
another Any360, stops the title at the module's first native with what differs.

The D3D self-test (`any360_d3d_selftest`) has one list of cases and one device, the first it sees: do not register an
executable's and a module's cases together when both have a D3D device. It starts from the natives
D3dSetShaderConstants, D3dEndVertices, D3dDirtyConstants and D3dDirtyWords and from the D3dState setters, in the title or
in a module: bind at least one the title calls. Not started after 60 s, one error line says how many cases wait and why.

A call of the self-test that reaches the runtime's GPU wait would never return: its device is a copy, and no GPU works
for it. Bound (`D3dGpuWaitStep`), the wait step then ends the wait; the case is stopped ("stopped: compared call 217 of
the original reached the runtime's GPU wait"), nothing of it is counted, the next one runs, and the last line counts it
apart. It is not a pass: its inputs are to be fixed. A call that goes back to its wait each time, or does not return for
60 s (the step not bound, any other endless loop), ends the self-test there, with the report as it stands and a line that
names the case.

A case reads the title's D3D layout through `LayoutOf(s)` (d3d_cases.h), never `g_d3d_layout`. When its inputs use a word
the layout lacks, it is not run: the log says "not run: the title's D3D layout lacks <fields>" and the last line counts
it apart. That is not a pass. A call that differs is run 3 more times; one that never differs again is reported as
"different once", with its address. A case that uses the physical block declares `kPhysical`.

## A D3D native on another build of the runtime

A D3D native holds no device offset and no dirty bit of one title: both come from the title's `D3dLayout`
(`titles/<title>/d3d_layout.json`, read from its code by `tools/d3d_layout_map.py`; the C++ of
`tools/d3d_layout_header.py`). The title's build makes its `d3d_layout.h` with one line, for the target (executable or
guest DLL module) that holds the D3D runtime and that one's generated folder:

    any360_d3d_layout(<target> <title> <generated folder>)

It is made again when the layout, the tools or the generated code change. The layout names the functions it was read from
with a digest of their instructions: the build stops when the folder has others. A title without a layout builds with a
warning and every field unread. A `d3d_layout.h` left in the title's `src/` stops the configuration. By hand:
`python -I tools/d3d_layout_header.py <title> --out <title repository>/src/d3d_layout.h`; with one made before the
layout had its dirty groups the title's own code runs in place of the natives on the device, the title's build warns at
its `SetD3dLayout` line and its log says so once. A title of several code modules has its layout read from the one
module it binds (`d3d_layout_map.py --folder <its generated folder's name>`). The header also says how the title's
DrawVerticesUP ends (`D3dDrawUp`), read by `tools/d3d_draw_up.py` from the build's generated code: the port writes
nothing. `any360_check_binds`, which `any360_d3d_layout` and the `any360_bind_...` functions call, stops the build of a
target that binds DrawVerticesUP when its end cannot be read, when the header in use does not hold it (one made by hand
without `--generated <generated folder>`), or when it ends with a call of a function that is not a lone `blr` and is not
bound. It also warns, without stopping the build, for each D3D native bound although the header leaves a field it needs
unread: the calls that need the field run the title's own code. The warning gives the line, the function, the handler and
the fields; what a native needs is read from Any360's sources (`tools/d3d_unread_binds.py --needs <native>`, or
`--port <source folder> <title>` for a whole port). A field added to `D3dLayout` raises
`kD3dLayoutVersion` (d3d_state.h) and `LAYOUT_VERSION` (d3d_layout_header.py) together.

- `D3D_LinkShaders` reads shader parts, not the device: its build is four parameters of the handler. `python -I
  tools/d3d_link_shaders.py --generated <generated folder>` reads them and prints the line to bind and the self-test's, or refuses.
- Fields: a new native reads offsets through the layout. A setter says once what it needs of it, a
  `detail::SetterNeeds<what it marks, &D3dLayout::device_bytes, &D3dLayout::<each field it reads or writes>...>`, and runs
  its body inside `detail::OnDevice<Needs, Plans>(m, l, device, [&](uint8_t* d, const auto& mark) ANY360_XDK_BODY { ... })`.
  The host prepares the setter's plan (what is checked, the dirty word and mask) when the image is initialized and again
  in `SetD3dLayout`, so that a call costs the same on every build; nothing writes it once the title runs. A plan not made
  yet, or on a layout that leaves a field or a group unread, sends the call to the title's own code. A native of another
  shape starts with `if (!detail::LayoutHas<what it marks>(l, l.<field>...)) return false;`. A field the title's code
  does not prove is 0xFFFFFFFF, and the native declines before its first write.
- Dirty bits: the runtime keeps them in groups, one for each run of registers its flush uploads
  (`kD3dDirtyGroups`); a build moves a group whole to another word or other bits. A native names what it marks once, with
  the reference's bits (a `D3dDirty` constant), and calls `mark.Mark(d, l)` in an `OnDevice` body, else
  `detail::MarkDirty<bits>(d, l)`; `dirty_word` and `dirty_top` place it.
- Its `Writes()` calls `AddDirty`, which lists every dirty word of the device, not only those the native marks: the
  verify then sees a title whose own code marks another one.
- The draw natives (`d3d_draw.h`: the flush, the draws, Clear, Resolve, BeginTiling) test the reference's bits
  themselves: they decline on a runtime whose groups are elsewhere (`D3dReferenceDirty`).
- `host_d3d_limit_bench_<title> <image> check` runs each native against the title's own function, every byte compared,
  then with each word of the layout unread in turn: declined with nothing written, or the same result.

`tools/native_recognise.py` names a setter only when it marks the same groups as its reference.

## Tracking: ported and proved, per title

The table "Xbox platform functions by title" (docs/ROADMAP.md), `db/platform_functions.json`'s library counts and
the progress page's "Library functions per title" are derived, never typed. Each change that ports or binds a library
function, in the same push:

1. registers the native: its record in `db/xdk_seed.json` (one entry a line: `name`, `library`, the address in each
   title that has it, and `perf`, the names its rows have in `docs/perf/functions.json` when the benchmark calls it
   otherwise, e.g. `"perf": ["blend color source"]`), its name in `layer/sys/native.json` "xdk", and the title's
   `titles/<title>/d3d_names.json` or `crt_names.json` for an address no seed record names yet;
2. archives its benchmark and its limit proof (`docs/perf/README.md`: 100x, or a `LIMITS.md` row) and runs
   `python -I tools/perf_index.py`;
3. on the machine with the title repositories, after a binding lands in a title:
   `python -I tools/library_progress.py --refresh --title <title>` (reads the title's port sources and generated code,
   read only, and writes `db/library_progress.json` with the repository's commit); elsewhere
   `python -I tools/library_progress.py` joins today's proofs to the last snapshot;
4. regenerates `python -I tools/build_db.py`, `python -I tools/native_roadmap.py`, `python -I tools/progress_page.py`;
5. runs `tools/test_library_progress.py` (ctest `tools_library_progress_tests`): it fails when a native has no seed
   record, a `perf` name matches no row, or the counts were edited by hand.

What counts: a function is ported in a title when the title's port binds it to a native of Any360 (a port binding
it to its own decompiled copy, `decomp::`, does not count: the shared native is to replace it). Its proof, from its
rows in `docs/perf/functions.json` (a benchmark's variants such as "Clear (records)" count, its PM4 variants do not:
docs/D3D.md), is `100x` when every measure is 100x its original or faster, `limit` when every measure is 100x or
proved at its theoretical limit (`limit < 100x`, `at limit`), `open` when any measure is neither, and `unmeasured`
when it has no row. Only `100x` and `limit` close a function.

## State

What is native, bound and proved, per title: [NATIVES.md](NATIVES.md) (generated by `tools/native_catalogue.py`); each
function's latest time and memory a call: [perf/FUNCTIONS.md](perf/FUNCTIONS.md); what is left: [ROADMAP.md](ROADMAP.md).
The per-function notes of 2026-11-11 to 2026-12-23 (what each optimization kept, the titles' sizes, what was found on
the way) are in [archive/NATIVE_FUNCTIONS-journal-2026.md](archive/NATIVE_FUNCTIONS-journal-2026.md).
