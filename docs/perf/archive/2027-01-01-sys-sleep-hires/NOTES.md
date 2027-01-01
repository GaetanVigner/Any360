# 2027-01-01: delays and timed waits on the high-resolution timer, as an option that is off

`any360_sys_hires_sleep` (off by default; `SetHiresSleep`). On, and on Windows only:

- `Scheduler::Delay`: a bounded non-alertable delay sleeps on the thread's high-resolution waitable timer until its
  deadline; an alertable one keeps its slices of at most 1 ms (APCs are looked for between them), each slept on the
  timer. A delay without end is unchanged.
- An object wait with a time-out sleeps on the thread's wake event and its timer, whichever comes first, instead of
  the condition variable. Every wake of a wait (signal, release, APC) sets the event when the waiter sleeps this way.
  The dispatcher's lock is held from the look at the objects until the event is reset, and every wake is sent under it,
  so no signal is lost. A wait with no time-out, a wait on a critical section and `NtRemoveIoCompletion`'s time-out are
  unchanged.
- One timer a thread, the one `PreciseSleep` (the Sleep(0) pacer's) already kept, and one event; both made at the
  thread's first use and closed with it. No host allocation a call.

The timer is armed again while the steady clock has not reached the deadline, so neither path returns early.

Off, the code paths are the ones of before, apart from a test of the option.

## Why not `WaitForSingleObject` with a time-out, or on Linux

A Windows wait time-out can end before its time. On Linux the option does nothing: `sleep_for` and the condition
variable's time-out already end a 1 ms sleep at 1.05 to 1.07 ms (median). Measured with `linux_sleep.cpp` in WSL2
(kernel 6.6.87.2-microsoft-standard-WSL2, timer slack 50 us, g++ -O2), not on a Steam Deck: `linux_sleep_run1.txt`,
one run, no early end. The Deck itself was not measured.

How the console rounds a delay or a time-out is unknown. Nothing here models it.

## Bench

`sys_wait_bench sleep f00` (new section): `KeDelayExecutionThread`, alertable and not, and an
`NtWaitForSingleObjectEx` that times out, of 1, 2, 5 and 16 ms, from 1, 4 and 16 guest threads at once, 400 sleeps a
thread, through the PowerPC ABI: the reference runtime's `__imp__` ("original") and Any360 with the option off and on.
Timer resolution 1 ms requested (as the host does), four logical processors (mask 0xF00) under the machine lock, lot G;
other sessions' jobs ran on other cores. RelWithDebInfo. Runs: `sys_wait_bench_run*.txt`; the tables of the
medians of the three runs are in `medians.md` (early ends are summed over the runs). The runs were made on the branch
before its rebase onto c1e809bae, which changes nothing in `layer/sys` or `settings.cpp`. "Processor" is `QueryThreadCycleTime` over the
cycles a nanosecond of a spin. An end is early when the call, clock reads included, took less than asked.

## Results

- No Any360 row, off or on, ended early. The original's waits did, in every cell (its shortest 5 ms wait: 4.2 ms).
- Median: on, a 1 ms delay or wait ends at 1.5 ms instead of 2.0; a 2 ms one at 2.0 to 2.5 instead of 3.0 (4.0 for an
  alertable delay); a 5 ms one at 5.1 to 5.5 instead of 6.0; a 16 ms one at 16.1 to 16.5 instead of 16.5 to 17.5.
- p99 is not clearly better: 1.6 to 4.9 ms for the 1 and 2 ms rows on, 2.5 to 7.3 ms off, and some cells are worse on.
- Processor time: a non-alertable delay and a timed wait cost about the same on as off (within 2 us a call), a wait
  often less on. **An alertable delay of 2 ms or more costs 1.5 to 4 times as much on** (16 ms, one thread: 54 us
  against 14 us). Its slices of 1 ms now end after about 1.5 ms instead of 2, so there are more of them, and each arms
  the timer; how much each of the two adds was not measured. Longer slices with the option on would trade APC latency
  for it; not done.
- Timers: one a sleeping thread with the option on (1, 4, 16), none with it off. No allocation a call either way.

## A timed wait released by its signal

`sys_wait_bench wake f00`, which now also runs with the option on (its waits have a 100 ms time-out), 800 releases a
pair, three runs (`sys_wait_bench_wake*.txt`, medians in `wake_medians.md`):

- No wait expired; Any360 allocates nothing a wait or a signal, on or off.
- Processor a wait is lower on, 3.2 to 5.0 us against 5.0 to 6.1.
- **With one pair of threads the latency median is worse on: 10.3 to 12.2 us against 7.4 to 7.5** (the original's: 10.3
  to 13.4). With 2 to 8 pairs it is within 0.6 us. p99 is not clearly different. Why one pair differs was not looked at.

## Tests

`sys_hires_sleep_tests` (new, registered), each check with the option off and on: delays (alertable or not) and waits
(one object, any of two) of 0.1 to 16 ms never return early; a signal ends a wait before its time-out and the delay
that follows is not cut short by the timer left armed; 600 signals sent around a 1.5 ms time-out each end the wait or
stay in the event; an APC ends an alertable delay and an alertable wait; no host allocation after a thread's first use;
one timer a thread on, none off. The wait looks are set 2 s apart there and a signalled or alerted wait must end in
under 1 s, so a lost wake is seen: with `SignalWakeEvent` doing nothing, the test fails (40 checks).

Passed on this branch with it: `sys_blocked_wait_tests`, `sys_quick_wait_tests`, `sys_object_tests`,
`sys_event_release_tests`, `sys_dispatcher_watch_tests`, `sys_section_tests`, `sys_adapter_tests`,
`sys_timer_resolution_tests`, `sys_io_tests`. The whole suite was not run here. No game was launched.

## For later

With the option on, timed waits sleep on a kernel event, one of the two wake changes listed for phase 2 in
`docs/PARKED.md`; it was not A/B tested in a game.
