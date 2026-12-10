# host_abi_bench pinned inside its mask; a translated function's import call against the recompilation's

Measured on 2026-12-10, Ryzen 7 7800X3D, under lock lane A with cores 0x0F00 (physical cores 4-5): the guest thread
now runs on the lowest logical CPU of the process's affinity mask (here CPU 8, its SMT sibling 9 idle), not on a
fixed CPU 10. `host_abi_bench --check-pin` (ctest `host_abi_bench_pin`, and the suite) checks the pin is one CPU,
inside the mask and its lowest; checked under 0x0F00 (CPU 8), 0x100 (CPU 8) and 0xFC (CPU 2). Three launches, 15 runs
of 1,000,000 calls each: [1](host_abi_bench_run1.txt), [2](host_abi_bench_run2.txt), [3](host_abi_bench_run3.txt).

## The archived glue numbers hold

With the sibling idle the floor drops from 1.70-1.74 ns (8.4 cycles, CPU 10 beside a loaded sibling) to 1.42 ns
(6.9 cycles); every difference [2026-12-10-fx-abi-glue](../2026-12-10-fx-abi-glue/) archived holds: the override's
glue 0.27-0.35 ns (0.25-0.30 there), the handle override's 0.8-1.7 ns (0.9-1.5), the group-off override 11.2-11.9 ns
and 0 B (11.7), ReXGlue's stub 70.7-72.6 ns (70.8). The floor's issue bound (NOTES there: about 4.5 cycles) is now
1.5x under the measure instead of 1.9x.

## The import call of a translated function

Any360's translated code keeps the guest's registers in the context (`ctx.rN` in memory, tools/ppc_translate.py):
a `bl` to an import thunk is `ctx.lr = <return>; ANY360_CPU_CALL_IMPORT(...)`, which calls the export's adapter
directly (CallImport, since a6460e4); nothing is saved or restored around it, and the return path is the adapter's
own store of r3, read in place by the next instruction. The recompilation makes the same `bl` a call of the thunk's
function, which calls the runtime's export through the import table. Both rows on KeQueryPerformanceFrequency (each
side's own export; the bench checks both leave the same r3 and lr), ns (cycles):

| path | ns |
|---|---:|
| the export's adapter called directly (the bound) | 2.66-2.90 |
| ReXGlue's `__imp__KeQueryPerformanceFrequency` called directly | 2.85-2.95 |
| `bl import`, recompiled: lr, thunk, runtime's export | 3.24-3.34 |
| `bl import`, Any360 translated: lr, CallImport | **2.85-3.13** (fastest 2.85, 1.14x) |

Bound: the call has to reach the export, so the adapter called directly through the same loop is the least it can
take; Any360's path is that plus the lr store (0.2 ns, 1 cycle), 93% of the bound. The ceiling against the
recompiled path is 3.24 / 2.66 = 1.2x: no path can be 100x faster than a recompiled import call that already costs
the call plus one more direct call. [LIMITS.md](LIMITS.md) holds this row and the system call override's
(3.32 ns against a 3.05 ns bound, ReXGlue's export 7.61 ns, ceiling 2.5x); `tools/perf_index.py` reads both rows
from host_abi_bench's outputs (`glue_rows`).
