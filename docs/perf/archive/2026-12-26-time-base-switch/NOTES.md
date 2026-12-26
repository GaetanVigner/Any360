# The time base's source behind a switch

`any360_time_base_processor`, off by default, read once at the start; the log names the source once.

0.1.1492 put `mftb` and the kernel's clocks on the processor's counter in every title. The counter does not give the
values titles had: -8 to +6 ticks from the clock before, 733,855 of 5,000,000 reads identical. So it is a choice now,
and off is what titles had.

## Off, against the version before 0.1.1492

| Clock | Before | Off |
|---|---|---|
| `mftb` | the runtime's `Clock::QueryGuestTickCount`: the host's ticks since a base, times the ratio | the same values, origin included. The ratio is a whole number (10 MHz host, 50 MHz: 5): computed in Any360, aligned at the start on a read of the runtime's function between two equal reads of the host's clock. Any other ratio: the runtime's function is called |
| KeQueryPerformanceFrequency | 50,000,000 | the same |
| InterruptTime | the host's clock since the program's start, in 100 ns | the same formula, on its own start count |
| tick count | InterruptTime / 10,000 | the same |

What stays different:

- The runtime's function is called when the ratio is not whole: `any360_time_base_49875`, or a host clock whose rate
  does not divide the time base's, such as Linux's 1 GHz.
- The ratio is read once, at the start. A later change of the runtime's guest frequency or time scalar does not reach
  `mftb` where the values are computed. Any360 makes none after that.
- A read of `mftb` before the alignment counts from Any360's own origin, and the alignment is then refused; the log
  says so.
- InterruptTime counts from the program's start, as before; that moment is another one in each run.

## On

As 0.1.1492: the clock of [2026-12-25-guest-time-base](../2026-12-25-guest-time-base/), from its own origin.

## In game

With `--any360_xdk_verify=true`, one read of 16 on each thread takes the host's clock, the counter's clock and the
host's clock again, from one origin; a count between the two is 0 ticks apart. The last log line, "Any360 time base
check", gives the reads compared, the most ticks ahead and behind, and the reads that went back. With the switch off
the counter's clock runs beside the title's, which does not read it. No title has run with it yet.

## What shows it

2026-12-26, 23 tests of 23 passed on the change's own build:

| Program | Off | On |
|---|---|---|
| `sys_time_base_tests`, scripted clocks, six host rates, 50 and 49.875 MHz | of 1,000,000 reads a rate, `mftb`, interrupt time and tick count: 0 different from their old forms | the tests of 0.1.1492 |
| `host_time_base_tests`, this machine, the runtime's own function around each read | 0 of 5,000,000 reads outside the two around them, at 50 and at 49.875 MHz | the check in game: at most 2 ticks ahead and 1 behind the host's clock, 0 back, 62,500 reads compared |
| `sys_runtime_tests` | 33 system calls, a relative and an absolute wait, 0 failing | the same |
| `host_module_natives_tests clock`, 10 s, executable and guest DLL | the host's time within 1 ns | within 40 ns |

## Times

2026-12-26, `host_clock_bench` of the published code (suite tree 42ed27b3), one program, lane A, cores 8-11, twelve
rounds of 21 runs of 200,000 calls: the median of the rounds' best runs; 0 bytes and 0 allocations on every row
([host_clock_bench.txt](host_clock_bench.txt)).

| Read | ns a call | Against before |
|---|---:|---:|
| `mftb`, the runtime's guest clock (before) | 21.23 | 1x |
| `mftb`, off | 17.45 | 1.22x |
| `mftb`, the processor's counter | 15.47 | 1.37x |
| `mftb`, the counter asked for and not trusted | 17.25 | 1.23x |
| QueryPerformanceCounter, the title's code on the runtime's clock (before) | 21.61 | 1x |
| the same, off | 17.84 | 1.21x |
| the native, off | 17.85 | 1.21x |
| InterruptTime before | 15.87 | 1x |
| InterruptTime, off | 15.86 | 1.00x |
| the host's own QueryPerformanceCounter | 15.07 | |

InterruptTime first measured 17.16 ns against 16.30: the switch behind a call and the host's rate behind a guarded
static, both constants now. Two shorter rounds beside other work gave 0.95x and 0.99x on the same code.

Not timed: off when it calls the runtime's function. Not built: Linux. No title has run with it yet.
