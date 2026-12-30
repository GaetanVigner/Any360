---
name: any360-native-function
description: The steps to move one function into Any360 (XDK CRT/XAPI/XAudio/D3D, zlib/libpng, a system call of any360::sys, a studio's shared engine code) - model it, write the native, test every output, bench it against the original through the PowerPC ABI, prove it on each title's own code, register it, archive it, land it. Use whenever a title function or a system call is replaced by Any360 code, or a native is found slower or wrong.
---

# Moving a function into Any360

The written rule is `docs/NATIVE_FUNCTIONS.md` (library functions), `docs/D3D.md` (the D3D runtime), `docs/SYS.md`
(system calls) and `docs/perf/README.md` (the 100x rule); `CONTRIBUTING.md` gathers them. Before starting, check
`db/xdk.json`, `db/system_calls.json` and `docs/NATIVES.md`: generated pages lag behind the database, and the function
may already be native (then the work is its proof, its speed or its tracking row, not a second native).

1. **Read the original** in a title's recompiled code (`generated/default/*_recomp.*.cpp`, the PowerPC in the
   comments) and every function it calls: what it reads, writes (the caller's parameter area, the stack below r1),
   returns, and which registers its callees receive. For a system call, the behaviour comes from the console's
   documentation or from the title code that consumes the result, never from what ReXGlue does; where neither tells,
   say so in NOTES.md, keep the safer behaviour and log a line.
2. **Write the reference model** (`layer/xdk/include/any360/xdk/<library>_reference.h`): the plainest form of the
   function's work. Then **the native** (`layer/xdk/include/any360/xdk/`, host part in
   `layer/host/rexglue/include/any360/host/xdk_natives.h`; system calls in `layer/sys`): validate every input before
   the first write and decline (the original runs) outside what was modelled; guest memory only through
   `any360::xdk::Memory` / `IsPlainMemory`; no title address, size or behaviour in `layer/xdk`; nothing allocated a
   call. No justification comments: why, what was measured and what was rejected go in NOTES.md and the commit.
3. **Unit tests** of every byte written and every value returned against the model (accepted calls match it, declined
   calls leave memory untouched), registered with CTest beside the directory's other tests and given a class:
   `add_test(NAME x COMMAND x)` then `any360_parallel_tests(x)` / `any360_cpu_tests` / `any360_gpu_tests`
   (`cmake/any360_test_class.cmake`); per-title tests through `any360_xdk_title_tests` (`layer/xdk/CMakeLists.txt`).
   For D3D natives, also a self-test case (`layer/host/rexglue/include/any360/host/d3d_cases.h`, registered in the
   title with `ANY360_D3D_CASE`).
4. **Benchmark**: ns, host bytes and allocations a call (`xdk_bench::PrintAllocated`) for the model, the `first`
   version (never edited), the current one and each measured title's mix; the original timed through the PowerPC
   ABI a title calls it by (`host_d3d_limit_bench_<title>`, `xdk_crt_limit_bench*`, `sys_abi_bench` for system
   calls), and the host's own function when it does the same work.
5. **Speed bar**: at least 1x the title's code to bind; the function closes only at 100x on
   every measure or with a limit proof (a `LIMITS.md` row: Function | Measure | Any360 (ns) | Bound (ns) | Basis, the
   bound from bandwidth, dependency chain, uops (`llvm-mca`) or the unavoidable call, `docs/perf/README.md`). 0 bytes
   and 0 allocations a call. Keep an optimization only when the bench confirms it on every title's mix and the tests
   still pass; one change at a time when a gain is given a cause.
6. **Prove it on each title's own code**: `xdk_own_code_tests_<title>` (`tools/own_code_checks.py`,
   `titles/<title>/own_code.json`) or the title's D3D self-test case, 0 different, the native taking calls; record it
   in `db/native_proofs.json` (`tools/native_proofs.py --add`). In-game verifies and launches are the ports handler's,
   not this session's. Reading code or matching another title's instructions
   is not proof.
   A title's own function rewritten in its port follows the same steps and binds with
   `ANY360_TITLE_BIND(address, native, writes)` (`any360/host/title_natives.h`, `docs/NATIVE_FUNCTIONS.md`).
7. **Bind**: `ANY360_XDK_BIND(<address>, <Handler>)` or `ANY360_D3D_BIND(<address>, <Name>OrOriginal)` in the title;
   unproven binds stay on the port's work branch. A native behind a switch that is off by default counts as not
   bound. A native slower than a title's code or wrong for it stays bound where it is and gets a row in
   `docs/NATIVES_TRACKING.md` (title, address, function, reason, who fixes it, the version that brings it back,
   status); it is fixed in Any360, never unbound and forgotten.
8. **Archive and register**: results under `docs/perf/archive/<date>-<step>/` (raw outputs at the folder's top level,
   NOTES.md, LIMITS.md), one line in `docs/perf/README.md`, then `python -I tools/perf_index.py`. Register in
   `db/xdk_seed.json` (one entry a line, `perf` names when the bench's rows differ), `layer/sys/native.json`, and the
   title's `d3d_names.json` / `crt_names.json`; then `python -I tools/build_db.py`, `python -I tools/native_roadmap.py`,
   `python -I tools/progress_page.py` (plus `tools/library_progress.py` when bindings changed and
   `tools/native_catalogue.py` when proofs changed). Never edit a generated page by hand.
9. **Land**: the whole suite (`layer\sys\test.ps1`, `-Gpus NVIDIA,Radeon` for GPU code) under the machine lock, then
   `python -I tools/push.py` (data-only commits: `python -I tools/push_data.py`), never a plain `git push`. Database
   changes land on main at once, in their own commit. No "Co-Authored-By: Claude" or "Generated with Claude Code"
   line. Report to the owner, in French, the comparison table: original, Any360, host - ns, bytes, allocations, speed.
