# One guest time base

## The clock

`any360/sys/time_base.h`. The processor's counter, scaled by one 64 x 64-bit multiplication, over segments of at most
one second; each segment starts at or after the end of the one before and is scaled to meet the host's clock at its own
end. Where the counter is not invariant, or the host does not use it for its own clock, every read takes the host's
clock; asked once. `rdtscp` and not `rdtsc`: a read may not pass the loads before it, else a thread that has seen
another's value could read an earlier one.

- Windows trusts the counter when it is invariant and QueryPerformanceFrequency is 10 MHz (the rate Windows gives when
  its own clock is the counter); Linux when it is invariant and `current_clocksource` is `tsc`.
- The segment change takes a mutex, once a second.
- A counter that leaps by less than the rest of a segment is not seen before the segment's end; the count is then ahead
  by that much and runs 0.1% slow until the host's clock catches up. It never goes back.

Every `mftb` of the recompiled code is a call of `rex::chrono::Clock::QueryGuestTickCount()`, imported from the runtime.
`system_exports.inc` now defines that function in the title (`ANY360_REXGLUE_BIND_TIME_BASE`, left out with
`ANY360_REXGLUE_SKIP_TimeBase`), and a guest DLL's module forwards to the executable's: one clock a process. InterruptTime
and the tick count derive from it. The runtime's own clock settings (`clock_no_scaling`, `clock_source_raw`, its time
scalar) no longer reach `mftb`. In 0.1.1492 this reached every title, with no switch. Since
[2026-12-26-time-base-switch](../2026-12-26-time-base-switch/) the counter is behind `any360_time_base_processor`, off.

## Against the clock before

At the default rate. On a scripted machine (`sys_time_base_tests`):

The clock before is the runtime's `src/core/clock.cpp`, SegmentGuestTicks: the host's ticks since a fixed base, times
the reduced ratio, rounded down once; no error adds up from read to read. The test holds that formula.

- from the host's clock: the same value at every read, at five rates of that clock;
- from the processor's counter: the clock before gave the host's 100 ns steps, 5 ticks each; this one gives the ticks
  between them. Not the same values: -8 to +6 ticks from the clock before, 733,855 of 5,000,000 reads identical (the
  test allows -10 to +15 ticks, 0.2 to 0.3 us).

## The rate: known and open

`mftb`, KeQueryPerformanceFrequency, InterruptTime and the tick count run on one rate. The default is the one titles have
had, 50,000,000. `any360_time_base_49875`, off, read once at the start, makes it 49,875,000 for all of them together. The
log says at a title's first KeQueryPerformanceFrequency which one it is told, and that the console's is unconfirmed.

**With the default, code that divides `mftb` by its own 49,875,000 measures time 0.25% long.** Known in:

- Burnout Paradise 8259B178, 8259B640; its update 88669B50, 8866A018 (a difference of `mftb` divided by the constant);
- Fable II 82B41C90, Forza Motorsport 2 82460670 and 82531DC0 (the constant as a clock's frequency).

No title's code holds 50,000,000. A title's constant does not settle what the console does. What was looked for:

| Source | Says | Settles it? |
|---|---|---|
| libxenon, `libxenon/drivers/ppc/timebase.h` (github.com/Free60Project/libxenon, master, read 2026-12-25) | `#define PPC_TIMEBASE_FREQ (3192000000LL/64LL)`, 49,875,000; its `drivers/time/time.c` waits by it | for the processor's `mftb`: independent of Microsoft's titles and written for the hardware, but not its maker's document. Not for the export |
| ReXGlue and Xenia (`src/system/runtime.cpp:108`, `src/xenia/emulator.cc:213`) | 50,000,000, no source given | no |
| console documentation, SDK headers, the console's kernel | not on this machine, not found in public | they would |

Open: the return value of ordinal 0x83 of the console's kernel, KeQueryPerformanceFrequency.

## The origins, with the threads' exports left to the runtime

Which clock each wait uses, with the threads' group (KeQuerySystemTime, GetTickCount...) on the runtime and the objects'
on Any360, or the other way round (`any360_sys_groups`, or an export named in `any360_sys_runtime_calls`):

| Wait | Clock | Two origins? |
|---|---|---|
| relative timeouts, delays, `select`, spins | the host's steady clock, a length | no |
| absolute timeouts of KeWaitForSingleObject, KeWaitForMultipleObjects, NtWaitFor*, NtSignalAndWait*, NtRemoveIoCompletion on Any360 | Any360's SystemTime, the host's wall clock | **yes** if the title's KeQuerySystemTime is the runtime's: its start's wall time plus its own ticks |
| absolute due times of NtSetTimerEx on Any360 | the same | **yes**, the same |
| absolute KeDelayExecutionThread | the threads' group, with KeQuerySystemTime | no |
| absolute due times on the runtime's timers, threads on Any360 | the runtime's system time | **yes**, the other way |
| absolute timeouts of the runtime's waits | none: it asserts, and does not wait | not reached |

None of these is the time base: `tools/test_time_origins.py` holds that no wait of `any360::sys` reads it. The distance of
the two system times is measured by `sys_runtime_tests`, which also runs an absolute wait across them. It was there before
this change. With both groups on one side, the default, nothing mixes.

`mftb` itself is the layer's in either case, so a title whose tick count stays on the runtime sees the two counts start
some milliseconds apart; no wait compares them.

## What shows it

| Program | What |
|---|---|
| `sys_time_base_tests` | on clocks the test moves, at 50 MHz and at 49.875 MHz: five counters' rates, a rate that drifts 50 ppm, a counter that restarts, sleeps, leaps, cores apart, a counter not trusted, the values against the clock before. On the host's: 5 million reads of one thread, values handed over between pairs of processors, all threads at once for 3.5 s, low bits, KeQueryPerformanceFrequency, InterruptTime and the tick count in order with it, drift over 10 s (fails past 10 us, prints the worst) |
| `host_module_natives_tests clock` | the time elapsed over 10 s as a title computes it, `mftb` over the frequency it is told, in the executable and in a guest DLL: the host's within 10 us; one order across the two |
| `host_time_base_tests` | the override: the runtime's symbol reads the layer's clock |
| `sys_runtime_tests` | a relative and an absolute wait across the runtime's and Any360's clocks |
| `sys_time_base_bench`, `host_clock_bench` | a read, the counter alone, the host's clock, the runtime's guest clock |

## Times

2026-12-26, landing build aae8660b, lane A, cores 8-11, a game test running on cores 12-15, two rounds of 21 runs (15 for the sort), the best of the two; 0 bytes and 0 allocations a call on every row.

| Read | ns a call |
|---|---:|
| a call that reads no clock | 1.0 |
| `mftb`, the runtime's guest clock (before) | 21.4 |
| `mftb`, Any360's time base | 15.3 |
| the host's own QueryPerformanceCounter | 15.4 |
| the fallback, where the processor's counter is not trusted: the host's clock, scaled | 35.2 |
| the processor's counter alone, after the loads before it (`rdtscp`) | 13.2 |
| the processor's counter alone, in any order (`rdtsc`) | 6.8 |

1.4x the runtime's clock, and as fast as the host's own call. The limit is the instruction: `rdtscp` alone is 13.2 of
the 15.3 ns; `rdtsc` would save 6 ns and let a read pass the loads before it.

**Slower in one case: the fallback.** 35.2 ns against 21.4 for the runtime's clock, 0.6x, on a machine whose counter is not
trusted. Measured here by taking that path on purpose; this machine does not. On a machine that has to, the host's clock
itself is another timer and costs more than here, not measured. See
[2026-12-26-time-base-switch](../2026-12-26-time-base-switch/).
