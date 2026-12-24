# An event's signal releases its waits itself (KePulseEvent, KeSetEvent)

State: built at 4f710bca, its four test programs pass (`event_release_tests_branch.txt`); the whole suite and a game are
still to run.

## The fault

- `ObjectManager::PulseEvent` stored 0 in the event and woke nobody: no wait could ever see a pulse.
- `ObjectManager::SetEvent` stored 1 and woke the waits, which reread the state once their threads ran. A signal undone
  before that was lost: a set then a reset of a notification event (Black Ops 82544878, NtSetEvent then NtClearEvent)
  could release nobody, and two sets of a synchronization event with two threads waiting could release one.

Black Ops pulses an event at five sites (82544928, 82544A38, 82544AC0, 82544D40, 82545A00) for the threads of its job
queue, whose one wait (825444B8) has a 1 ms time-out. Read, not measured: a sleeping worker came back only at its
time-out.

## The kernel's rule

- [PulseEvent](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-pulseevent): every thread waiting
  on a manual-reset event that can be released at once is, one thread for an auto-reset event, then the state is
  nonsignaled; with nobody to release it is only a reset. A wait for all objects is not ended unless the others are
  signaled at the same time. A thread taken out of its wait by a kernel APC at that moment is missed.
- [KeSetEvent](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kesetevent): as many waits as
  possible are satisfied for a notification event; one for a synchronization event, which is then cleared. The previous
  state is returned.

These pages describe Windows; that the console's kernel does the same is inferred from its NT origin. The page of
`KePulseEvent` itself was not reachable. Two rules here are inferred and not in those pages: the oldest wait is the one
a synchronization event releases (NT keeps its waits in a list), and a suspended thread is out of its wait (NT suspends
with a kernel APC, which the first page says takes a thread out of its wait).

## What changed

The signalling thread decides, under the dispatcher lock. A sleeping wait's `Waiter` holds its objects, type, thread and
alertability, set when it is registered; `SignalEvent` ends the waits the event satisfies (`released`: the index to
return), takes their other objects, and wakes their threads, which return that index before looking at any state.

- `SetEvent` and `PulseEvent` share it; both leave a synchronization event at 0 when a wait took it.
- First the waits that the states already satisfy (a semaphore released a moment ago, the thread not run yet) end on
  those: they do not use up the event.
- A thread that is suspended, or alertable with a user APC pending, is not released by a signal. A set wakes it to look
  at the state, as before; a pulse leaves it nothing to find.
- A released wait returns success even if its time-out passes or an APC arrives before its thread runs.
- The wait loops call `Poll` before they look at `released`. Nothing `Poll` does today can release a wait (it stores
  states, calls `Wake` and `QueueApcTo`, which calls `AlertThread`; its `HeaderScope` is inside the wait's, so the host's
  write hook does not run there), but a timer that did would be seen at once, before the time-out. The `Poll` of the
  first attempt runs before the wait is registered: no signal can name it, and the attempt reads the states after it. The
  lock is held from there to the registration.
- Nothing is allocated. With no wait on the event `SetEvent` does the same table lookup as before; a sleeping wait
  writes seven more fields when it registers; a wait taken at once is unchanged.

A set now hands a synchronization event to the oldest waiting thread; before, a running thread could take it first. That
is the kernel's behaviour, but a title that sets and waits on one event in a loop may switch threads more often: the
round-trip row of the bench and a game's frame times have to be looked at.

## Tests

`sys_event_release_tests`, waits looking every 500 ms so that no look hides a lost signal. No assertion
depends on how soon a thread runs: a wait that must be released has 30 s, the short time-outs accept either end, and the
storm goes on until a wait was released. An event listed twice in one wait has its own scenario. Its control in the suite: a
pulse that only clears must release no wait. The stronger one is the slot script's: the same test built on main without
the change must fail (with `--timeout-ms 1000`, as each lost wake costs a time-out). `--bench` gives time and allocations on both.

`sys_object_tests` and `sys_dispatcher_watch_tests` asserted nothing wrong and are unchanged.

On main without the change the same test ends with 45 failures (`event_release_tests_main_control.txt`; a scenario stops
after three). For 20000 sets in the storm, 7277 waits were released there and 13099 here.

## Measured

`sys_event_release_tests --bench`, ns, the best of 15 passes a row; three runs a side, main first each time, on
processors 0x0F00 (`event_release_bench_<side>_pass<n>.txt`). Means, with the lowest and highest run:

| Row | main (3d2a9bfb) | this branch | mean |
|---|---:|---:|---:|
| SetEvent + ResetEvent, no waiter | 42.2 (39.4-45.5) | 36.0 (32.5-43.0) | -15% |
| PulseEvent, no waiter | 16.0 (11.2-19.1) | 22.4 (19.0-24.7) | +40% |
| wait that times out at once | 43.9 (35.6-55.7) | 47.8 (44.7-52.3) | +9% |
| SetEvent + wait taken at once | 65.7 (62.2-67.5) | 65.8 (63.8-68.8) | 0% |
| SetEvent + ResetEvent, 4 waits it does not satisfy | 90.3 (81.2-102.8) | 107.9 (84.9-120.7) | +19% |
| round trip between two threads | 1683 (1594-1741) | 1783 (1778-1788) | +6% |

Allocations are the same: 2 a round trip (64 bytes, the calling thread's), none in the other rows.

Three runs a side vary by about as much as most of these differences. The round trip's 6% (100 ns) is smaller than
main's own spread (147 ns), but the three runs of the branch are all above the three of main, so it is taken as real. It
is the path titles use most, and is accepted because the old one lost releases.

What it comes from is not established. The four waits cost about 18 ns more a set, some 4 ns each, so the decision alone
does not make 100 ns. The notification is sent under the dispatcher lock on both sides, so that does not explain a
difference either.

Sending it after the unlock was tried already (f4133e2f, [2026-12-02-dispatcher-wake](../2026-12-02-dispatcher-wake/)):
6.4 -> 0.7-0.8 us for a handoff on one processor, but worse lows on two processors in game, and it was reverted;
[2026-12-23-dispatcher-wake-gate](../2026-12-23-dispatcher-wake-gate/) says what would reopen it.

## The neighbours, by reading

A signal state that changes with waits left behind:

1. Timers (`Poll`, `SetTimer`): an expiry stores 1 and wakes; `SetTimer` again stores 0. A thread that has not run in
   between loses the expiry, and a periodic synchronization timer that expires twice releases one wait instead of two.
   Same fault as `SetEvent`'s. The same function would serve: the wait loops look at `released` after `Poll`.
2. `KeInsertQueueApc` queues a user APC without `AlertThread` (`QueueApcTo` calls it): a thread asleep in an alertable
   wait finds it at its next look only.
3. `QueueCompletion` changes no signal state and wakes only `RemoveIoCompletion`: a wait on the port's handle never ends.
4. `Xam::Notify` queues a notification and never signals the listener object: a wait on a listener's handle never ends.
   Whether a title waits on one was not looked up.
5. `SignalAndWait` signals, then starts its wait: a pulse in between is missed, where the kernel does both at once.
6. A mutant held by a thread that ends stays held: nothing marks it abandoned or wakes its waits.

Clean: `ReleaseSemaphore` and `ReleaseMutant` wake, and what they leave is a count or an owner that stays until taken;
thread exit goes through `SignalChanged` and stays signalled; the read-write lock uses the event and the semaphore above.
`KeSetEventBoostPriority` is not exported and no title of the database imports it. `KePulseEvent` and `NtPulseEvent`
have no caller but their exports.
