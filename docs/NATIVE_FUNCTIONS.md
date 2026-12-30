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
  returned, and what the function stores on the stack (the CRT's `memcpy` saves its destination below the stack
  pointer; the native one writes the same 8 bytes).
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

Five functions that copy and fill, the same code in the three titles at hand, then twenty-four more of the C
runtime and XAPI (below). Unit tests: `xdk_crt_tests` (2,486,548 checks) and `xdk_xapi_tests` (1,780,296 checks).

| Function | Library | Handler | Declines | Test Drive Unlimited | Crackdown | The Simpsons Game |
|---|---|---|---|---|---|---|
| `memcpy` | CRT | `CrtMemcpy` | destination inside the source, ranges that are not plain memory | bound | bound (both of its guests) | bound |
| `memcpy`'s plain forward copy | CRT | `CrtCopyForward` | the same | bound | bound (base guest) | bound |
| `memset` | CRT | `CrtMemset` | ranges that are not plain memory | bound | bound (both guests) | bound |
| `memmove` | CRT | `CrtMemmove` | what `memcpy` declines on `memcpy`'s side, ranges that are not plain memory on the other | bound | bound (both guests) | bound |
| the vector copy (`XMemCpy`) | XAPI | `XMemCpy` | ranges that overlap, ranges that are not plain memory, sizes below 16 bytes when the title's byte step is not given or not 1 | bound | bound (base guest) | bound |

### The string functions (2026-11-11)

Ten functions of the C runtime that are the same instructions in the three titles, found by comparing every
function of the three (602 are identical), most call sites first. Each has its model and unit tests
(`xdk_crt_tests`, 1,248,176 checks with them); the first four have a table in `xdk_crt_bench`.

| Function | Handler | Declines | Test Drive Unlimited | Crackdown | The Simpsons Game |
|---|---|---|---|---|---|
| `strchr` | `CrtStrchr` | a string that reaches the GPU's register window | bound: 906,908 calls | bound: 18,831 | bound: 1,653 |
| `strrchr` | `CrtStrrchr` | the same | bound: 38 | bound: 1,225 | bound: 5 |
| `strncmp` | `CrtStrncmp` | the same | bound: 32,740 | bound: 21,021 | bound: 18 |
| `wcslen` | `CrtWcslen` | the same | bound: 253 | bound: 155,149 | not called: not bound |
| `tolower` | `CrtTolower` | nothing (the "C" locale's, on the register) | bound: 869 | bound: 88,097 | not called: not bound |
| `toupper` | `CrtToupper` | nothing | bound: 2,081 | bound: 63,383 (2026-11-27, the city route) | not called: not bound |
| `strncpy` | `CrtStrncpy` | ranges of `count` bytes that are not plain memory | bound: 4,436 | bound: 31,436 | bound: 85 |
| `strncat` | `CrtStrncat` | strings that reach the register window, a written range that overlaps the source or is not plain memory | bound: 517 | bound: 14 | bound: 36 |
| `wcscpy` | `CrtWcscpy` | a source that reaches the register window, a destination that overlaps it, ranges that are not plain memory | bound: 1 | bound: 2,171 | not called: not bound |
| `wcsncpy` | `CrtWcsncpy` | ranges of `count` elements that are not plain memory | not called: not bound | bound: 1,154 | not called: not bound |

The figures are the calls compared with the function's own code in one run of each title with
`--any360_xdk_verify=true` (Test Drive Unlimited and Crackdown: 3.0 M calls of all the bound functions, to their
title screens and first menu; The Simpsons Game: 184 M, its menus and a load), 0 different in the three. A function
no run of a title has called is not bound there, whatever its tests say: `wcscpy` in Test Drive Unlimited and
`strrchr` in The Simpsons Game rest on 1 and 5 calls, and on the unit tests.

Three of them write a range whose size the registers do not give (`strncat`, `wcscpy`, `wcsncpy`): each has a plan
(`CrtStrncatPlan` ...) that says, before anything is written, whether the function takes the call and which bytes
it will write, so that the check in game can keep those bytes and the ones next to them for both sides.

These functions are called little (thousands of calls where `memcpy` has millions) and the hand-written ones are
no faster than their models for `strchr` and `strncmp` (each element costs a test of the register window): they
are here to take the library off the recompiled code, not for speed, and are not tuned.

To find which bound function a title's trouble comes from: `--any360_xdk_skip="strncpy,wcscpy"` leaves the named
ones to their own code and the others native, to be halved until one is left. `tools/callee_registers.py
<generated dir> <address>...` lists the volatile registers a title's code reads after calling a function before
writing them itself (a replacement gives r3 and the memory, not what the function's code happened to leave in
r8 or cr0); for the functions bound here it finds only instructions that do nothing (`mr r8,r8`).

### The comparisons, mbtowc and the last error (2026-11-11)

Six more, from the functions that call nothing among those that are the same instructions in the three titles
(172 of the 602), most call sites first. Models and unit tests as the others; `xdk_crt_bench` has a
second table for every string function that reads or writes a length.

| Function | Library | Handler | Declines | Test Drive Unlimited | Crackdown | The Simpsons Game |
|---|---|---|---|---|---|---|
| `wcscmp` | CRT | `CrtWcscmp` | a string that reaches the register window | not called: not bound | bound: 9,442,359 calls | bound: 2 |
| `strlen`, a loop of bytes | Havok (middleware) | `CrtStrlen` | a string that does not end in plain memory | not called; not bound | checked: 15; not bound | not called; not bound |
| `strcmp`, a loop of bytes | Havok (middleware) | `CrtStrcmp` | the same | checked: 9,387; not bound | not called; not bound | not called; not bound |
| `mbtowc` (the "C" locale) | CRT | `CrtMbtowc` | a source in the register window, a destination that is not plain memory | not called: not bound | bound: 110,633 | not called: not bound |
| `GetLastError` | XAPI | `XapiGetLastError` | a control region or a thread that is not plain memory | checked: 171,899; not bound | checked: 73,195; not bound | checked: 4,819; not bound |
| `SetLastError` | XAPI | `XapiSetLastError` | the same | checked: 171,972; not bound | checked: 70,297; not bound | checked: 50,734; not bound |

The check in game (every call both ways, 0 different): Test Drive Unlimited 5.0 M calls, Crackdown 46 M (in the
city), The Simpsons Game 151 M (two minutes of a level). `strchr`, `strncmp` and `strrchr`, changed that day (the
span, below), were in those runs again.

The two loops of bytes were a mistake of mine, put right the same day. They were picked for being the same
instructions in the three titles and bound (Crackdown's `strlen`, Test Drive Unlimited's `strcmp`) before anyone
looked at where they sit: inside Havok's code (`titles/tdu/modules.json`; at the head of Havok's range in
Crackdown). Havok is middleware, kept as it is and never replaced function by function, so they are bound in no
title. They stay in `crt.h` with their models and tests for the value they give: the C runtime's own `strlen` and
`strcmp` are not the same instructions in the three titles, and each will need its build read. A function is
looked up in the title's module map before it is picked: `kind` must be `library`.

`GetLastError` and `SetLastError` are five instructions each. Checked, they are right; measured, they gain nothing
as host routines (below): the call through the binding costs what the loads cost. They are in `xapi.h` with their
models and tests and bound in no title. `mbtowc`, `tolower` and `toupper` gain nothing either (1.0x) and lose
nothing: they stay bound where they were checked.

### `_stricmp` and `strstr` (2026-11-11)

The two string functions of the C runtime with the most call sites that were left (Crackdown: 308 and 63; The
Simpsons Game: 171 and 52; Test Drive Unlimited: 68 and 31). They are the same instructions in the three titles;
the comparison of whole functions had missed them because the generated code of some builds carries padding after
a function's last return (`tools/shared_functions.py`, the comparison kept from then on, stops there and
says which module each function sits in). All four addresses that have a module are in the C
runtime; Test Drive Unlimited's `_stricmp` sits in the same unnamed tail as its `wcscmp`.

| Function | Handler | Declines | Test Drive Unlimited | Crackdown | The Simpsons Game |
|---|---|---|---|---|---|
| `_stricmp` | `CrtStricmp` | a string that does not end in plain memory | bound: 9,943 calls | bound: 651,270 | bound: 103,203 |
| `strstr` | `CrtStrstr` | the same | bound: 2 | bound: 152,901 | bound: 557 |

The figures are the calls compared in game, 0 different (Test Drive Unlimited 3.0 M calls of all the bound
functions, Crackdown 50 M in its city, The Simpsons Game 168 M in its menus and loads). `_stricmp` leaves at the
second string's end before it lowers anything, so "B" against "" is 66 and not 98: the model and the function
have it, a unit test checks it. `strstr` is the host's search once both strings are known to end in plain memory.

`xdk_crt_bench`, against their models: `_stricmp` 1.4 to 2.3 times faster, `strstr` 1.5 times (4 bytes) to 17
times (2,048 bytes, the needle absent). In game (`--any360_xdk_bench=true`, title screens and menus): `_stricmp`
38.4 -> 23.9 ns (1.6x, 217 calls) in Test Drive Unlimited, 10.8 -> 8.2 ns (1.3x, 477 k) in Crackdown, 26.5 ->
19.7 ns (1.3x, 56 k) in The Simpsons Game; `strstr` 100 -> 22 ns (4.6x, 41 k) in Crackdown, 466 -> 320 ns (1.5x,
8 calls) in The Simpsons Game, and 2 calls in Test Drive Unlimited, where the first one pays the host routine's
first use (360 -> 1,510 ns): too few to say anything.

### The helpers on a double's bits (2026-11-11)

Six functions of the C runtime that take a double apart by its bits, with no arithmetic: `_finite`, `_isnan`,
`_sptype` (which infinity or NaN), `_get_exp`, `_set_exp` and `_add_exp` (the names of the C runtime's own
sources; the math functions call them). The same instructions in the three titles, all in their C runtime ranges.
They take their argument in f1, which the host's part did not pass before: a call now carries the bits of f1,
and the two that return a double leave it in f1.

Each stores the double in the caller's home area at r1 + 16 first (`stfd f1,16(r1)`), which is what the check in
game compares as the bytes written; `_set_exp` and `_add_exp` build their result in the 16 bytes below the stack
pointer, and `_add_exp` leaves the double at r1 - 8, the slot the check compares for every leaf function. The
functions do the same stores. Their first instruction being a store of a double, the function's own code turns the
host's flush-to-zero mode off there: the handlers do too.

| Function | Handler | Test Drive Unlimited | Crackdown | The Simpsons Game |
|---|---|---|---|---|
| `_finite` | `CrtFinite` | not called: not bound | not called: not bound | bound: 704 calls |
| `_isnan` | `CrtIsnan` | not called: not bound | bound: 92 | not called: not bound |
| `_sptype` | `CrtSptype` | not called: not bound | not called: not bound | not called: not bound |
| `_get_exp` | `CrtGetExp` | bound: 18,103 | bound: 1,134,237 | bound: 16,462 |
| `_set_exp` | `CrtSetExp` | bound: 18,103 | bound: 1,134,237 | bound: 16,462 |
| `_add_exp` | `CrtAddExp` | not called: not bound | not called: not bound | not called: not bound |

The figures are the calls compared in game, 0 different (Test Drive Unlimited 6.0 M calls of all the bound
functions, Crackdown 51 M in its city, The Simpsons Game 89 M with a level). Unit tests: 60,000 doubles (the
infinities, both kinds of NaN, zeros, denormals, the largest and smallest normal ones, then any 64 bits) against
the models and against what the host's own functions say of the same double (`isfinite`, `isnan`, `ilogb`,
`frexp`, `ldexp`). Crackdown had `_add_exp` written by hand among its own functions, giving the same bits: it
keeps it, the shared one not being bound in a title that has not called it.

They gain nothing as host routines and lose nothing: 6 to 17 instructions each. `xdk_crt_bench`: 1.1 to 1.7 ns
a call. In game (`--any360_xdk_bench=true`): `_get_exp` 8.8 -> 9.0 ns (1.0x), 16.8 -> 15.3 (1.1x), 8.0 -> 7.8
(1.0x) in the three titles in that order, `_set_exp` 10.8 -> 9.7 (1.1x), 15.6 -> 13.2 (1.2x), 8.0 -> 8.2 (1.0x),
`_finite` 13.8 -> 9.9 (1.4x, 296 calls) in The Simpsons Game: about what a call costs to time. Like `tolower`,
they are bound where they were checked, to take the library off the recompiled code.

Left of the C runtime's leaf functions that are the same in the three titles: the ones that read and write the
floating-point status register (`mffs` / `mtfsf`: the control word's functions), which need the runtime's model of
that register and are not written.

### The measure in game, the string functions and these (2026-11-11)

`--any360_xdk_bench=true`, the function's own code against the host routine, nanoseconds a call (calls):

| Function | Test Drive Unlimited | Crackdown | The Simpsons Game |
|---|---|---|---|
| `strchr` | 21.8 -> 8.7 (2.5x), 911 k | 22.6 -> 14.5 (1.6x), 46.5 k | 14.0 -> 11.1 (1.3x), 1.7 k |
| `strrchr` | 152 -> 53 (2.9x), 80 | 55.9 -> 29.8 (1.9x), 1.3 k | 88 -> 43 (2.0x), 36 |
| `strncmp` | 13.8 -> 9.9 (1.4x), 33.7 k | 16.0 -> 14.0 (1.1x), 15.3 k | 49 -> 35 (1.4x), 52 |
| `strncpy` | 95 -> 52 (1.8x), 8.0 k | 99.8 -> 21.9 (4.6x), 55.3 k | 198 -> 49 (4.1x), 253 |
| `strncat` | 34.8 -> 19.2 (1.8x), 538 | 121 -> 83 (1.4x), 104 | 48.7 -> 35.6 (1.4x), 36 |
| `wcslen` | 171 -> 104 (1.6x), 253 | 32.4 -> 28.9 (1.1x), 306 k | |
| `wcscpy` | 2 calls | 42.6 -> 31.2 (1.4x), 11.0 k | |
| `wcsncpy` | | 79.4 -> 24.6 (3.2x), 5.1 k | |
| `wcscmp` | | 12.8 -> 9.5 (1.3x), 9.54 M | 2 calls |
| `strlen` (bytes, Havok's: no longer bound) | | 108 -> 68 (1.6x), 15 | |
| `strcmp` (bytes, Havok's: no longer bound) | 39.0 -> 10.2 (3.8x), 8.7 k | | |
| `tolower` | 8.3 -> 7.8 (1.1x), 4.7 k | 8.0 -> 7.7 (1.0x), 581 k | |
| `toupper` | 7.9 -> 7.7 (1.0x), 2.1 k | | |
| `mbtowc` | | 11.2 -> 11.2 (1.0x), 135 k | |
| `GetLastError` | 7.7 -> 7.8 (1.0x), 172 k | 15.3 -> 14.4 (1.1x), 80 k | 48.9 -> 91.8 (0.5x), 2.0 k |
| `SetLastError` | 7.9 -> 8.5 (0.9x), 172 k | 13.5 -> 13.9 (1.0x), 77 k | 49.9 -> 72.5 (0.7x), 36 k |

About 8 ns is what a call costs to time at all. The one function here that a title calls much is `wcscmp` in
Crackdown (53,000 calls a second in the city): 1.3x of 12.8 ns, about 0.2% of one thread. The Simpsons Game's
figures for the last error were taken with one count for all functions deciding which side runs first; two
functions always called one after the other may each have kept the same place. The order is by function now
(not measured again).

### What the benchmark changed: one test of the memory a string, not one a byte

The functions that read a string a byte at a time tested every byte for the GPU's register window. `xdk_crt_bench`
(the table of the string functions by length) had them 1.2 to 1.3 times slower than their own models: `strchr`
51 ns against 47 for 64 bytes, `strlen` 67 against 55, `strcmp` 35 against 29. `PlainSpan(address)` says once how
many bytes from an address are plain memory under one host pointer (to the register window, to the physical view,
to the end of the address space); the function reads that far with no other test, and a string that has not
ended there is left to the function's own code. After: `strchr` 31 ns, `strcmp` 19, `strncmp` 23 (was 32),
`strrchr` 52 (was 71), and `strlen`, which is then the host's search for a zero byte, 5.8 ns (131 ns for 2,048
bytes against 1,685 for its model). Unit tests: the spans at each boundary, and strings that have not ended at
the window's edge, declined.

`memmove` and the forward copy are the same instructions in the three titles; the vector copy is three builds of
the same steps (other registers, the same tests), read in each. Its name is not in the titles: it is the function
next to XAPI that copies 16-byte vectors, asks for the source's cache lines ahead and zeroes the destination's
128-byte cache lines ahead of writing them, which is what the XDK's `XMemCpy` does. Its model
(`xapi_reference.h`) follows those steps, zeroing included: the unit tests show that for two ranges apart it
writes the destination's bytes and nothing else, and that for ranges that overlap it leaves what neither `memmove`
nor a forward copy leaves (the zeroed line held source bytes not read yet), which is why those calls stay its own
code's.

Crackdown and The Simpsons Game had their own copies of these functions; Crackdown's are gone, and The Simpsons
Game keeps its own only for a build without Any360. Two of those copies were wrong where the shared function is
right: The Simpsons Game's `memcpy` saved the destination's address and not its whole register, and its vector
copy took ranges that overlap from below as a plain copy. The Simpsons Game's copy of whole 64-byte blocks is in
no library and in neither of the other titles: the title's own code, it stays there. Not bound: the forward copy
and the vector copy in Crackdown's Title Update 6 guest (its code is not on this machine).

### The check in game

The code as it is, every call done both ways and compared (`--any360_xdk_verify=true`), 2026-11-10:

| Title | Calls compared | `memcpy` | forward copy | `memset` | `memmove` | vector copy | Different | Reached |
|---|---|---|---|---|---|---|---|---|
| Test Drive Unlimited | 3.0 M | 1.86 M | 2 | 1.14 M | 7 | 24 | 0 | its title screen |
| Crackdown | 2.0 M | 1.16 M | 2 | 778 k | 2.5 k | 61 k | 0 | its title screen |
| The Simpsons Game | 83 M | 49.1 M | 211 k | 11.3 M | 1.3 k | 22.4 M | 0 | a level |

Start was not pressed in the first two on that last run. The three functions bound first were checked earlier the
same day with those titles played: Test Drive Unlimited past its title screen (14 M calls), Crackdown in the city
(21 M), 0 different; their code has not changed since.

`memmove` and the vector copy are called little outside The Simpsons Game: their check in the two other titles
rests on few calls, and on the unit tests.

What the check found that the unit tests had not: `memcpy` saves the 64 bits of its destination register below the
stack pointer, and Test Drive Unlimited calls it with a register whose high half is not zero (13,856 calls in
13.7 M). The model had the high half as zero, so the tests passed on a wrong model. The model, the function and a
unit test (`SavedRegister`) now have it.

Two things the check itself got wrong, found on 2026-11-11 with Crackdown in its city and The Simpsons Game in a
level, and how it runs since:

- It ran the function's own code, put the destination back as it was, then ran the replacement. For an instant
  the destination held its old bytes again. A title fills a structure on one thread while another draws it: The
  Simpsons Game crashed 37 seconds into a level, every call verified and none different, its main thread reading a
  pointer that was gone again. Most calls read nothing of what they write (fills, copies whose source is apart);
  for those the replacement now runs first on the memory as it is and the function's own code over it, and what
  they write never goes back. The few others (a copy onto its own source, `strncat`'s terminator) still have the
  destination put back between the sides. The same level, 151 M calls: no crash. That the bytes put back were the
  cause is what the evidence points to, not proven.
- Two sides that differ are run again on the same input, three times at most. A function that is wrong for an
  input is wrong each time; when the sides then agree, another thread wrote the source or the destination between
  them. Crackdown's vector copy differed 3 times in 2.0 M calls (16 and 12 bytes copied from globals of the
  image): run again, all three agreed, in two runs. The log counts those calls apart.

The bytes next to a destination changed during a few calls (Test Drive Unlimited: 254 in 3 M while `memcpy`'s own
code ran and 139 while the native one ran, all to one 256-byte buffer; The Simpsons Game: 80 and 56 in 83 M):
another thread writing its own data there. A function that wrote outside its destination would show at
every such call, on its own side only.

### The measure in game

The function's own recompiled code against the native one, on every call (`--any360_xdk_bench=true`):

| Title | `memcpy` | forward copy | `memset` | `memmove` | vector copy |
|---|---|---|---|---|---|
| Test Drive Unlimited | 70.0 -> 13.1 ns a call (5.3x), 13.2 M calls | 686 -> 32.7 ns (21x), 73 k calls | 59.2 -> 21.3 ns (2.8x), 713 k calls | 7 calls | 24 calls |
| Crackdown | 41.5 -> 14.7 ns (2.8x), 29.7 M calls | | 30.4 -> 13.9 ns (2.2x), 38.3 M calls | 123 -> 43 ns (2.8x), 2.5 k calls (title screen) | 171 -> 40 ns (4.3x), 61 k calls (title screen) |
| The Simpsons Game | 22.7 -> 9.8 ns (2.3x), 43.2 M calls | 79.3 -> 14.7 ns (5.4x), 2.05 M calls | 55.9 -> 11.3 ns (4.9x), 8.7 M calls | 74 -> 10 ns (7.1x), 1.3 k calls | 88.2 -> 15.2 ns (5.8x), 22.1 M calls |

What these figures say and do not say:

- They carry the cost of reading the clock and of memory that is not in the cache (a call of 0 bytes reads 9 to
  22 ns): they compare the function's own code with the native one, and cannot tell two native versions apart. The
  benchmark does that.
- Over 100 to 150 seconds of play, the natives save about 0.8 second of processor time in Test Drive Unlimited,
  1.4 in Crackdown and 2.7 in The Simpsons Game (1.6 of it the vector copy, which that title calls 170,000 times
  a second for 1 to 2 KB): 1 to 2% of one thread. No gain in frames was measured.
- For Crackdown and The Simpsons Game the comparison is with the recompiled code, not with what they ran before:
  their own copies already used the host's `memmove` and `memset`. What they gain is the tested, shared function
  and the paths for small sizes.

### The titles' sizes and what optimization kept

| Title | Copies (`memcpy`) | Fills (`memset`) | Vector copies |
|---|---|---|---|
| Test Drive Unlimited | 16 bytes: 50%, 64: 32%, 48: 9% | 120 bytes: 65%, 64: 12%, 128: 5% | too few |
| Crackdown | 104 bytes: 28%, 12: 14%, 64: 10%, 40: 7%; a third between 65 and 128 | 16 bytes: 43%, 48: 35% | a third each of 16 bytes, 64 bytes and 4 to 8 KB (title screen) |
| The Simpsons Game | 64 bytes: 50%, 12: 39%, 192: 3% | 64 bytes: 59%, 1 to 2 KB: 18%, 48: 8% | 1 to 2 KB: 97% |

`xdk_crt_bench`, each title's mix with its sizes in random order, the version first written (the host's `memmove`
and `memset` behind the first tests of plain memory) against the code as it is:

| | Test Drive Unlimited | Crackdown | The Simpsons Game | The three |
|---|---|---|---|---|
| `memcpy` | 1.12x | 1.33x | 1.15x | 1.2x |
| `memcpy` with the host's `memmove` alone behind the current test | 1.14x | 1.10x | 1.15x | 1.13x |
| `memset` | 1.34x | 1.56x | 1.18x | 1.3x |

- Kept: the one test of plain memory for both ranges of a copy (most of `memcpy`'s gain); for `memcpy`, sizes up
  to 128 bytes as overlapping loads and stores (they add Crackdown's gain and nothing elsewhere); for `memset`,
  sizes up to 128 bytes as overlapping stores. No title is slower than with the first version.
- Taken out: one path with no branch on the size for 16 to 64 bytes (0.99x for `memcpy` on Test Drive Unlimited's
  mix, no better than the branches for `memset`); and, for the vector copy, the hand-written short copies
  (`xdk_xapi_bench`: 0.97x on the titles' mixes, whose copies are long): it is the host's `memmove` alone.
- What one title would have got wrong: on Test Drive Unlimited's mix alone, the part of the `memcpy` path from 65
  to 128 bytes gained nothing and was taken out. Crackdown, a third of whose copies are that size, gains from it
  and neither of the others loses: it is back. An optimization is settled only when every title at hand has been
  measured.
- `memmove`'s own side (the backward copy) is called a few thousand times in two minutes at most: measured by size
  in `xdk_crt_bench` (the same copy as `memcpy`'s), not tuned.

### Where the processor time goes (2026-11-11)

Measured after 29 functions, to know what is worth porting next: `tools/cpu_profile.ps1` samples the threads of a
running title about a thousand times a second each and puts on every sample the processor cycles the thread used
since its last one. Titles in play, everything on Any360, 45 seconds each:

| | Test Drive Unlimited (driving, 30 FPS) | Crackdown (city, 60 FPS) |
|---|---|---|
| Processors used | 2.23 | 2.12 |
| Waits and sleeps (the system calls, with what ran just before them) | 27.9% | 44.6% |
| The title's recompiled code | 46.8% | 28.6% |
| of which the C runtime | 0.3% | under 0.5% |
| of which the D3D runtime | 34.4% | 3.2% |
| of which XAudio | | 5.9% |
| of which game code | 9.0% | 15.8% |
| Any360 (graphics almost all of it) | 8.8% | 11.6% |
| The port's host code | 7.7% | 6.3% |
| GPU driver | 2.4% | 2.2% |

The Simpsons Game was measured in its menus and on a loading screen only (55 to 77% in waits and sleeps, the C
runtime 0.4%); in a level it has not been.

What it says:

- The C runtime is 0.3 to 0.5% of the cycles. Nothing ported in this file can show in a frame rate, and nothing
  left in the C runtime can either. The functions are here to take the library off the recompiled code.
- A third to a half of the cycles go to threads that wake and sleep again: a wait with a short time-out in a loop.
  By the function that asked: any360::sys's waits (`ObjectManager::WaitForObject` sleeps 1 ms at a time and looks
  again: 5 to 18% of the cycles), the renderer's worker loops (`VulkanRenderer::RecordLoop` 5 to 8%,
  `AsyncRenderer::Run`, `SubmitLoop`), Crackdown's two XAudio threads (a quarter of its cycles between them,
  mostly waking and sleeping), the runtime's timer thread (2 to 9%).
- Test Drive Unlimited's main thread is one processor, and 83% of it is the D3D runtime waiting for the GPU by
  spinning (`sub_826800D8` calling `sub_826737B8`: eight `db16cyc`, four times, then a look at the ring's read
  pointer), at an even 30 frames a second: it waits for its swap, not for work.

The first of those was taken on the same day: any360::sys's waits no longer look every millisecond
(docs/SYS_BINDING.md, step 3). Wake-ups fell by four to seven times; the processor saved is small (0.07 of one in
Crackdown's menus), most of what the profile put on those waits being the signals themselves and the code that ran
before them.

So the processor time is in how threads wait, in Any360's own layers and in the D3D runtime, not in library leaf
functions. The cycles a thread carries when found at a wait include what it ran just before: the shares above
are upper bounds for the waits themselves.

The D3D runtime's spin was taken next: "The D3D runtime's GPU wait", below.

### The D3D runtime's GPU wait (2026-11-11)

Every wait of the D3D runtime for the GPU (room in the ring, the end of a frame, a fence, a query) is a loop in
the caller around one function, the wait's step: eight `db16cyc` pauses, then the device's stop flag, the
ring's read pointer and the time, and a hang check after about five seconds without progress. It returns nonzero
while the wait goes on; the caller looks at its word between two steps. On the console the pauses give the
hardware thread's time to the other one; recompiled they are nothing, and the loop takes a processor for as long
as the GPU needs. Each of the four titles at hand has exactly one such function, the same steps at device
offsets of its runtime's version: Test Drive Unlimited `sub_826737B8` (eight callers), The Simpsons Game
`sub_82452018`, Crackdown `sub_826BBEE0`, Call of Duty: Black Ops `sub_824B3F38`, each in its `XDK D3D runtime`
range (library) of `titles/<title>/modules.json` (Black Ops has no module map yet).

`any360::xdk::D3dGpuWait` (`layer/xdk/include/any360/xdk/d3d.h`) and its binding
`any360::host::rexglue::xdk::D3dGpuWaitStep` keep the step's own code. When it says the wait goes on, the
thread sleeps until the GPU's progress count moves, at most `any360_d3d_wait_longest_us` (2 ms), so the step's
own checks still run. The count (`CommandProcessor::Progress`) moves after every write the guest can see of the
GPU: the read pointer written back, fences, memory writes and query counts, in stream order or after the draws,
and interrupt callbacks; two of those (writes in stream order, the query counts) did not move it before and do
now. The count a thread sleeps on is the one it read after its previous step, before the caller looked at its
word again: no write is slept through. `any360_d3d_wait_sleep=false` gives the spin back. While the graphics are
not bound to Any360 the step is its own code alone.

It is not a replacement that computes the same thing faster, so the rule's check of both sides does not apply.

Bound by its shape (2026-12-22): `tools/xdk_crt.py` also finds the step in every title that runs
`any360_bind_xdk_crt`, through `tools/xdk_d3d_wait.py` (the library handler's recognizer: the forms of every XDK build
at hand, register-agnostic, offsets masked, never by a hash): the device from the state's first word, a stop-flag byte
tested on one bit, the thread's `lwz 256(r13)` and the time's `lwz 88`, the ring's read pointer, a `subf` of the time
against a time-out, and either eight `db16cyc` in a count of four inside the step or, in the 2005 runtime (NFS Most
Wanted `sub_825A5B20`, 2000 ms time-out), none in the step and a caller that pauses between two steps. One step per
generated folder and a caller looping on it, else nothing is bound. Found: Split/Second `sub_888E0A70`, Burnout
Paradise `sub_825C1FD8`, Far Cry 3 `sub_83657888`, GTA IV `sub_829CFED0`, Forza Motorsport 2 `sub_82369340`, Fable II
`sub_82B9BF90`, Sonic `sub_8253EA08`, NFS Most Wanted, and the five bound by hand (Mirror's Edge, The Simpsons Game,
Crackdown, Black Ops, Test Drive Unlimited). A step the title already binds in its own sources (an `*_BIND(addr, ...)`,
a `REX_HOOK`, an `extern "C" void sub_X(` definition) is left out, so nothing is defined twice: the CMake function
hands the target's own C/C++ sources to the tool (`--sources`). A title's guest DLL module holds its own copy
(Split/Second's SPLITSECOND1.DLL `sub_888E0A70` and SKIPPER.DLL `sub_9804B778`, Burnout Paradise's update module
`sub_88690510`); an executable's bind does not replace a module's function, so the module's library runs
`any360_bind_d3d_gpu_wait(<module> <generated folder> MODULE)`, which writes `ANY360_MODULE_XDK_BIND(addr,
D3dGpuWaitStep)`: the module's own copy of the handler, on the executable's settings and graphics ("In a guest DLL
module" above). Not covered: titles that do not run the CMake functions (SvR 2009 `sub_82257958`). Tests: `tools_xdk_crt_tests` (the step of two runtimes bound, a
2005 step without a pausing caller and a lock's spin not), `tools_xdk_d3d_wait_tests` (every form, each fixed point
changed, the module form), `host_module_natives_tests` (the step bound in a module).
What stands for it: `xdk_d3d_tests` (every order of the look, the write and the step on one thread; 20,000 waits
raced against a writer, with and without other progress; two waiters; a lost wake would show as a wait of five
seconds), `gfx_cp_tests` (3,000 waits on a memory write and the read pointer, against the command processor
itself, with and without a renderer: none reaches its time-out), and the titles in play.

Test Drive Unlimited driving, the same build, 30 seconds of `tools/cpu_profile.ps1` each (the two runs on
different stretches of road):

| | the step spins (`any360_d3d_wait_sleep=false`) | the step sleeps |
|---|---|---|
| Frames a second | 30 | 30 |
| Processors used by the process | 1.86 | 1.31 |
| The thread that waits | 0.98 of a processor | 0.21 |
| Steps a second | 23 million | 800 to 1,000, a third of them to the 2 ms time-out |
| The D3D runtime's share of the cycles | 18.6% | 1.3% |

The spinning run counted its steps with a look at the clock each (44% of the thread, which spins either way);
the count now looks at the clock once every 4,096 steps. The profile of the morning (45 s, before the waits of
any360::sys changed) had 2.23 processors with the step spinning.

The Simpsons Game's port already slept in this step on Any360's progress (its `ring_wait.cpp`, the same steps
with 1 ms); it now calls the shared binding (menus at 30 frames a second, 60 to 100 steps a second, all slept).
Crackdown's port has its own hook on the step (`gpu_fence_wait.cpp`): it blocks on the very word the GPU writes
for the three waits that wait for one, and keeps the others spinning; left as it is. Black Ops does not bind it
yet.

### Past the C runtime: XAudio's mix and D3D's constants (2026-11-11)

The C runtime is under half a percent of the titles' cycles; the profiles' library functions above it are in the
audio library and the D3D runtime. The two taken here:

- **XAudio's mix with a volume ramp** (`xdk::XAudioMixRamp`, `layer/xdk/include/any360/xdk/xaudio.h`): Crackdown
  `sub_82A4B6A0` (2.4% of its cycles in the city profile, the audio threads' hottest function), the same
  instructions in Test Drive Unlimited (`sub_826B50B8`). destination += source x gain, four vectors of four samples
  at a time, the gain advancing by a step a vector in four running sums. A vector kernel: the replacement takes
  and gives back the registers the function writes (`VmxRegisters`: r3-r11, v0-v13, v29-v31, r31's save at r1 - 8),
  and its model (`xaudio_reference.h`) does the 64 instructions one element at a time. vmaddfp is fused, one
  rounding, as the console and Crackdown's recompiled code do it (the host's FMA3, the same instruction and operand
  order, under the vector unit's flush mode); a host without FMA3 declines every call. Test Drive Unlimited's
  recompiled code does vmaddfp as a multiply then an add (two roundings); it was left unbound there on the
  expectation of last-bit differences, but 269,904 mixes while driving compared the same (2026-11-27, below): bound.
- **D3D's upload of the dirty shader constants** (`xdk::D3dDirtyConstants`, `d3d.h`): Crackdown `sub_826C5EA0`,
  Test Drive Unlimited `sub_8268DEF0`, the same steps in another order with the command buffer's pointer at
  device + 48 and + 40 (the binding's parameter). For each run of set bits in a 64-bit mask: type-2 pads to 16
  bytes, a header ((words - 1) << 16 | index), the run's 64-byte constants. A run without room goes to the
  runtime's function that makes room: the replacement plans the whole call first and declines it then. The Simpsons
  Game's runtime has a different function for this.

Checks: `xdk_xaudio_tests` (12,952: every count of samples to 200 and long ones, unaligned addresses, 64-bit
registers, denormals, infinities, NaNs, overlapping buffers, declines) and `xdk_d3d_tests` (39,605 with the GPU
wait: 412 masks, every alignment of the buffer's pointer, sources unaligned, both offsets, a run without room,
overlaps). In game with `--any360_xdk_verify`: Crackdown 237,124 mixes and 207,223 uploads, Test Drive Unlimited
156,818 uploads, none different (registers included for the mix).

In game with `--any360_xdk_bench`, the calls' own mix of sizes (the mix in Crackdown's menus; the uploads in play,
after the benchmark's order was fixed, below):

| | own code | replacement | |
|---|---|---|---|
| Crackdown, the mix (256 samples, 1.9 million calls) | 144-183 ns | 81-91 ns | 1.8-2.0x |
| Crackdown, the upload (3.0 million calls, in the city) | 60 ns | 32 ns | 1.9x |
| of which one constant (66%) | 40 ns | 24 ns | 1.7x |
| of which 64 constants | 488 ns | 214 ns | 2.3x |
| Test Drive Unlimited, the upload (1.5 million calls, driving) | 129 ns | 53 ns | 2.5x |
| of which one constant (15%) | 40 ns | 23 ns | 1.7x |
| of which 64 constants | 387 ns | 102 ns | 3.8x |

What they are worth: Crackdown's menus mix about 4,700 times a second, 0.3 ms a second saved; its city about
455,000 times a second (measured 2026-11-12, 14.9 million calls: 161 -> 83 ns a call, 1.9x), 73 -> 38 ms of a
processor a second, about 3.5% of one saved. The uploads are once
or twice a draw: about 0.1 ms a frame in Test Drive Unlimited's driving, a little less in Crackdown's city.

Found on the way:

- **The benchmark's order was biased.** Which side runs first alternated call by call of a function. Crackdown
  uploads constants twice a frame (the vertex shader's, then the pixel shader's), so the second call was always on
  the same side: the replacement always ran first, and it alone paid the page fault below. It measured 0.1x (7.6
  microseconds against 0.5) where the two sides are equal. The order is now the count times the golden ratio's
  fraction: half and half with no period. A call ten times slower than the function's own code is logged with its
  arguments and run again at once (the second run shows whether the time was the replacement's or the memory's).
- **Faults on Crackdown's command buffer, the first seconds only.** A draw reads data the title put in the command
  buffer itself, so the renderer copies that page to video memory and watches it; the CPU then goes on writing
  commands into the same page, and that write takes a fault (40,000-80,000 ticks, 10-20 microseconds, whoever
  writes it). Logged (each watch the renderer arms over the buffer, 100 s in the menus): 20 to 24 a second during
  the first five seconds, one more at 37 s, then none: the renderer stops watching a page the CPU wrote three times
  (`kHotPageWrites`), and the buffer's pages are each written once a lap. Nothing to change. The benchmark's report
  and the log of slow calls had both looked at those first seconds only (the report comes at the 200,000th timed
  call). Copying and watching only the pages a batch reads (not the gaps under 64 KB copied along) was tried and
  left out: these pages are read, and it gained nothing measured.

### D3D's dirty words, and both uploads planned at once (2026-11-12)

**D3D's upload of 4-byte constants** (`xdk::D3dDirtyWords`, `d3d.h`): the dirty-constants upload's sibling for the
constants of one word a bit (Crackdown `sub_826C5B00`, Test Drive Unlimited `sub_8268DB50`, Call of Duty: Black Ops
`sub_824B20F0`, the same steps; The Simpsons Game `sub_8245E8C8`). Per run of set bits a header and the run's words,
no pads; its room test leaves the header out. The Simpsons Game's port patched its copy of the function by hand (it
makes each page writable before writing to it: its write pointer can land in read-only memory): a replacement would
bypass the patch, and it is not bound there.

**Both uploads planned in constant time.** A replacement plans a call before writing, so that it can decline it
whole. The first version walked the runs twice (plan, then write) with a test of plain memory a run: on the host
it was slower than the step-by-step model for small masks (one word: 8.3 ns against 2.7). The write pointer only
grows, so each run's room test is stricter than the one before and the last run's decides them all; where the last
run starts follows from the mask alone (its set bits, its runs: set bits whose next higher bit is clear, the length
of the lowest run), and after the first run of 64-byte constants every header takes 3 pads. The plan is now a few
bit counts, then one pass writes. `xdk_d3d_bench`: one word 8.3 -> 4.7 ns, 32 runs of words 139 -> 71 ns, 32 runs
of constants 232 -> 161 ns. Checks: `xdk_d3d_tests` 79,184 (the words' masks and alignments as the constants', the
room test's edge, a second run without room).

In game, verified (none different): Crackdown 804,915 uploads of words and 381,458 of constants, Test Drive
Unlimited 817,387 and 508,704. Bench (menus, the fixed order):

| | own code | replacement | |
|---|---|---|---|
| Crackdown, the words (620,000 calls) | 51 ns | 33 ns | 1.6x |
| Crackdown, the constants (287,000 calls) | 70 ns | 38 ns | 1.8x |
| Test Drive Unlimited, the words (1.4 million calls) | 38 ns | 25 ns | 1.5x |
| Test Drive Unlimited, the constants (1.6 million calls) | 140 ns | 52 ns | 2.7x |

### D3D's copy of the shader constants, and where Crackdown's city stands (2026-11-12)

**The copy of a title's shader constants into the device** (`xdk::D3dSetShaderConstants`, `d3d.h`; Crackdown
`sub_826B2F68`, Test Drive Unlimited `sub_8266B808`, the same steps in another order): `count` vectors of 16 bytes
from any alignment (lvlx and lvrx) to the device's copy of the constant registers, four then one at a time, then
the dirty bits or-ed into the device's first doubleword; it saves r7 in its caller's parameter area. A copy that
reads over what it writes is declined. `xdk_d3d_tests`: 86,021 checks with it (every count to 70 and long ones,
every alignment of the source, the device on and off 16 bytes, 64-bit registers, the declines). In game, verified:
Crackdown 329,139 calls, Test Drive Unlimited 1,687,731, none different. Bench: Crackdown 44 -> 27 ns (1.7x),
Test Drive Unlimited 18.0 -> 14.3 ns (1.3x, 8.4 million calls; its most frequent copy, one vector, gains only
0.7 ns: the checks of plain memory cost about what the copy saves, about 0.1 ms a second in all, left as it is).

**Crackdown's city with today's functions** (`tools/cpu_profile.ps1`, 45 s, 2026-11-12): the process used 1.33
processors (2.12 in the profile of the day before, another stretch of the city, with the waits and every
function of this file since then). XAudio fell from 5.9% of the cycles to 0.85%, all the libraries together to
about 4%: the biggest library function left is XAudio's effects chain (`sub_82A4DCF0`, 0.40%), then D3D's
`sub_826C3750` (0.37%). The rest: waits and sleeps 49%, the game's own code 13%, Any360's graphics 15% (the
command processor's thread, the renderer's draws and write-backs). The library functions have given most of what
they had to give; what costs now is Any360's graphics and the game's own code.

### Shared library functions not ported yet, and XAudio's fills (2026-11-12)

Past the profiles' hot spots, the library functions the three titles share instruction for instruction
(`tools/shared_functions.py tdu crackdown simpsons --leaf`) and Any360 has not ported, most called first: an
Xbox Live helper (1,054 call sites: a single player game hardly runs it), the C runtime's `_controlfp`-like FPSCR
helper (77: it would need the guest's floating-point state, left), XAPI and D3D wrappers that tail-call another
function, five XAudio fills, small D3D functions of a format or a fetch constant (no loop: a host routine gains
nothing on them, as GetLastError showed).

**XAudio's fills** (`xdk::XAudioFill`, `xaudio.h`): a block's buffer of 256, 512, 1024, 2048 or 4096 floats set to
the block's float, then the block's first word to 0; five builds of the same steps, the same in the three titles.
lfs and stfs move a single's bits as they are on the console: the replacement copies the bits (the recompiled
code converts to double and back, the same bits for every float but a signalling NaN). `xdk_xaudio_tests`: 13,555
with them (the five sizes, any alignment, signalling NaNs and denormals, declines). In game: Crackdown calls them 64
times (at start), verified none different, 1,327 -> 86 ns a call (15.4x); The Simpsons Game did not call them in
its menus: not bound there. Test Drive Unlimited does not call them either; checked by the self-test and bound
(2026-11-27, below).

### zlib's inflate_fast (2026-11-16)

The first native of a library that is not Microsoft's: zlib 1.1.4's `inflate_fast`, the loop that decodes the
symbols of a deflate block. Crackdown's stalls in its city were its PNG loader (libpng 1.0.5 over zlib 1.1.4) on the
main thread, `inflate_fast` at the top of the busiest stack (docs/perf/archive/2026-11-16-hitches). The range is
`library` in `titles/crackdown/modules.json` ("libpng 1.0.5 and zlib 1.1.4"): a library titles link statically like
the C runtime, not an engine's own code. The same instructions are in three places: Crackdown's PNG loader's copy
(0x82A88378), the copy Crackdown's D3DX links (0x8281BE00) and The Simpsons Game's (0x82C16628). Only their
addresses differ: the mask table each build loads (zlib's standard one in both of Crackdown's) and the two
messages.

| Function | Library | Handler | Declines | Hands back | Crackdown | The Simpsons Game |
|---|---|---|---|---|---|---|
| `inflate_fast` | zlib 1.1.4 | `ZlibInflateFast` | a state zlib does not give it (under 258 bytes of room or 10 of input, pointers outside the window, memory that is not plain) | invalid codes; and from corrupted tables only: links past the mask table or in a loop, copies of under 3 bytes or past the room, distances before address 0 | bound (the PNG loader's copy): 18,047 calls, 0 different; D3DX's copy not called: not bound | not bound: the same instructions (its operands read: zlib's standard mask table, its own messages), but here it is D3DX's copy, and no run has called it (below) |

What is new in it:

- **It hands back mid-way.** Lengths, distances and error exits come from the tables as the loop goes, so no check
  at the start can cover them. `xdk::InflateFast` decodes each symbol whole before writing anything of it; one it
  does not model, it leaves to the function's own code: it stores the state as the function does on leaving
  (UNGRAB, UPDATE) as it was before that symbol and the binding calls the original, which loads it and goes on.
  That is the uninterrupted function's result as long as the bit count does not wrap below 0, which only a
  corrupted table makes it do. So the native one follows the PowerPC there instead (`srw` of 32 to 63 gives 0, the
  count wraps). The unit test hands back at every symbol of 40 streams and compares with the model run alone.
- **It writes the register save.** The function saves r22-r31 and its return address below r1 (`__savegprlr_22`);
  `SaveGprLr22` writes the same 88 bytes, which the check in game compares with the rest.
- **Its tests build zlib's tables.** `xdk_zlib_tests` builds tables as zlib 1.1.4's `huft_build` does (a port, in
  `layer/xdk/tests/xdk_zlib_streams.h`), from random complete Huffman codes and the fixed ones. It codes streams of
  random symbols with them and compares the native one with the model over the whole guest memory: 6,770 calls.
  1,500 valid streams are taken whole, none handed back. 3,901 calls run with corrupted tables, handed back or
  declined, never different.

Measured (docs/perf/archive/2026-11-16-zlib-inflate-fast):

- `xdk_zlib_bench`, 32 KB a call: 1.17 ns a byte written for mostly literals, 0.41 for mostly matches; 1.2 to 2.7
  times the model; 0 B allocated.
- In game (`--any360_xdk_bench=true`, Crackdown's route into its city): 18,047 calls, the function's own code
  5,383 ns a call, the native one 3,963 ns (1.4x); faster in every size class of input (8 bytes: 168 -> 103 ns;
  4 to 8 KB: 7,397 -> 5,601 ns). About 16,500 of the calls come before the city shows (start, menus, its load),
  about 1,500 in its first seconds, where the frame rate dips; none after.
- In game, A/B of 5 launches a variant on the same route (`frame_lows.py`; cores 0-7, NVIDIA). The steady periods
  move within noise: mean 317.8 -> 321.4 FPS (z 1.44), 10% low 275.6 -> 282.9 (z 1.37), 1% low 232.3 -> 232.8
  (z 0.20), private memory 2,912 -> 2,910 MB. In the dip after the city shows, the 1% low goes 176.0 -> 207.1 FPS
  (z 0.94), and the slowest frame 14.6 -> 9.4 ms (z 1.98). Frames over 16.7 ms: 0.2 -> 0 a launch. That 5 ms is
  more than the native one can give: about 1,500 calls in the city's first seconds, 1.4 to 1.8 us saved each, are 2
  to 3 ms in all even if every one fell in the same frame. And the "before" build had a frame over 16.7 ms in 1
  launch of 5 where the same code had one in 4 of 5 the series before (2026-11-16-hitches). So the frame effect is
  within noise, at most 2 to 3 ms expected at the city's entry; what is measured is the 1.4x a call. (The commit
  that bound it says otherwise; this is the reading that stands.) The rest of those frames' title-side cost is
  libpng's row work: its row filter is the next candidate (db/xdk_seed.json will hold its addresses).
- D3DX's copy (0x8281BE00): a run with it bound alone made 0 calls to it on the route into the city, so it is not
  bound (the rule: a function no run has called is not bound there).
- The unit test's "0 different" leaves out 99 runs it cannot compare: 90 where the model's own run does not end (a
  copy loop that never ends, a corrupted link chain: the function would not end either) and 9 handed back after
  the bit count wrapped (zlib.h says why those differ). The benchmark's mixes are synthetic streams, not a title's.

### libpng's png_read_filter_row (2026-11-16)

The other half of Crackdown's PNG stalls: libpng 1.0.5's `png_read_filter_row`, which undoes each row's filter
(Sub, Up, Average, Paeth). The same instructions in Crackdown's PNG loader's copy (0x82A7F5D0), D3DX's (0x8280F5C8)
and The Simpsons Game's (0x82BFA728). Model: the PowerPC step by step (`libpng_reference.h`); native: `libpng.h`.

| Function | Library | Handler | Declines | Crackdown | The Simpsons Game |
|---|---|---|---|---|---|
| `png_read_filter_row` | libpng 1.0.5 | `PngReadFilterRow` | a filter above 4 (the function warns), a pixel depth of 0, rows that are not plain memory or overlap, Average and Paeth with bpp above rowbytes (the function's loop does not end) | bound (the loader's copy): 12,452 calls, 0 different, none declined; D3DX's copy not bound (no run checked it) | not bound: the same instructions (its operands read), D3DX's copy, no run has called it (below) |

- The binding writes what the function leaves below r1: r29-r31 and the return address (`SaveGprLr`, now for any
  first register) and its 112-byte frame's back chain.
- `xdk_libpng_tests`: every filter, pixel depths of 1 to 64 bits and some PNG has not, rows of 0 to 5,000 bytes,
  smooth and random: 3,757 calls compared over the whole guest memory, 0 different; every call of a filter of 0 to 4
  is taken but Average and Paeth with bpp above rowbytes, as the header says.
- What optimization kept (`xdk_libpng_bench`, smooth rows): Paeth a pixel at a time in SSE2 (16-bit lanes, the
  predictor chosen with masks), for 3, 4, 6 and 8-byte pixels: 3.4x (24-bit) and 5.0x (32-bit) over the first
  version. Not kept: a Paeth one byte at a time without branches, 0.93x on 8-bit pixels. Up is 0.02 ns a byte as
  written (the compiler's vectors); Sub and Average stay as written (a chain from byte to byte).
- In game (`--any360_xdk_bench=true`): 11,729 -> 1,156 ns a call, 10.1x; the most frequent row is 3,840 bytes (a
  960-pixel RGBA row). About 11,500 calls come before the city shows and about 950 in its first seconds: about
  10 ms saved at its entry, over several frames. The A/B (5 launches a variant) is within noise: the steady figures
  moved (+7% on the 1% low) where the function is not called any more, in a series slower in both variants than
  the others. docs/perf/archive/2026-11-16-libpng-filter-row.

### The two libpng and zlib functions in The Simpsons Game (2026-11-16)

Both are the same instructions in The Simpsons Game: only the addresses they load differ, and those were read in
its image (its inflate_mask is zlib's standard table, its messages its own strings). But there they are D3DX's
copies, under its texture loader (D3DXCreateTextureFromFile's PNG path). The game reaches that loader only from two
loaders of its own, one of them in xenon_util.cpp ("Failed to load %s"). Two scripted runs (the port's
`tools/any360-ab.ps1`, a fresh profile, never the player's saves) went from the title screen through the menus and
the first loading into gameplay, 4 and 6 minutes, with every bound function checked: neither function was called.
So they are not bound there (the rule: a function no run has called is not bound). The route is kept
(`tools/any360-route.txt` in the port) for when a run finds where the game loads a PNG.

### XMemSet (2026-11-17)

Chosen from a CPU profile of Crackdown's city (`tools/cpu_profile.ps1`, docs/perf/archive/2026-11-17-xmemset): outside
the D3D runtime (another session's, phase D1) the libraries cost under 1% of the process, the first of them XAudio's
mixer (0.36%), the C runtime's `asin`, `sin` and `cos` (0.2% together) and XAPI's vector fill (0.05%, about 70,000
calls a second). The fill is `XMemCpy`'s counterpart: the low byte of r4 into r5 bytes at r3; bytes one by one below
16, then the bytes up to 16 (`stvlx`), vectors up to the 128-byte line, the lines zeroed (`dcbz128`) then filled,
the last vectors and bytes (`stvrx`). The vectors outside the lines step by a global of the title (16 in Crackdown,
next to `XMemCpy`'s 1), which the binding checks, as `XMemCpy`'s byte step.

| Function | Library | Handler | Declines | Crackdown | Test Drive Unlimited | The Simpsons Game |
|---|---|---|---|---|---|---|
| `XMemSet` | XAPI | `XMemSet` | from 16 bytes on, a step global other than 16 or not given; ranges that are not plain memory | bound (base guest): 8,180,925 calls, 0 different | not looked for | not looked for (no identical instructions found by the scan) |

- `xdk_xapi_tests`: the model zeroes and fills store by store as the function does; 15,998 fills compared over the
  whole memory (every size from 0 to 600 at every alignment of a line, random sizes to 64 KB, the byte 0 and others),
  0 different.
- In game (`--any360_xdk_bench=true`, the city route): 10.5 M calls, 21.6 -> 12.7 ns a call (1.7x); 1 to 7 bytes
  most (13.5-15.6 -> 10.2-10.3 ns), 1,440 bytes 1.23 M times (60.3 -> 23.5 ns). About 94 ms saved in 150 seconds:
  0.06% of a processor, below what an A/B of frame rates can show.

### sin, cos and asin (2026-11-17)

The C runtime's next most costly functions in Crackdown's city after XAudio's mixer (0.2% of the process together,
19 M calls in 150 seconds). Floating point, so the rule is the same bits, not a close value: the native ones
(`any360/xdk/crt_math.h`) do the function's own operations in its order on the build's own coefficients, read from
its tables where it reads them (the binding gives their addresses): the fused multiply-adds where it has `fmadd` and
`fnmsub`, `fctid` under the host's rounding mode, its tests and early returns, the words it leaves below r1 (sin: |x|
and the quadrant; cos: the quadrant). The binding turns the host's flush-to-zero mode off first, as the function's
first instruction does.

| Function | Library | Handler | Declines | Crackdown | Test Drive Unlimited | The Simpsons Game |
|---|---|---|---|---|---|---|
| `sin` | CRT | `CrtSin` | a NaN argument; a stack or table that is not plain memory | bound: 3,255,681 calls, 0 different | not looked for (no identical instructions found by the scan) | not looked for (the same) |
| `cos` | CRT | `CrtCos` | the same | bound: 3,188,805 calls, 0 different | the same | the same |
| `asin` | CRT | `CrtAsin` | a table that is not plain memory | bound: 9,032,261 calls, 0 different | the same | the same |

- Why NaNs are declined by sin and cos: their `fnmsub` is `-std::fma(a, b, -c)` in the recompiled code, which the
  compiler may fold into another fused form that carries a NaN's sign otherwise; the unit test saw both in the same
  build. A NaN's sign bit then depends on how the function was compiled, so those calls stay its own code. Numbers
  and infinities do not reach the difference.
- `xdk_crt_math_tests`: 372,058 calls compared with the models (result bits and memory) on doubles of every exponent,
  the special values, the functions' ranges and asin around its threshold; the tables are made up, a CRT's shape
  (no title's data in the repository).
- Measured: off-game as fast as the models (about 17-18 ns: a fixed chain of dependent operations); in game sin 33.7
  -> 32.2 ns (1.05x), cos 33.6 -> 28.7 (1.2x), asin 23.1 -> 18.3 (1.3x). About 80 ms saved in 150 seconds.

### atan2 and pow (2026-11-17)

The next two of the C runtime's math functions in Crackdown, done as sin, cos and asin (above): the function's own
operations in its order on the build's own tables, for the same bits. pow is Cephes' algorithm and calls seven
functions of its own (frexp, an integer test, log, `_get_exp`, `_set_exp`, the register save and restore); the
native one does their work inline, so in game it saves more than the others.

| Function | Library | Handler | Declines | Crackdown | Test Drive Unlimited | The Simpsons Game |
|---|---|---|---|---|---|---|
| `atan2` | CRT | `CrtAtan2` | a NaN argument; a stack or table that is not plain memory | bound: 185,832 calls, 0 different | not looked for | not looked for |
| `pow` | CRT | `CrtPow` | x = 0 with y not 0, an infinite or NaN argument (its own tests and callees for those); the same | bound: 111,850 calls, 0 different | 0x82642460: checked against its code, 0 different (2026-12-22, below) | 0x82A3DDA8: the same |

- Both leave their two arguments in the caller's parameter words (r1 + 16, r1 + 24), as the functions store them;
  what they store in their own frames below r1 is not written (nothing reads it after they return).
- `xdk_crt_math_tests`: 319,790 atan2 and pow calls compared with the models (result bits and memory): special
  values against each other, random bits, every octant, and each of pow's paths (integer powers, x near 1 through
  its log, negative x, overflow, underflow, subnormal x, |y| past its limit); 1,562 declined as listed. The pow model
  follows the function's words (its frexp's loop on 32-bit halves, its `cntlzw` pair), the native one 64-bit forms.
- Measured: off-game as fast as the models (atan2 about 19.6 ns, pow about 56 ns); in game (title screen) atan2
  88.9 -> 56.7 ns (1.6x), pow 703 -> 190 ns (3.7x).

#### pow in every title (2026-12-22)

Thirteen titles link pow in six builds that differ only in scheduling, registers and where the constants sit: A
(Crackdown, Forza 2), A with other registers (Sonic '06, Test Drive Unlimited), B (GTA IV, The Simpsons Game,
Burnout Paradise), C (Black Ops, Far Cry 3), D (Split/Second), E (Fable II, Mirror's Edge, SvR 2009). The builds
other than Crackdown's load their integer limit, the log's constants and its 0.5 from their pools, which
`CrtPowBuild` names (`integer_limit`, `log`, `half`; 0 for Crackdown's layout). tools/xdk_crt.py recognises each
build and its log by their instructions and binds `CrtPowNative` with the addresses read from the code. NFS Most
Wanted's pow (0x826B7DB0, 386 instructions, other callees) is another build, not bound.

- Checked in each of the 13 titles against its recompiled code (`xdk_crt_limit_bench_<title> <image> 1 check`):
  uniform, x near 1, integer powers, special values against each other, random bits, every path, and the function
  entered with the flush-to-zero and denormals-are-zero bits set (the original's state on return and its result
  against the same call with them clear); 0 different, 8,717 declined as documented a title.
- `host_xdk_crt_tests`' pow handler: 40,000 calls entered with the flush bits set; the bits are clear on return, a
  declined call runs the title's code, a handled one gives the model's bits and memory.
- Measured on lane B, one title a build (docs/perf/archive/2026-12-22-crt-pow/): 1.66-1.80x uniform (96-106 ->
  58-59 ns), 1.91-2.05x near 1, 2.05-2.24x integer powers (83-91 -> 40.5-41.2 ns); 0 B, 0 allocations. The bound
  (the chain's operation latencies) is 37-41 ns for the log path and 11.6-12.9 ns for integer powers, so 100x is out
  of reach (2.4-3.1x and 6.6-7.7x at most). The log path is at its limit on four builds (68-70% of the bound) and
  open on GTA IV's and Fable II's (64-66%); integer powers are open on every build (28-32%).
  The host's C library takes 21-24 ns and differs from the title in 13-30% of its results.

#### The host's C library beside them

Measured at the owner's request (docs/perf/archive/2026-11-17-crt-atan2-pow/): the five natives on Crackdown's own
tables against the host's UCRT. The UCRT is 1.4x (atan2) to 6.6x (pow) faster, and 23% (asin) to 47% (atan2) of its
results are not the title's, mostly by 1 ULP (sin and cos up to 28-39 ULPs near multiples of pi). So it is not what
the bindings run: the rule is the title's bits (0 different). In Crackdown's city the five take about 0.2% of the
process, so even a free math library would not show in the frame rate there. Kept for the per-title fine-tuning
phase: an opt-in flag, title by title and function by function, kept only where an A/B shows a gain and the game
still plays the same (physics, AI, co-op); never counted as checked.

### XAudio's I3DL2 reverb (2026-11-18)

The first function too long to transcribe by hand: XAudio's I3DL2 reverb, one frame of the effect (256 samples, two
channels in, four out) through ten stages (crossfading delay lines, early reflections, all-pass and comb filters, the
late mix), about 3,500 recompiled lines. Its state (r3) is in line, 0x4B9D0 bytes with no pointers: delay buffers,
positions, coefficients and a 256-sample buffer one frame leaves for the next.

| Function | Library | Handler | Declines | Crackdown | Test Drive Unlimited | The Simpsons Game |
|---|---|---|---|---|---|---|
| I3DL2 reverb, one frame | XAudio | `XAudioReverb` | a state, stack, channel or pointer table that is not plain memory | bound: 51,402 calls, 0 different | not looked for | a function with the same 17,888-byte frame at 0x82C50660, likely the same, not bound |

- **Made, not written.** `tools/ppc_model.py` turns a title's recompiled functions into a header on
  `any360/xdk/ppc_model.h`'s context (registers, memory as `any360::xdk::Memory`, the runtime's helpers such as
  `vmaddfp` and the register saves): the root and every function it calls, callees first, the asm comments kept. Plain,
  it is the model (`xaudio_reverb_reference.h`). With `--native` it is the native's first version
  (`xaudio_reverb_native.h`): every function forced inline into one leaf, the registers in a context local to the
  call, memory without the runtime's volatile accesses. The same operations in the same order give the same bits;
  what it saves is the recompiled code's traffic through the shared register context. Anything the tool does not
  know yet (indirect calls, other runtime helpers) stops it.
- The title's build computes `fmadd` and `fmsub` with the C library's `fma` (no FMA in its flags); the leaf is
  compiled a second time with FMA3 and that copy runs where the processor has it: one rounding either way, the same
  bits, 164 calls cheaper.
- It writes the state, the four outputs it uses (r5's first, second, fourth and fifth pointers) and the caller's word
  at r1 + 20; its frame below r1 (about 18 KB) is its own and not compared (the native saves its own registers there).
- `xdk_xaudio_reverb_tests`: 312 frames compared with the model, every byte of the state, the outputs, the stack and
  the caller's word, over sequences in the three input modes, with crossfades moving; reverbs dying out (denormal delay
  lines), entered with the host's flush mode off and on; and any byte written outside the call's plan fails.
- Measured (docs/perf/archive/2026-11-18-xaudio-reverb/): off-game 86.0 -> 78.3 µs a frame (1.10x); in Crackdown's
  city 108.7 -> 94.4 µs (1.15x), 0 bytes and 0 allocations a call. The host offers no I3DL2 reverb doing the same work
to measure against (the platforms' own reverbs are other algorithms). A modest gain: the next step, if the effect
  matters somewhere, is its per-sample loop (about 680 instructions a sample) written by hand against this model.
- Found on the way: the first in-game check gave 0 different, but 83% of the calls agreed only on a second try. The
  state had been measured 1 KB short, so that buffer was neither compared nor put back between the two sides. The
  off-game test now fails any write outside the plan. The verifier also starts each side with the host's
  floating-point control word the call found (the code writes it only when the guest's flush mode changes).

### Test Drive Unlimited's ready natives (2026-11-27)

The 15 functions Any360 had native and Test Drive Unlimited did not bind (docs/ROADMAP.md): the five called on the
driving route checked with `--any360_xdk_verify` and timed with `--any360_xdk_bench` (one launch each, to the island
and driving); the ten its runs never call checked and timed by the self-test (`--any360_d3d_selftest`, the title's
recompiled function against the replacement on generated inputs, 3,000 calls each). Their cases are generic
(`layer/host/rexglue/include/any360/host/xdk_cases.h`: the double helpers, wcscmp, XAudio's fills), registered by a
title with `ANY360_D3D_CASE` and its own addresses, the same as the D3D cases. Every call compared the same; no side
allocates. Bound: the ones at least as fast as the title's own code.

| function | checked | own code | replacement | | bound |
|---|---|---:|---:|---:|---|
| XAudio mix ramp | in game, 269,904 calls | 194.5 ns | 106.3 ns | 1.8x | yes |
| wcsncpy | in game, 2 calls | 1,434.7 ns | 104.8 ns | 13.7x | yes |
| XAudio fill 256 / 512 / 1024 / 2048 / 4096 | self-test | 236-3,788 ns | 16-241 ns | 14.5-15.9x | yes |
| wcscmp | self-test | 38.8 ns | 20.0 ns | 1.94x | yes |
| _isnan | self-test | 5.0 ns | 3.8 ns | 1.33x | yes |
| _sptype | self-test | 6.3 ns | 5.0 ns | 1.25x | yes |
| _add_exp | self-test | 7.5 ns | 8.8 ns | 0.86x | no |
| _finite | self-test | 2.5 ns | 3.8 ns | 0.67x | no |
| mbtowc | in game, 39 calls | 14.1 ns | 17.5 ns | 0.8x | no |
| GetLastError | in game, 640,000 calls | 10.2 ns | 9.9 ns | 1.0x | no |
| SetLastError | in game, 640,000 calls | 10.2 ns | 10.4 ns | 0.98x | no |

The self-test's times are medians (1.25 ns ticks), the in-game ones means over the calls. The five left out are a
handful of instructions where the call through the binding costs what the work does. Raw outputs:
`docs/perf/archive/2026-11-27-tdu-ready-natives/`.

### The C runtime's first batch, bound by its instructions (2026-12-18)

The first natives a title gets without an address: `tools/xdk_crt.py` finds them in the title's generated code by
the SHA-256 of their normalized instructions (`tools/xdk_crt_signatures.json`), reads from the body what the native
needs (a character class's locale and bits, a strtol core's locale word and first saved register) and also binds the
entries that only move arguments into a bound core, their arguments worked out through the moves. A title adds one
CMake line, `any360_bind_xdk_crt(<target> <generated folder> [<addresses left out>])`. Every handler writes what the
function leaves below r1 (its saved registers, return address and back chain) and r12.

| Function | Library | Handler | Declines | Bound in (by instructions) |
|---|---|---|---|---|
| `floor`, `ceil` | CRT | `CrtFloorNative`, `CrtCeilNative` | nothing | floor: Crackdown, The Simpsons Game, Mirror's Edge, Split/Second, SvR 2009; ceil: Crackdown, Black Ops, Mirror's Edge, Split/Second, SvR 2009 |
| unsigned 64-bit to double | CRT | `CrtUint64ToDoubleNative` | a stack that is not plain memory | Crackdown (71 instructions); The Simpsons Game, Test Drive Unlimited, Mirror's Edge, SvR 2009 (10 instructions) |
| `memcpy_s`, `memmove_s` | CRT | `CrtMemcpySNative`, `CrtMemmoveSNative` | a null pointer or a size under the count (the invalid parameter handler), what `memcpy` / `memmove` decline | memcpy_s: Crackdown, The Simpsons Game, Test Drive Unlimited; memmove_s: Crackdown |
| `_wcsicmp` | CRT | `CrtWcsicmpNative` | a null string, a string in the register window | Crackdown, Test Drive Unlimited, Forza Motorsport 2 |
| `isdigit`, `isalpha`, `isspace`, `isalnum`, `isxdigit`, `islower`, `ispunct`, `isprint`, `isgraph`, `iscntrl` | CRT | `CrtCtypeNative` (the build's locale and bits) | a table word that is not plain memory | 9 of the 10 titles (not Split/Second) |
| `strtol` core and `atoi`, `strtol`, `strtoul` | CRT | `CrtParseNative` | a null string, a bad base, flags past 1, a multibyte locale, overflow (errno), a string, end pointer or frame that overlap or are not plain memory | Crackdown, The Simpsons Game, Test Drive Unlimited, Forza Motorsport 2, Mirror's Edge, Call of Duty: Black Ops |
| `_strtoi64` core and `_atoi64`, `_strtoi64`, `_strtoui64` | CRT | `CrtParseNative` (64-bit) | the same | Crackdown, The Simpsons Game, Test Drive Unlimited, Forza Motorsport 2 |
| `strlen` (the build that reads words) | CRT | `CrtStrlenWordsNative` | a string that does not end in plain memory | Crackdown, The Simpsons Game, Split/Second |
| `wcschr`, `wcsstr` | CRT | `CrtWcschrNative`, `CrtWcsstrNative` | a string (and needle) that do not end in plain memory | Crackdown, Mirror's Edge |
| asin / acos core (`asin`, `acos` reach it by their tail branch) | CRT | `CrtAsinAcosNative` (the build's table) | a NaN, r4 other than 0 and 1, a table that is not plain memory | Crackdown, Mirror's Edge, Split/Second, SvR 2009 |
| `exp` (the build of 55 instructions) | CRT | `CrtExpNative` (the build's table) | a NaN, a stack or table that is not plain memory | Black Ops, Mirror's Edge, Split/Second, SvR 2009 |

- Run as host routines only with `--any360_xdk_unchecked=true` (off by default: the title's own code runs). The
  in-game check (`--any360_xdk_verify=true`, 0 different) is pending in every title.
- `xdk_crt_tests` (the parsers against branch-by-branch models of the cores, the classes), `host_xdk_crt_tests` (the
  handlers through their registers, every byte, verify and bench modes), `xdk_crt_limit_bench_check` (the natives
  against Crackdown's recompiled functions, frames included; `xdk_crt_limit_bench_mirrorsedge_check` and
  `_simpsons_check` for the builds Crackdown does not have), `tools_xdk_crt_tests` (the recognizer).
- Measured (docs/perf/archive/2026-12-18-crt-batch1/): atoi 29-53 -> 13-19 ns (2.2-2.8x), strtol 34-57 -> 15-22 ns,
  isdigit 2.2 -> 1.4 ns; 0 allocations. The parsers are open: the host's atoi/strtol are 1.3-1.6x faster.
- Crackdown's 0x82AB61E0 is `_wtoi`, not `_atoi64`; the wide parsers (`_wtoi`, `wcstol`) and the builds that do not
  match yet (SvR 2009 and Far Cry 3's strtol, three titles' memcpy_s, two titles' _wcsicmp...) are next.

### XAPI's CreateFiber and ConvertThreadToFiber (2026-12-22)

The two fiber functions left beside the guest fibers (2026-12-17: SwitchToFiber, DeleteFiber,
ConvertFiberToThread). Neither only wraps a kernel export: CreateFiber takes a 2640-byte structure from the title's
allocator (XMemAlloc, tag 0x64830000), a stack from MmCreateKernelStack (the structure freed when there is none),
zeroes the 80 bytes under the stack top and fills the structure; ConvertThreadToFiber takes the structure for the
running thread, copies three of its words and makes it the thread's fiber (SetLastError 1280 when there is one).
`tools/xapi_fibers.py` finds both in the generated code by their instructions (two builds of CreateFiber: the last
stores in two orders) and cross-checks what they call (one allocator, its free, the last error's setter,
MmCreateKernelStack, memset, one tag, the start thunk); `any360_bind_xapi_fibers` binds them with the rest of the
family, so a title that has the line gets them on its next build.

| Function | Library | Handler | Declines | Bound in (by instructions) |
|---|---|---|---|---|
| `CreateFiber` | XAPI | `XapiCreateFiber` | a frame, control region, thread or process that is not plain memory | Forza Motorsport 2 (0x82754DB0), Far Cry 3 (0x8362B1C0) |
| `ConvertThreadToFiber` | XAPI | `XapiConvertThreadToFiber` | a frame, control region or thread that is not plain memory | Forza Motorsport 2 (0x82754CD0), Far Cry 3 (0x8362B0E0) |

- The natives call the title's own allocator, free and setter through the hookable `sub_` symbols, each with the
  registers and return address the function's code has at that call (the callees save them in their frames), and
  write the function's frame below r1 and r12.
- Run as host routines only with `--any360_xdk_unchecked=true` (off by default). The verify mode runs the original,
  puts the thread's fiber word, last error and frame back, runs the native, compares the result, r12, the frame,
  the last error, the thread's fiber word and the structure (each side against its own stack top), releases the
  native's structure and stack and keeps the original's. The in-game check is pending in both titles.
- `xdk_xapi_tests` (the composed native against a step-by-step model, xapi_reference.h, 3,000 calls with edge
  sizes and failures), `host_xapi_fiber_create_tests` (the handlers against both titles' recompiled functions,
  `tools/xapi_fiber_models.py`: every byte of an 8 MB arena, r1, r3, r12, r13, r27-r31 and lr, the calls they
  make, 400 calls a function a title; the verify mode), `tools_xapi_fibers_tests` (the recognizer, both orders,
  the refusals).
- Measured: docs/perf/archive/2026-12-22-xapi-fiber-create/ (NOTES.md, LIMITS.md).

### D3DDevice_CreateTexture, and Mirror's Edge's binders (2026-12-22)

CreateTexture does not only wrap a system call: it takes its 52-byte header (attributes 0x64800000), the base level's
memory and the mips' from the title's own allocator, and its header function (XGSetTextureHeaderEx: the levels count,
the size function, a level's bytes, the format's block) computes the sizes and fills the header. The native
(`texture::CreateTexture`, any360/host/xdk_natives.h; the layout and the fill in `any360/xdk/d3d_texture.h`) computes
them itself and calls the same allocator (and, on a refusal, the same free) with the frame, registers and return
addresses the title's own calls have. `tools/d3d_textures.py` finds it in the generated code by its instructions: three
root shapes (Crackdown's frees through a scoped object), six header functions, two levels functions, five size
functions, five level-bytes functions, each shape checked against the native by `host_d3d_texture_tests`; anything
else is refused. `any360_bind_d3d_textures(<target> <generated folder>)` writes the binding and registers the
self-test case (`ANY360_D3D_TEXTURE_CASE`, d3d_cases.h: each call settled on both sides, the header compared with its
memory's address bits cleared, then given back through the title's free).

| Function | Library | Handler | Declines | Read in (by instructions) |
|---|---|---|---|---|
| `D3DDevice_CreateTexture` | D3D | `D3dCreateTexture` (`D3dTextureBuild`) | a type it does not handle (not 2D, volume, cube, array, line), more than 32 levels, a format whose block holds less than a byte (the original traps), a frame or table not plain memory, a line texture in Test Drive Unlimited's runtime (laid out as 2D) | Crackdown 0x826AEC58, The Simpsons Game 0x82440578, Test Drive Unlimited 0x82672FF0, Black Ops 0x824A1D10, Mirror's Edge 0x82812418, GTA IV 0x829D3400, Burnout Paradise 0x825BDF18, Far Cry 3 0x836572A0, Forza Motorsport 2 0x8236BEA0, Fable II 0x82B923B8, Sonic 0x8253A8D8, SvR 2009 0x82254EF0; modules (`any360_bind_d3d_textures(... MODULE)`): Split/Second 0x888D37D8 and 0x9804E5F8, Burnout Paradise 0x8868B700 |

- Need for Speed: Most Wanted's 0x82589EA8 is the 2005 runtime (a 40-byte header): not read, its own code runs.
- Run as a host routine only with `--any360_xdk_unchecked=true`; verify runs the title's call and checks the native's
  fill on its header and whether it asked for mip memory. The in-game check is pending everywhere.
- Mirror's Edge's SetTexture (0x828127E0), SetStreamSource (0x82802790) and sampler filters (0x82801BF0, 0x82801D98)
  are the existing natives on its layout: `D3dLayout` gained `texture_record` (SetTexture's release record below the
  caller's stack pointer: 80, Mirror's Edge 112), `stream_record` (64) and `stream_offset` (1; Mirror's Edge 0: its
  SetStreamSource binds from the buffer's start), and Mirror's Edge's layout its fetch constants (1152), vertex fetch
  constants (1912) and filters' table (0x821CD2D8), read by hand (titles/mirrorsedge/d3d_layout_read.json).
- Tests: `host_d3d_texture_tests` (every title module's recompiled CreateTexture, `tools/d3d_texture_models.py`: 3,000
  calls a module, every byte, r1, r3, r12, r13, r14-r31, lr and every allocator and free call; the handler's modes),
  `xdk_d3d_binder_variants_tests` (the binders against Crackdown's and Mirror's Edge's recompiled functions on each
  layout), `tools_d3d_textures_tests`.
- Measured: docs/perf/archive/2026-12-22-d3d-texture-variants/ (NOTES.md, LIMITS.md).

### XAudio's mix of one voice into another (2026-12-22)

Crackdown's city spent 17.2 ms of a core a second in `sub_82A4B7C8`, half in the mix ramp already native, half in
the function's own code: XAudio's lock, the matrix walk and its scalar steps, the overwrite mode, the copies and the
clears. The whole function is now one native (`xdk::XAudioMix`, `layer/xdk/include/any360/xdk/xaudio_mix.h`), the
mix ramp's loop shared with `XAudioMixRamp` (`xaudio.h`), the copies and clears through `XMemCpy` / `XMemSet`.

| Function | Library | Handler | Declines | Crackdown | Test Drive Unlimited | The Simpsons Game |
|---|---|---|---|---|---|---|
| mix of one voice into another | XAudio | `XAudioMix` (lock, XMemSet's step global) | a null voice, no FMA3, samples off 16 bytes, memory not plain, a format step that divides by zero, writes over what it reads, a clear without a step of 16 | 0x82A4B7C8, binding prepared, in-game check pending | 0x826B5240, not bound | 0x82C3DC08, not bound |

- The lock is the host's part: the native takes it through the title's own kernel imports, with r1 at the function's
  frame; its address is a build's global (Crackdown 0x82D2AF58, Test Drive Unlimited 0x82C20700, The Simpsons Game
  0x82E2D980), given by the binding.
- Its arithmetic as the title's code does it: the steps in single precision with the flush mode off, the vectors with
  it on (the host's control word written only where the mode changes), the gain wanted stored back as the scalar unit
  stores it (a signalling NaN comes back quiet).
- `xdk_xaudio_mix_tests` (against the model, both vector widths, declines) and `xdk_xaudio_mix_original_tests`
  (against Crackdown's own statements made into a model by `tools/ppc_model.py` at build time, through the PowerPC
  ABI: 2,900 calls, 0 different), `host_xdk_xaudio_mix_tests` (the binding: native path, declines, verify and bench
  with the lock held around both sides).
- Measured (docs/perf/archive/2026-12-22-xaudio-mix/, ten locked runs on lanes A and B): against Crackdown's own code
  through the PowerPC ABI, one entry 351.5 -> 50.8 ns (6.9x), 12 entries 3,570 -> 274 ns (13.0x), overwrite 6.0x,
  without a matrix 7.8-14.3x; the model 11-25x slower than the native; 0 B, 0 allocations. The bound (LIMITS.md: the
  samples alone through a hand-written AVX2 kernel, or the call) leaves 7.3-19.0x to win at most: three shapes within
  1.5x of it (limit), six open (155-268%: the plan's checks, about 20 ns a call, and the lock, scalar steps and flush
  mode switches, 5-56% over the samples).

### The XDK's XMemDecompressStream (2026-12-23)

GTA IV decodes every resource through XMemDecompressStream (0x829A4418): XMemCompress's chunks (a big-endian size,
0xFF and the frame's size before it when the frame is not 32 KiB, then an LZX bitstream) taken in any number of input
bytes and given in any number of output bytes. The native is `any360::sys::XMemStream`
(`layer/sys/include/any360/sys/xmem_stream.h`) on LDIDecompress's LZX decoder, in its XMem mode: XMemCompress
writes no padding byte after an uncompressed block of odd length, where CAB does (`set_odd_block_padding`).

| Function | Library | Handler | Declines | GTA IV |
|---|---|---|---|---|
| `XMemCreateDecompressionContext` | XAPI | `XMemCreateDecompressionContext` (the title's code, then a host stream for a codec 1 stream context) | a window the decoder does not cover: no host stream | 0x829A4490 |
| `XMemResetDecompressionContext` | XAPI | `XMemResetDecompressionContext` (the title's code, then the stream restarted) | - | 0x829A43F0 |
| `XMemDestroyDecompressionContext` | XAPI | `XMemDestroyDecompressionContext` (the stream forgotten, then the title's code) | - | 0x829A4440 |
| `XMemDecompressStream` | XAPI | `XMemDecompressStream` | no host stream; memory that is not plain at a stream's first call (the stream left to the title's code until its reset) | 0x829A4418, binding prepared, in-game check pending |

- The whole group is bound together: the decompress handler finds its stream through the create binding, one host
  stream a guest context (`XMemDecompressStreams()`, a mutex held only to find, add or forget), nothing allocated by
  a call, history from the stream's own window, never the destination.
- Returns: 0x80004005 when the context's codec word is not 1, else 0 on every path, as the title's code (its stream
  layer ignores its decoder's result): the end of the data, a small output and bad data show only in the two sizes.
  A corrupt chunk gives no output, is read whole and resets the decoder (the title's code goes on with stale state).
- Run as host routines only with `--any360_xdk_unchecked=true`; the verify mode compares r3, both sizes and every
  destination byte with the title's code.
- `sys_xmem_stream_tests`, `xdk_xmem_stream_builds_tests_gta4` (GTA IV's own code in lockstep through the PowerPC
  ABI: cuts near every chunk header, two contexts interleaved and threaded, resets, a corrupt chunk, 2,157 checks;
  with `every`, every cut of every stream into two calls, 706,799 checks; 0 different),
  `host_xdk_xmem_tests` (the four handlers, verify mode). Streams made by cabinet.dll, their CAB padding bytes taken
  out; no game data in the repository.
- Measured (docs/perf/archive/2026-12-23-xmem-decompress-stream/): 2.76-5.42x GTA IV's code (text 721 -> 213 us for
  200 KB), 1.11-2.84x cabinet.dll's FDI, 0 B, 0 allocations; at the LZX decoder's own rate (LIMITS.md). Fable II's
  82CBD490 is the one-shot XMemDecompress on the same decoder core, not native yet.

### Found on the way

- Crackdown crashed after 40 to 55 seconds with a gamepad connected and the input group on `any360::sys`: its
  host code (the button-glyph overlay) and Any360's input sampling thread both called the runtime's input system,
  which takes one caller at a time. `any360::host::rexglue::LockHostInput` is the lock a title's host code takes
  around such a call; the overlay takes it.
- Crackdown's title screen, left without a frame limit (more than 1,500 frames a second), does not take the Start
  button; at 60 frames a second it does. Not looked into: it is the title's port, not a native function.
- Crackdown's start took 32 seconds with the files on `any360::sys` (a file read one byte at a time, the host file
  opened for each byte): docs/SYS_BINDING.md, step 2.
- The cure for that start (a handle keeps its host file open) broke The Simpsons Game for a night: with it, the
  host's kernel reads straight into guest memory, and it does not write to pages the renderer has protected to see
  the title's writes; a level's files read as 0 bytes. The native functions were suspected first (they were bound
  the same evening) and cleared by `--any360_xdk_natives=false`, then by `--any360_xdk_skip`. The cause, the fix and
  the tools that found it: docs/SYS_BINDING.md, step 2.
- The Simpsons Game called `XamContentCreate` with an empty file name and "create always": the content path was
  then its type's folder, emptied with every save in it. A package with an empty name is refused now
  (`Xam::ContentPath`).
- The check in game crashed a title by itself (the bytes it put back between its two sides) and called another
  thread's write a difference: "The check in game", above.
- The Simpsons Game's menus run at 22 frames a second instead of 30 on some launches, the window shown (30 every
  time minimized): the renderer's thread waits in the presentation of each frame. Not looked into here: it is
  presentation, not a native function.
