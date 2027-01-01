# 2027-01-01: the two open points of `any360_sys_hires_sleep` (still off by default)

Everything here is under the option. Off, and on Linux, the code paths are the ones of before.

## 1. An alertable delay sleeps until its deadline

Before, with the option on, an alertable delay slept in slices of at most 1 ms and looked for APCs between them. Now a
bounded one registers as a wait on no object (`ObjectManager::DelayAlertable`) and sleeps once, on the thread's wake
event and timer, until its deadline. What ends it sooner:

- `QueueApcTo` already alerted the thread's wait; the delay is now one.
- `KeInsertQueueApc` did not alert: a KAPC was seen by a wait at its next look, by a delay at its next slice. With the
  option on it now alerts the thread, after releasing the APC lock (the order elsewhere is dispatcher, then APCs).
- A guest timer with an APC: `SetTimer` already alerted the thread, and the sleep is capped at the earliest guest timer's
  due time, as a wait's is.

A delay without end, a thread with no guest KTHREAD and a host without the high-resolution timer keep the slices.

### Results (medians of three runs, `medians.md`)

| APC queued during a delay of 2 / 5 / 16 ms | on before | on after | off | original |
|---|--:|--:|--:|--:|
| latency median, us | 474 / 751 / 833 | 5.3 / 5.1 / 5.0 | 511 / 512 / 513 | 9.2 / 9.3 / 10.0 |
| latency p99, us | 1455 / 1764 / 2337 | 17 / 32 / 22 | 1421 / 1739 / 1957 | 29 / 35 / 33 |
| processor us a delay | 4.6 / 8.6 / 24.5 | 3.0 / 3.5 / 2.9 | 2.7 / 5.4 / 12.8 | 4.0 / 4.8 / 4.2 |

A delay that ends by itself, with 0 to 1 ms of spinning before each one (`jitter`, three runs of each executable):

| 1 thread | on before | on after | off | original |
|---|--:|--:|--:|--:|
| 1 ms: median ms / processor us | 1.17 / 6.6 | 1.24 / 6.6 | 1.51 / 3.1 | 1.18 / 4.3 |
| 2 ms | 2.07 / 7.7 | 2.26 / 6.7 | 3.49 / 5.7 | 2.25 / 6.0 |
| 5 ms | 5.14 / 18.3 | 5.24 / 8.4 | 5.56 / 8.7 | 5.25 / 7.0 |
| 16 ms | 16.25 / 51.6 | 16.28 / 7.4 | 17.30 / 24.2 | 16.27 / 6.0 |

- No Any360 sleep ended early, in any run. No allocation a call.
- From 4 and 16 threads the medians before and after are within 0.04 ms, and processor time is lower after from 2 ms on.
- **From 1 thread, a 1, 2 or 5 ms alertable delay ends 0.07 to 0.2 ms later than with the slices**, where the original's
  ends. Why the last short slice landed sooner was not looked at.
- The `alert` runs, whose delays start as soon as the previous one ends, show it larger: 2.02 to 2.51 ms at 2 ms and
  5.05 to 5.46 ms at 5 ms from 1 and 4 threads (`medians.md`). The spinning removes most of that: it came from delays
  starting on the tick the previous one ended on.
- 1 ms delays in `alert`: same median; processor time from 16 threads 2.6 to 4.1 us a delay (`jitter`: 1.9 to 2.4).
  Every alertable delay now takes the dispatcher lock, once when it starts and again when it wakes; what that costs a
  title with many of them was not measured.

### Bench

`sys_wait_bench alert,apc,pair1 f00` and `sys_wait_bench jitter f00`, four logical processors under the machine lock (lot G), other sessions' jobs on
other cores, RelWithDebInfo. The executable before and the one after were run in turn, three times each
(`sys_wait_bench_before*.txt`, `sys_wait_bench_after*.txt`). `apc` picks the instant of the APC by spinning: a first
version slept on a timer, which fires with the sleeper's own tick, so its medians meant nothing and were dropped.
In `apc`, Any360 is given the APC by a direct call (`QueueApcTo`), the original through its `NtQueueApcThread` export:
the two latencies are not a comparison of the same path. The after executable of `alert` and `apc` was built before
`DelayAlertable` took its `HeaderScope` (guest watches are told after the lock, as for a wait); `jitter` has it.

## 2. The later wake of a timed wait with one pair of threads: the host's, not changed

The gap (10.3 to 12.2 us against 7.4 in the three runs of
[2027-01-01-sys-sleep-hires](../2027-01-01-sys-sleep-hires/)) comes and goes. Of three more runs of the same section,
two had none (7.0 to 7.7 us on, 7.0 to 7.3 off) and one had it (9.8 to 14.8 on, 7.2 to 8.6 off):
`sys_wait_bench_wake*.txt`.

`pair1` runs that one pair off and on in turn, beside host primitives alone, with no Any360 code. In 7 turns of 80 the
wait with the option on passes 9 us. The event beside the armed timer, alone, is slow too in 6 of them, and the event
alone in both turns that measured it; the condition variable stays at 5.5 to 6.8 us (`medians.md`; the table is the four
`pair1` runs, 30 turns and 2):

| median us | other turns | slow turns |
|---|--:|--:|
| condition variable alone | 5.5 | 6.3 |
| event alone | 5.2 | 10.4 |
| event or armed timer (`WaitForMultipleObjects`) | 5.3 | 11.4 |
| `NtWaitForSingleObjectEx`, off | 7.0 | 8.0 |
| `NtWaitForSingleObjectEx`, on | 7.0 | 13.8 |

So `WaitForMultipleObjects` and arming the timer are not the cause: at times Windows wakes a thread blocked on a kernel
event about 5 us later than one blocked on a condition variable. Why was not established (`prim` with a spinning thread
beside one pair was run once and that run had no slow turn without it either, so it says nothing). The original's one-pair
rows, on kernel events, move the same way (10.3 to 13.4 us in the earlier archive, 6.8 to 9.7 in these runs). No change: a sleep that a high-resolution timer can end needs a kernel
object, and waiting on the condition variable first and on the event near the deadline would depend on how late a
condition variable's time-out is. With the option on, the wait is then as late as the original's, whose waits are on
kernel events too.

## Tests

`sys_hires_sleep_tests`, each with the option off and on, now also checks: an APC queued around the start of a delay is
not lost (200 rounds); a user-mode KAPC ends an alertable delay and an alert with nothing pending does not; a guest
timer's APC ends a delay, the timer set before it or during it; with the option on, a KAPC also ends an alertable object
wait; no allocation for a 3 ms alertable delay. All but the
KAPC on an object wait pass on the code of before too. With `SignalWakeEvent` doing nothing it fails, and with `KeInsertQueueApc`'s alert removed it
fails.

Passed: `sys_hires_sleep_tests`, `sys_blocked_wait_tests`, `sys_quick_wait_tests`, `sys_object_tests`,
`sys_event_release_tests`, `sys_dispatcher_watch_tests`, `sys_section_tests`, `sys_adapter_tests`,
`sys_timer_resolution_tests`, `sys_io_tests`, `sys_async_io_tests`. The whole suite was not run, nothing was built or run on Linux, and no
game was launched. How the console orders an APC against a delay's end is unknown; nothing here models it.
