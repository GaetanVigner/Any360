# 2027-01-01: a wait that sleeps allocates nothing; why its wake is slower than the original's

Stacked on [2027-01-01-sys-wait-fastpath](../2027-01-01-sys-wait-fastpath/). The place of a wait on its objects' lists and
on the list of sleeping waits is kept by the wait itself, on its stack, for up to 64 objects (the kernel's limit); so are
the arrays of handles and objects of a wait on several. The two maps (`waiters_`, `thread_waits_`) are gone. The lists
stay in order of arrival. How a wait sleeps and is woken does not change. No game was launched.

## Results

Same bench, machine, runs, base commit and binaries' alternation as the previous step (its NOTES); before is main plus the
bench, so both steps are in "after". Raw: `sys_wait_bench_before_run*.txt`, `sys_wait_bench_run*.txt`, `medians_before.txt`,
`medians_after.txt`.

| | original | before | after |
|---|--:|--:|--:|
| allocations a wait that sleeps, 1 object | not counted | 2 | 0 |
| the same, 4 objects | not counted | 6 | 0 |
| KeWaitForMultipleObjects, 4, signalled | 635 ns | 69.5 ns, 1 allocation (16 B) | 24.5 ns, 0 |
| KeWaitForMultipleObjects, 4, unsignalled, zero time-out | 851 ns | 75.9 ns, 1 allocation (16 B) | 30.0 ns, 0 |

The original's allocations are inside its DLL. The two KeWaitForMultipleObjects rows have a second level about 95 ns higher in
some runs, before and for the original too; the three runs after are all at the lower one.

A sleeping waiter released by another thread's NtSetEvent, 800 releases a pair (medians of three runs, us):

| wait, pairs of threads | median: original / before / after | p99: original / before / after | processor a wait: original / before / after |
|---|--:|--:|--:|
| 1 object, 1 pair | 7.0 / 8.2 / 7.7 | 23.5 / 37.5 / 31.0 | 2.1 / 6.2 / 5.6 |
| 1 object, 2 pairs | 6.7 / 7.5 / 7.3 | 18.5 / 26.1 / 26.9 | 2.0 / 5.9 / 5.4 |
| 1 object, 4 pairs | 6.2 / 7.6 / 7.1 | 14.6 / 26.8 / 27.7 | 1.9 / 6.0 / 5.5 |
| 1 object, 8 pairs | 5.8 / 8.6 / 7.3 | 14.9 / 29.3 / 25.6 | 2.1 / 6.9 / 6.2 |
| 4 objects, 1 pair | 7.8 / 7.8 / 7.6 | 26.3 / 30.7 / 26.4 | 4.1 / 6.2 / 5.3 |
| 4 objects, 2 pairs | 7.3 / 7.9 / 7.4 | 19.1 / 25.0 / 23.7 | 3.8 / 6.3 / 5.4 |
| 4 objects, 4 pairs | 6.8 / 8.0 / 7.0 | 15.9 / 32.1 / 28.2 | 3.6 / 6.6 / 5.4 |
| 4 objects, 8 pairs | 6.2 / 8.8 / 7.4 | 15.8 / 34.5 / 28.6 | 3.7 / 7.6 / 5.8 |

The original's column is of the runs before. The ranges of the three runs overlap for most latencies: the processor time
is the figure that moved (0.5 to 1.8 us a wait), the median by up to 1.4 us, p99 not clearly. A wait still is not at 1x:
median 0.97 to 1.26 times the original's, p99 1.0 to 1.9 times, processor 1.3 to 3 times.

`sys_kernel_bench_run*.txt` (`9 Wait`, `9 Event`): the single waits and the event calls (KeResetEvent aside) are where the previous step left them or
up to 1.5 ns lower. `NtCreateEvent` + `NtClose`: 69.9 ns before both steps, 81.5 after.

## Why the wake is slower

`wake_exp.cpp` (kept here, not built by the project) is the same exchange between pairs of threads with nothing of
Any360: only the way the thread sleeps and the moment the wake is sent change. `wake_exp_run*.txt`, `wake_exp_medians.txt`.

| | median, 8 pairs | p99, 2 / 4 / 8 pairs | processor a wait, 8 pairs |
|---|--:|--:|--:|
| condition_variable_any over a recursive_mutex, woken under the lock (Any360's way) | 6.0 | 26.4 / 21.4 / 26.2 | 5.2 |
| the same, woken after the lock | 5.2 | 17.2 / 17.3 / 12.2 | 4.6 |
| condition_variable over a mutex, woken under the lock | 5.3 | 20.6 / 15.8 / 15.3 | 4.5 |
| one word (WaitOnAddress), woken under the lock | 6.0 | 20.9 / 23.5 / 23.5 | 5.0 |
| kernel event, set under the lock, lock taken on waking | 5.7 | 25.6 / 23.0 / 22.3 | 2.3 |
| the same, set after the lock | 5.0 | 16.9 / 14.3 / 13.4 | 1.9 |
| kernel event alone, no lock on waking | 4.8 | 15.8 / 14.3 / 12.4 | 1.7 |

- **p99 and part of the median: the wake is sent while the signaller holds the lock.** The woken thread starts on another
  processor, finds the lock held and sleeps a second time. Whatever it sleeps on, sending the wake after the lock takes
  4 to 14 us off p99 from two pairs on and brings it to the kernel event's; the median loses 0.8 us at 8 pairs. With one
  pair, p99 does not separate the variants.
- **Processor time: the way the thread sleeps.** Condition variables and WaitOnAddress cost about 3 us a wait more than a
  kernel event, with the wake under the lock or after it. A sleep
  nobody ends shows the same gap (`sleep_exp.cpp`, `sleep_exp_run*.txt`, medians of 600 time-outs of 5 ms: 4.2 to 4.6 us
  for a kernel event, 7.1 to 8.0 for the others), so it is the price of going to sleep and coming back through them, not
  of the wake. Where inside Windows' library it goes was not looked at.
- **condition_variable_any and the recursive mutex** cost no more than one word woken under the lock, within the runs'
  range. A plain condition_variable over a mutex does better on p99 from two pairs on; why was not looked at.
- **Any360's own work** (registration, `Poll`, the deadlines, the adapter) is what is left: 5.5 to 6.2 us
  against the 4.6 to 5.2 of the bare exchange. `Poll` after waking reads no clock now unless a timer is armed.
- There is no intermediate thread, and every wait of the runs was released by its signal at the first wake
  ("slept", "released by the signal" in the raw rows).

## What was not done, and why

- **Wake after the lock.** Written and measured on 2026-12-02, reverted: the 10% and 1% lows are worse in game on two
  processors ([2026-12-23-dispatcher-wake-gate](../2026-12-23-dispatcher-wake-gate/)). It takes an in-game A/B to
  reopen it. A condition_variable over a plain mutex moves p99 the same way and would change who runs first as well,
  so it was left out too.
- **A kernel event in place of the condition variable**, set under the lock: 2.3 us of processor a wait instead of 5.2 in the
  bare exchange, with the same wake under the lock. It changes the mechanism a wait sleeps with, which this step may
  not; it would need its own in-game A/B.

## Tests

`sys_blocked_wait_tests` (new, registered): 0 allocations for waits on 1, 4 and 64 objects, on all and on any, by address and by
handle, timed out and released; eight waits on one event released in order of arrival among waits on 500 others (more
objects than lists). The tests of the previous step pass on this one: `sys_quick_wait_tests`, `sys_object_tests`,
`sys_dispatcher_watch_tests`, `sys_event_release_tests`, `sys_section_tests`, `sys_adapter_tests`. Run again
under the machine lock, on four logical processors then on two: `sys_quick_wait_tests` 12 times each,
`sys_blocked_wait_tests` 30 times each, no failure.
A wait on more than 64 objects still allocates its places. No game was run.
