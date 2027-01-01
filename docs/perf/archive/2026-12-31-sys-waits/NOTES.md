# 2026-12-31: the system calls a title waits in, off the game

Measurement only: no call changed how it waits, no game launch.

`sys_wait_bench` (new, `layer/sys/tests/sys_wait_bench.cpp`) calls the reference's `__imp__` and Any360's adapter
through the PowerPC ABI from real guest threads of the reference runtime, with the settings a title has: wait looks
every 16 ms, spin pacing, idle back-off and yield pacing on (the last three switched per row in the loops), the 1 ms
timer resolution requested. Four logical processors (mask 0xF00) under the machine lock, lot G; a build of another
session ran on other cores. RelWithDebInfo. Three runs (`sys_wait_bench_run1..3.txt`); `medians.txt` gives each
figure's median and, where the runs differ, its range. `sys_kernel_bench_waits.txt`: the two signalled waits that
`sys_kernel_bench` times (one run; started on the same four processors, which it does not set again after the
runtime's setup, so where it ran is not controlled).

"Processor" is `QueryThreadCycleTime` over the cycles a nanosecond of a spin of the same thread (the unit is the
thread cycle counter, not the core clock). "Asleep" is 1 - processor / time inside the wait, so time ready and not
running counts as asleep. The reference's allocations are inside its DLL and are not counted.

## Calls that return at once

| call | original ns | Any360 ns | Any360 allocations |
|---|--:|--:|--:|
| NtWaitForSingleObjectEx, signalled (`sys_kernel_bench`) | 260 | 62 | 0 |
| KeWaitForSingleObject, signalled (`sys_kernel_bench`) | 301 | 49 | 0 |
| NtWaitForSingleObjectEx, unsignalled, zero time-out | 443 | 58 | 0 |
| KeWaitForMultipleObjects, 4, signalled | 639 | 71 | 1 (16 B) |
| KeWaitForMultipleObjects, 4, unsignalled, zero time-out | 845 | 77 | 1 (16 B) |

All of it is computation. `KeWaitForMultipleObjects`' allocation is the export's `std::vector` of objects.

The bench's threads are the reference runtime's, not Any360's Scheduler's: `NtYieldExecution` therefore takes the
Scheduler's lock to look the thread up (`Scheduler::Find`), which a title's own thread does not.

## A 1 ms time-out that expires (1 thread, 1000 calls)

| call | side | achieved median / p99 ms | processor us a call | ms/s | asleep | allocations |
|---|---|--:|--:|--:|--:|--:|
| NtWaitForSingleObjectEx | original | 1.37 / 2.54 | 3.2 | 2.1 | 99.8% | - |
| NtWaitForSingleObjectEx | Any360 | 2.00 / 3.41 | 8.6 | 4.2 | 99.6% | 2 |
| KeWaitForMultipleObjects, 4 | original | 1.51 / 2.51 | 4.7 | 3.1 | 99.7% | - |
| KeWaitForMultipleObjects, 4 | Any360 | 2.00 / 3.45 | 8.9 | 4.3 | 99.6% | 6 |
| KeDelayExecutionThread | original | 1.52 / 2.33 | 4.4 | 2.8 | 99.7% | - |
| KeDelayExecutionThread | Any360 | 2.00 / 2.51 | 3.4 | 1.7 | 99.8% | 0 |

Any360 ends a 1 ms wait at 2 ms (median), the reference at 1.4 to 1.5 ms. Not changed here.

## A sleeping waiter released by another thread (800 releases a pair, 1.5 to 2.5 ms apart)

Signal to the waiter's return. 2 threads a pair; ranges over 1, 2, 4 and 8 pairs of the three-run medians.

| wait / signal | side | latency median us | p99 us | waiter processor us a wait | asleep | signal us | allocations a wait |
|---|---|--:|--:|--:|--:|--:|--:|
| NtWaitForSingle / NtSetEvent | original | 5.8-8.7 | 12.9-17.2 | 2.1-2.6 | 99.9% | 4.0-7.4 | - |
| NtWaitForSingle / NtSetEvent | Any360 | 8.0-9.6 | 23.2-30.5 | 6.2-6.7 | 99.8% | 5.5-7.2 | 2 |
| KeWaitForMultiple(4) / NtSetEvent | original | 6.5-9.7 | 13.4-22.4 | 4.2-5.1 | 99.8% | 4.1-5.9 | - |
| KeWaitForMultiple(4) / NtSetEvent | Any360 | 8.3-9.9 | 25.1-29.7 | 6.7-7.3 | 99.7-99.8% | 4.7-8.9 | 6 |
| NtWaitForSingle / NtPulseEvent | original | 5.7-8.7 | 12.8-16.1 | 2.0-2.6 | 99.9% | 3.0-6.6 | - |
| NtWaitForSingle / NtPulseEvent | Any360 | 8.3-9.9 | 26.4-28.8 | 6.1-6.9 | 99.8% | 4.8-9.6 | 2 |

A sleeping Any360 wait allocates one map entry an object and one for the thread (and the vector above for
`KeWaitForMultipleObjects`). Its sleep is still `std::condition_variable_any` over the dispatcher's mutex: the extra
processor time and p99 against the reference fit what [2026-12-02-dispatcher-wake](../2026-12-02-dispatcher-wake/)
describes (not on main, not tested here).

Every Any360 wait of the archived runs slept and was released by the signal. A signal allocates nothing. The waiter does
not spin before it sleeps: its processor time is computation (registration, sleep, wake).

## Waiters nothing wakes (4 s)

| side | looks a second | processor ms/s a waiter, 1 thread / 8 threads |
|---|--:|--:|
| original | none | 0.002 / 0.001 |
| Any360, a look every 16 ms (the titles' setting) | 61 | 0.45 / 0.33 |
| Any360, a look every 1 ms | 655-663 | 3.1 / 2.9 |

The looks are Any360's deliberate polling of signal states written straight into guest memory; their cost is all of an
idle waiter's processor time.

## Frame limiter: 5 ms of work, then zero delays until a 16.1 ms deadline (400 frames)

Processor and "asleep" are of the wait part only; ms/s is per second of wall time. 1 thread.

| call | setting | processor ms/s | asleep | us a call | calls a frame | late median us | frames over 200 us late |
|---|---|--:|--:|--:|--:|--:|--:|
| KeDelayExecutionThread(0) | original | 682 | 1% | 0.21 | 52784 | 0.6 | 0.5% |
| | pacer, back-off on | 263 | 62% | 0.26 | 16529 | 0.8 | 2.0% |
| | pacer, back-off off | 203 | 71% | 0.26 | 12516 | 0.9 | 1.2% |
| | no pacing | 682 | 1% | 0.21 | 52088 | 0.6 | 0.8% |
| NtYieldExecution | original | 682 | 1% | 0.20 | 54036 | 0.7 | 1.2% |
| | pacer, back-off on | 189 | 73% | 0.27 | 11520 | 0.9 | 1.5% |
| | pacer, back-off off | 221 | 68% | 0.27 | 13378 | 0.9 | 2.2% |
| | no pacing | 682 | 1% | 0.21 | 51955 | 0.7 | 1.2% |

No host allocation a call. The pacer predicts this cadence, so the back-off changes nothing that the three runs can tell
apart. The 99th percentile of lateness runs from 2 us to 2.4 ms between runs and settings, the original's and the
unpaced rows included: see `medians.txt`.

## Consumer polling a flag set 0.1 to 12 ms after it was consumed (1200 items)

2 threads (the producer is a host thread that spins the last 1.5 ms before it sets the flag). It waits for the
consumer in 100 us sleeps, about 0.5 ms on this host, so the shortest intervals are stretched to that; the back-off
only acts past 2 ms of waiting.

| call | setting | processor ms/s | asleep | late median / p99 us | items seen over 200 us late |
|---|---|--:|--:|--:|--:|
| **nothing done between two waits** | | | | | |
| KeDelayExecutionThread(0) | original | 991 | 1% | 0.6 / 3.5 | 0.1% |
| | pacer, back-off on | 989 | 1% | 0.7 / 2.9 | 0.4% |
| | pacer, back-off off | 990 | 1% | 0.7 / 3.3 | 0.3% |
| NtYieldExecution | original | 987 | 1% | 0.6 / 3.8 | 0.2% |
| | pacer, back-off on | 988 | 1% | 0.7 / 2.8 | 0.2% |
| | pacer, back-off off | 988 | 1% | 0.7 / 5.4 | 0.3% |
| **0.5 ms of work between two waits** | | | | | |
| KeDelayExecutionThread(0) | original | 910 | 1% | 0.6 / 5.7 | 0.3% |
| | pacer, back-off on | 273 | 71% | 377 / 1278 | 64% |
| | pacer, back-off off | 912 | 1% | 0.7 / 4.2 | 0.3% |
| NtYieldExecution | original | 911 | 1% | 0.6 / 3.9 | 0.4% |
| | pacer, back-off on | 271 | 71% | 376 / 1351 | 63% |
| | pacer, back-off off | 910 | 1% | 0.7 / 4.0 | 0.2% |

`medians.txt` also has the unpaced rows.

- With work between the waits, the idle back-off sleeps 71% of the wait and takes about 0.64 of a processor less; the
  work is then seen 0.38 ms late (median), 1.0 to 1.8 ms at the 99th percentile.
- With nothing done between two waits, the back-off never starts. A streak of zero delays ends only at a gap over 50 us
  (`SpinPacer::kStreakGap`), and the back-off needs 16 ended streaks without a cadence.

## Computation or waiting on purpose

- Computation: every call that returns at once; registering, sleeping and waking in a blocked wait (6 to 9 us).
- Waiting on purpose, on the processor: a zero-delay or yield loop that is not slept (0.2 us a call, a whole thread of
  processor), and the pacer's yields before a deadline.
- Waiting on purpose, asleep: the pacer's sleeps, the back-off's slices, the 16 ms looks of a blocked wait.

## What cannot be concluded

- **The profiles' figures are not reproduced.** They give processor time, no call counts, arguments or statuses. What
  follows is inference.
- **Black Ops, `NtWaitForSingleObjectEx`, 48 ms/s (0.1.1152).** Its one caller, 824DE0B8, has 249 ms of its own and
  1180 ms in `__savegprlr_28` under it in 60 s (4 and 20 ms/s). Candidates for the 48 ms/s:

  | candidate | a second | the caller's own time a call it would mean | `__savegprlr_28` a call |
  |---|--:|--:|--:|
  | calls that return at once (62 ns) | about 800,000 | 5 ns | 25 ns |
  | blocking waits (6.5 us) | about 7000 | 0.6 us | 2.8 us |
  | threads looping on 1 ms time-outs (4.2 ms/s each) | about 11 threads, 5500 waits | 0.7 us | 3.6 us |
  | idle waiters (0.45 ms/s each) | about 100 threads | - | - |

  A thin caller and a prologue helper fit the first row and not the others: the title most likely calls in a loop and
  gets an answer at once (signalled or a zero time-out, unknown which). What would settle it is the
  `waits in 10 s: ... taken at once, ... slept` line of a Black Ops log.
- **Black Ops, `NtYieldExecution`, 12 ms/s.** At 0.2 to 0.26 us a call, about 50,000 a second.
- **Mirror's Edge, `KeDelayExecutionThread`, 66 ms/s.** The logs of the profiled runs
  ([2026-11-24-idle-backoff](../2026-11-24-idle-backoff/) `route2/*-true`) count 0.67 to 1.3 million zero delays a
  second, with about half of each 10 s of the render thread in back-off slices. Times the 0.2 to 0.26 us of a
  yield here that is 130 to 340 ms/s, 2 to 5 times the profile's figure. Not reconciled: the profile counts only threads
  caught running, and those logs are of an older build.
- Late frames: the runs do not separate pacing from the host's preemption at the 99th percentile.
- Four logical processors with up to 16 threads; no game's other threads compete. Figures on a loaded or small host
  may differ.
- The synthetic poller's arrival times are not a title's.

Related benches, not repeated here: `sys_object_tests --bench-wake` (semaphore hand-overs between threads) and
`sys_event_release_tests --bench` (the calls that release event waits).
