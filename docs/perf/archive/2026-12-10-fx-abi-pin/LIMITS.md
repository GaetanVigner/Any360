# Limits: a title's call paths (host_abi_bench)

Bound = the same export's adapter called directly through the same loop (the ABI call floor, 1.42 ns, plus the
call's own work): any path from a title's code to the export makes at least that call. Fastest of three launches.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| KeQueryPerformanceFrequency import call | bl from translated code | 2.85 | 2.66 | any360_KeQueryPerformanceFrequency called directly (floor 1.42 + 1.24 of the call); Any360 adds the lr store and the direct call; recompiled path 3.24, ceiling 1.2x |
| KeGetCurrentProcessType system call | title override, group on | 3.32 | 3.05 | any360_KeGetCurrentProcessType called directly; the override adds one load and one branch; ReXGlue's export 7.61, ceiling 2.5x |
