# mftb: where its time goes, and why the hand form is not one

31 December 2026, Ryzen 7 7800X3D, Windows 11, clang++ -O2 -march=x86-64-v3, `any360::sys`'s clock
(`time_base.h`) compiled into a small program (`tb_cost.cpp`, `tb_order.cpp`, kept here). Lane R of the machine lock,
not an exclusive window. Loop cost included ("empty" 0.23 and 0.29 ns).

| read | run 1 | run 2 |
|---|---:|---:|
| `rdtsc` | 7.02 | 7.19 |
| `rdtscp` | 13.49 | 14.18 |
| `lfence; rdtsc` | 12.29 | 12.71 |
| clock on the host's clock (QPC), the default | 16.85 | 17.04 |
| clock on the processor's counter (`rdtscp`), `UseProcessorTimeBase` | 14.87 | 15.29 |
| the same clock reading `rdtsc` | 6.95 | 7.16 |
| `TimeBase()` | 17.06 | 17.91 |

- The clock's own arithmetic costs nothing here: with `rdtsc` it reads as fast as the bare instruction. The time is
  the ordered read of the counter.
- The unordered read is not usable: `tb_order.cpp` publishes a read on one thread and reads after it on another. Of
  200,000,000 reads each:

  | read | earlier than the published value | worst |
  |---|---:|---:|
  | clock on the host's clock (QPC), the default | 0 | 0 |
  | clock on the counter, `rdtscp` | 0 | 0 |
  | the same clock reading `rdtsc` | 299,862 | 17 ticks |
  | `rdtsc` alone | 318,099 | 1556 cycles |
  | `rdtscp` alone, `lfence; rdtsc` | 0 | 0 |

  (The first program, bare instructions only, saw 2,813,127 for `rdtsc`, up to 2438 cycles.) `time_base.h` promises a
  count that never goes back from one thread to another. So the 5.4 ns hand form of `cpu_flow_bench` (`rdtsc` times a
  fraction) does not do the same work.
- `lfence; rdtsc` read 1.2 to 1.5 ns under `rdtscp`. Not proposed: whether `lfence` orders the read depends on the
  processor's configuration, `rdtscp`'s wait does not.
- A title on the Any360 host already routes `QueryGuestTickCount` to `TimeBase()` (`rexglue.cpp`,
  `module_host.cpp`), so pointing the translated `mftb` at `TimeBase()` directly would save one call and a flag test,
  and lose the time base check. Not proposed. `cpu_flow_bench`'s 20.8 ns "ReXGlue" row is the runtime's clock without
  that override.
- What a title can do today: `UseProcessorTimeBase()`, about 2 ns a read under the default.
- Not settled: how the console orders `mftb` with a load; no document read for it. The safer behaviour is kept.

No code changes. The row stays "open".
