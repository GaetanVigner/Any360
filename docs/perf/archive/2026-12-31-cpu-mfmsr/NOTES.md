# Translated mfmsr without the global lock

31 December 2026, Ryzen 7 7800X3D, lane R of the machine lock (not an exclusive window), `cpu_flow_bench` twice, ns an
instruction, median of 15 (lowest in the run files).

| `mfmsr` | ReXGlue | Any360 | hand |
|---|---:|---:|---:|
| run 1 | 7.80 | 3.59 | 3.35 |
| run 2 | 7.87 | 3.27 | 3.12 |

- Any360 is a full fence and a read of the context's msr; the hand form a locked no-op and the lock count. What is left
  is the fence (the row without it reads 0.25 to 0.32 ns).
- No lock is taken, so a thread holding the region no longer makes `mfmsr` wait; the bench has no second thread and
  does not show that wait.
- Behaviour: the value is the thread's own EE. Tests: `cpu_isa_tests` (`msr_nested`, `msr_disable`, `msr_read`, two
  threads, an interrupt callback).
- The host's callback fix has one call site: `git grep ExecuteInterrupt -- layer` finds only `rexglue.cpp`'s
  `InterruptThread`. ReXGlue's own call site (`graphics_system.cpp`) is its graphics system's.
