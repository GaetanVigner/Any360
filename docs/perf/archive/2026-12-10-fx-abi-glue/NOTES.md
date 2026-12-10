# The guest-to-host call path: its cost, the direct path, and the limit of every call through the ABI

Measured on 2026-12-10, Ryzen 7 7800X3D (Zen 4, 4.9 GHz measured by a chain of dependent adds), one guest thread
pinned to logical CPU 10 (inside 0x3F00), clang RelWithDebInfo, under the machine lock. Raw outputs in this folder.

## 1. What a system call costs on the way in

`host_abi_bench` (new, layer/host/rexglue/tests) times, on a running reference runtime with any360::sys started, the
same loop for every row (r3..r10, r1, r13, lr set, then the call), 15 runs of 1,000,000 calls, fastest run; three
launches before the change ([1](host_abi_bench_before_run1.txt), [2](host_abi_bench_before_run2.txt),
[3](host_abi_bench_before_run3.txt)) and three after ([the first set](host_abi_bench_after_first_set.txt)). ns
(cycles), 0 B and 0 allocations a call on
every Any360 row:

| row | before | after |
|---|---:|---:|
| loop + empty function: the ABI call floor | 1.71 (8.4) | 1.71 (8.4) |
| `any360_KeGetCurrentProcessType` called directly | 3.08 | 3.27 |
| the title's override `__imp__KeGetCurrentProcessType`, group on | 9.21 (45) | 3.49 (17) |
| override minus direct: the glue | **6.1** | **0.2 (about 1 cycle)** |
| `any360_NtSetEvent` on an Any360 event, directly | 22.3 | 21.9 |
| the override `__imp__NtSetEvent` (handle routing) | 30.1 | 23.4 |
| override minus direct: the handle glue (per launch) | **7.5-8.9** | **1.1-1.6** |
| `any360_KeQueryPerformanceFrequency` directly | 2.66 | 2.86 |
| `CallImport<xboxkrnl 131>` (a translated function's import call) | 2.83 | 3.05 |
| ReXGlue's `__imp__KeGetCurrentProcessType` | 7.3 | 7.5 |
| ReXGlue's `__imp__XamAvatarSetMocks` (a stub: the reference of the 231 rows) | 70.0 | 70.0 |
| the override with the group off (to the runtime) | 51.4, 32 B and 1 allocation | 15.9-20.1, 0 B (second run) |

Before, every override went `__imp__X` -> thread-safe static guard -> `CallSystemExport` (out of line: three atomic
loads, a hash-set probe when calls are kept on the runtime) -> `RunAny360` (out of line: `ParkIfShuttingDown`'s
acquire load, two trace loads) -> the adapter through a pointer. After, the override reads one word
(`direct_calls`: a bit per group set when started, the group on, no tracing, no call kept on the runtime, not shutting
down; bit 31 for handles in any360::sys's range) and tail-calls `any360_X` directly; everything else takes the old
path unchanged. `UpdateDirectCalls` recomputes the word on `StartSystem`, `EnableSystemGroup` and
`BeginSystemShutdown` (settings.cpp now ends the direct calls with the shutdown, so a title's thread still parks).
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
any360::sys's and the runtime's handles, pseudo handles, the handle range's edges, the shutdown clearing the word.
`cpu_imports_tests` checks every table entry's adapter is kExports'. `host_system_tests` (tracing on: the old path)
unchanged and green.

The second launch set ([1](host_abi_bench_after_run1.txt), [2](host_abi_bench_after_run2.txt),
[3](host_abi_bench_after_run3.txt), with the group-off allocation removed) ran on a busier machine (floor 1.74-2.16 ns); its rows
agree with the first set within that noise and the group-off row lost its allocation.

The ABI call floor itself: the loop stores 11 registers into the context (8 arguments, r1, r13, lr) and makes a call,
a return and a loop branch. Zen 4 retires 2 stores a cycle (5.5 cycles for the 11) and one taken branch a cycle
(3), overlapping: a bound of about 6 cycles; measured 8.4. Any implementation of a call pays this; the reference's
`__imp__` pays it too.

## 2. The calls through the ABI (sys_abi_bench)

`sys_abi_bench` now prints the same floor for its own loop (an empty function, `floor:` line): 2.05-2.17 ns over
three runs ([1](sys_abi_bench_run1.txt), [2](sys_abi_bench_run2.txt), [3](sys_abi_bench_run3.txt), 9 runs each,
machine shared under the FIFO lock). These rows call `any360_X` directly: the override's glue is not in them, and the
change above does not move them.

232 rows (230 with an original; the two `KeDelayExecutionThread (0)` rows have none). Median speed 22.1x (19.4x
before, the archive of 2026-11-21), best 75.2x, none at 100x. The original is a stub that returns at once, 65-120 ns
through ReXGlue's logging check: 100x would need 0.65-1.2 ns a call, under the 2.05 ns floor every call pays.

[LIMITS.md](LIMITS.md) (`tools/abi_limits.py`, the shared limit format) gives each row its bound: its ABI calls
(2 for the pairs, 34 for the LDI stream) times the floor. Every one of the 230 has a ceiling (original / bound) under
100x (median 52x): **the bound itself is under 100x the reference** for all of them.

- 69 rows within 1.5x of the bound: at the call floor (the adapter adds nothing measurable).
- 84 rows within 3x: a few ns of the call's own work (a guest-memory read or byte-swapped store, a table lookup).
- 37 rows at 3-10x and 40 above 10x: the call's own work sets their time (hashes and ciphers over 256 bytes, bignum
  arithmetic, file and content enumeration, the host clock, LDI decoding); the stub skips that work. These are bound
  by their bodies, owned by fx-kernel (XeCrypt*, Ke*/Rtl*), fx-xam (Xam*) and fx-crt; their own limit proofs belong
  with those sessions. Their glue-level proof is here: none of them can reach 100x against a stub.
