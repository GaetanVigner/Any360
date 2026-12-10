# The guest-to-host call path: its cost, the direct path, and the limit of every call through the ABI

Measured on 2026-12-10, Ryzen 7 7800X3D (Zen 4, 4.9 GHz measured by a chain of dependent adds), one guest thread
pinned to logical CPU 10 (inside 0x3F00), clang RelWithDebInfo, under the machine lock. Raw outputs in this folder.

## 1. What a system call costs on the way in

`host_abi_bench` (new, layer/host/rexglue/tests) times, on a running reference runtime with any360::sys started, the
same loop for every row (r3..r10, r1, r13, lr set, then the call), 15 runs of 1,000,000 calls, fastest run; three
launches before the change ([1](host_abi_bench_before_run1.txt), [2](host_abi_bench_before_run2.txt),
[3](host_abi_bench_before_run3.txt)) and three on the final build ([1](host_abi_bench_after_run1.txt),
[2](host_abi_bench_after_run2.txt), [3](host_abi_bench_after_run3.txt)); fastest of the three launches, ns (cycles),
0 B and 0 allocations a call on every row but the one marked:

| row | before | after |
|---|---:|---:|
| loop + empty function: the ABI call floor | 1.70 (8.3) | 1.74 (8.4) |
| `any360_KeGetCurrentProcessType` called directly | 3.08 | 3.11 |
| the title's override `__imp__KeGetCurrentProcessType`, group on | 9.21 (45) | 3.36 (16) |
| override minus direct: the glue | **6.1** | **0.25-0.30 (1-1.5 cycles)** |
| `any360_NtSetEvent` on an Any360 event, directly | 22.3 | 21.9 |
| the override `__imp__NtSetEvent` (handle routing) | 30.1 | 23.4 |
| override minus direct, per launch: the handle glue | **7.5-8.9** | **0.9-1.5** |
| `any360_KeQueryPerformanceFrequency` directly | 2.64 | 2.70 |
| `CallImport<xboxkrnl 131>` (a translated function's import call) | 2.83 | 2.89 |
| ReXGlue's `__imp__KeGetCurrentProcessType` | 7.32 | 7.67 |
| ReXGlue's `__imp__XamAvatarSetMocks` (a stub: the reference of the ABI rows) | 69.8 | 70.8 |
| the override with the group off (to the runtime) | 51.4, **32 B and 1 allocation** | **11.7, 0 B** |

Before, every override went `__imp__X` -> thread-safe static guard -> `CallSystemExport` (out of line: three atomic
loads, a hash-set probe when calls are kept on the runtime) -> `RunAny360` (out of line: `ParkIfShuttingDown`'s
acquire load, two trace loads) -> the adapter through a pointer. After, the override reads one word
(`direct_calls`: a bit per group set when started, the group on, no tracing, no call kept on the runtime, not shutting
down; bit 31 for handles in any360::sys's range) and tail-calls `any360_X` directly; everything else takes the old
path unchanged. `UpdateDirectCalls` recomputes the word on `StartSystem`, `EnableSystemGroup` and the shutdown
(`any360::sys::BeginShutdown` calls the hook `StartSystem` sets, `SetShutdownHook`), so a title's thread still parks
in its next call whoever starts the shutdown. `system.h` takes the handle range as two words `StartSystem` sets
(`direct_handle_base`, `direct_handle_count`): no new include in a title's files.
Path calls (`ANY360_REXGLUE_BIND_PATH`) keep their per-call routing: reading the path is the decision, not glue.

`CallImport` (layer/cpu) now calls the adapter the generated table names (`tools/cpu_imports.py` writes
`&any360_<name>`): no name lookup at the first call, no static guard. Its cost was already the guard's load
(0.2 ns over the direct call); unchanged within noise, the first call's `strcmp` scan of 823 exports is gone.

Group-off calls built their trace reason (a `std::string`, 32 B) on every call though tracing was off: they now build
it only while tracing (`TracingRuntime`).

Bound of the glue: the override must at least tell Any360 from the runtime, one load and one predicted branch, which
the core issues beside the call (6-wide dispatch, 3 loads a cycle): 0-1 cycle. Measured 0.2 ns = 1 cycle: at the
bound.

Tests: `host_direct_calls_tests` (new, in the suite, two modes: groups switched, and a call kept on the runtime)
checks each call reaches the side the routing picks: before StartSystem, group off, group on, kept on the runtime,
any360::sys's and the runtime's handles, pseudo handles, the handle range's edges, both-sides calls (a symbolic link
made and deleted with the files on), `any360::sys::BeginShutdown` clearing the word.
`cpu_imports_tests` checks every table entry's adapter is kExports'. `host_system_tests` (tracing on: the old path)
unchanged and green.

The ABI call floor itself, from the loop's disassembly (llvm-objdump of host_abi_bench.exe): 9 loads (the argument
block, r1, r13, `base`, the loop bound), 8 stores into the context (r3..r10 as three 16-byte and two 8-byte stores,
r1, r13, lr) plus the return address the `call` pushes, an indirect `call`, the callee's `ret` and the loop's `jb`:
about 25 uops. Zen 4 issues 6 a cycle (4.2), stores 2 a cycle (4.5), taken branches 1 a cycle (3): an issue bound
of about 4.5 cycles. Measured 8.4 with an empty callee: the rest is the indirect call and return pair, which the
callee cannot remove. A callee does at least what the empty one does, so the empty function through the same loop,
measured bare, is the lower bound every row's bound is made of; the reference's `__imp__` pays it too.

## 2. The calls through the ABI (sys_abi_bench)

`sys_abi_bench` now also times an empty function through its own loop before and after its table (1,000,000 calls a
run, the `floor:` line: 1.44-1.46 ns). Three runs on the final build ([1](sys_abi_bench_run1.txt),
[2](sys_abi_bench_run2.txt), [3](sys_abi_bench_run3.txt), 9 runs each). These rows call `any360_X` directly: the
override's glue is not in them, and section 1's change does not move them.

236 rows, 234 with an original (the two `KeDelayExecutionThread (0)` rows have none). Median speed 18.3x, best
49.9x, none at 100x. The original is a stub that returns at once, 65-120 ns through ReXGlue's logging check: 100x
would need 0.65-1.2 ns a call, under the floor every call through the ABI pays.

[LIMITS.md](LIMITS.md) (`tools/abi_limits.py`, the shared limit format of limits-index-format: Function, Measure,
Any360, Bound, Basis) gives each row its bound: its ABI calls (2 for the pairs, 34 for the LDI stream) times the call
floor, the fastest call through the loop over the three runs, the empty function's or a row's: 1.40 ns
(`XamMediaVerificationInject`, under the empty function's 1.44: one call alone is the floor, whichever callee shows
it; the tool stops if any row measures under its bound). Every one of the 234 has a ceiling (original / bound) under
100x (median 50x, at most 56x): **the bound itself is under 100x the reference** for all of them.

Against that bound (Any360 / bound):

- 1 row within 1.25x (the shared "at limit" rule, 80% of the bound or more).
- 136 rows at 1.25-3x: a call plus 1-3 ns of the call's own work (the result's store, a guest-memory read, a
  byte-swapped store, a table lookup); none can reach 100x, the floor alone is over 1% of the stub.
- 53 rows at 3-10x and 44 above 10x: the call's own work sets their time (hashes and ciphers over 256 bytes, bignum
  arithmetic, file and content enumeration, the host clock, LDI decoding), work the stub skips. Their bodies belong
  to fx-kernel (XeCrypt*, Ke*/Rtl*), fx-xam (Xam*) and fx-crt, whose own limit proofs bound them by their work; the
  proof here is the glue's: none of them can reach 100x against a stub.

Not checked in a title: the direct path's exit (threads parking at shutdown) runs in the unit test only; no game
was launched for this change.
