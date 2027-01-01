# 2027-01-01: a wait on an XAM listener's handle

`XamNotifyCreateListener` returns a handle a title may wait on. `Xam::Notify` only queued the notification and never
signalled the object, so such a wait never ended. No game was launched.

## The object

The console's rule for it was not found in any public documentation. What is written is inferred from the title loops
read on 2026-12-24 (not read again here):

| Site | Loop |
|---|---|
| The Simpsons Game 827AEFB0 | area 0; waits without a time-out, reads one notification, again |
| The Simpsons Game 827ADD50, 8286DAD8 | area 0; waits without a time-out until it reads that the system UI closed |
| Burnout Paradise 82376230 | area 1; waits 30 s, enumerates content, again; never reads the listener |

- A manual-reset event cleared by an emptying read would spin Burnout Paradise's loop after the first notification.
- A synchronization event only a notification sets would lose the "closed" queued behind "open" in 827AEFB0.
- So: a synchronization event; each notification of its areas signals it; a read that takes one signals it again while
  others are queued and clears it with the last; a read whose filter finds nothing changes nothing.

A listener closed while waited on hears nothing more, so the wait ends at its time-out, or never without one.

## The system UI's close

`OpenSystemUi` posts "open" and leaves "closed" for 100 ms later, which only a call that made or read a listener
delivered. `ObjectManager::CallAt` gives that moment to the waits:

- a wait going to sleep sleeps no later than it;
- the waits already asleep on a listener are woken once to take it into account (other waits are not);
- its system time, rounded up, is one of the due times in `next_due_`, with the timers: a wait taken without the lock
  goes to the lock once it is due, by the same test as for a timer;
- `Poll` makes the call once the steady clock has passed it.

## What changes for a title with no option set

- Waits on a listener's handle are now released.
- `XamShowMessageBoxUI` / `Ex` now post the system UI's open and close, as the device selector does. A title that only
  reads notifications sees two more.
- `Notify`, `XNotifyGetNext` when something is queued, and listener creation and close take the dispatcher's lock; the
  list of listeners had no lock before. `XNotifyGetNext` with nothing queued anywhere takes none.

None of it is behind an option.

## Not done

- Nothing posts Live notifications (area 1), so Burnout Paradise's loop still turns every 30 s.
- A listener made after the sign-in, Live or keyboard screens never hears them close, as before.
- `max_version` is still ignored.
- The timer changes of the old branch are not taken.

## Tests

`sys_listener_tests` (new, registered with CTest), ported from the old branch, with a round-trip bench added. On
`origin/main`'s sources, `--timeout-ms 1000` (no storm: the list had no lock): 40 failed checks, exit 1
(`tests_before.txt`). With the fix: all pass (`tests_after.txt`).

On the merged tree, `ANY360_VERIFY_OBJECT_HINTS=1`: `sys_listener_tests` passes with its added cases (racing posts, four
waiters, a polled UI close, a wait on several objects, and a call beside timers: armed, cancelled, reinitialised; one
still armed after the call; one wait that returns at once; a reset), and `sys_object_tests`, `sys_quick_wait_tests`,
`sys_blocked_wait_tests`, `sys_event_release_tests` pass. On the branch's first base only: `sys_dispatcher_watch_tests`,
`sys_section_tests`, `sys_hires_sleep_tests`, `sys_adapter_tests`. One run each; the whole suite was not run.

## Measured

On the merged tree `0467d8456`; "before" is the same tree with this change's `layer/sys/src` and `include` reverted.
Through the PowerPC ABI, four logical processors (mask 0xF00) under the machine lock, lot G; other sessions built on
other processors. RelWithDebInfo. Before and after alternate. Medians of the runs, ns a call.

### The wait taken without the lock

A first version tested the pending call with a second atomic load in `QuickWait`: signalled waits were 0.2 ns slower
(10.4 to 10.6). With the call in `next_due_`, `QuickWait` is the code of before: its disassembly in the two builds'
`objects.cpp` objects differs only in three displacements of members of `ObjectManager`, which grew by 24 bytes
(relocations equal).

`sys_wait_bench fast`, 9 runs each, alternated (`sys_wait_bench_before_run*.txt`, `sys_wait_bench_run*.txt`), the
machine loaded by other builds. Medians, and the range of the runs:

| call | original | before | after |
|---|--:|--:|--:|
| NtWaitForSingleObjectEx, signalled | 252 | 11.2 (10.3-12.8) | 11.3 (10.4-14.1) |
| the same with the title's wait and stack logs set | - | 11.0 (10.7-13.2) | 11.5 (10.9-14.5) |
| NtWaitForSingleObjectEx, semaphore | 253 | 12.4 (12.1-14.2) | 12.4 (12.1-13.5) |
| NtWaitForSingleObjectEx, unsignalled, zero time-out | 429 | 11.4 (11.1-11.7) | 11.6 (11.0-12.4) |
| KeWaitForSingleObject, signalled | 259 | 9.8 (9.4-10.3) | 9.9 (9.3-12.2) |
| NtSetEvent + NtWaitForSingleObjectEx, auto-reset | 490 | 28.1 (27.7-30.2) | 28.2 (27.9-30.7) |
| NtSetEvent, already set | 237 | 16.1 (15.9-18.1) | 17.0 (15.6-18.9) |
| NtCreateEvent + NtClose | 3248 | 73.4 (72.8-84.8) | 73.1 (72.5-79.3) |

0 bytes, 0 allocations a call in every Any360 row.

### XAM calls

`xam_abi_bench 9`, 3 runs each (`xam_abi_bench_before_run*.txt`, `xam_abi_bench_run*.txt`), taken with the first version
above: `CallAt` now also reads the system time, not measured again. The reference stubs `XNotifyBroadcast` and the
system screens.

| call | original | before | after | bytes, allocations a call |
|---|--:|--:|--:|---|
| XNotifyGetNext, nothing queued | 25.6 | 6.4 | 5.8 | 0, 0 |
| XamNotifyCreateListener + NtClose | 588 | 85.0 | 110 | 8, 1 |
| XNotifyBroadcast + XNotifyGetNext | 93 | 11.5 | 50.2 | 0, 0 |
| XNotifyBroadcast + NtWaitForSingleObjectEx + XNotifyGetNext | 534 | 22.4 | 61.9 | 0, 0 |
| XamShowMessageBoxUIEx | 4.5 | 4.2 | 60.5 | 0, 0 |
| XamShowDeviceSelectorUI | 236 | 22.4 | 62.8 | 0, 0 |
| XamShowSigninUI | 86 | 4.3 | 26.4 | 0, 0 |

The calls that post or make a listener cost more: the dispatcher's lock, and the object's signal. `XamShowMessageBoxUIEx`
did nothing with the listeners before. The reference's `XamShowMessageBoxUIEx` is a stub that does not do this work, so
its 4.5 ns is not a valid comparison: the row stays open, it is not a limit.

`sys_listener_tests --bench wake`, after only, 3 runs (`listener_wake_run*.txt`): a notification posted and read 44 ns,
`XNotifyGetNext` with a filter that finds nothing 15 ns; a round trip between two blocked threads 1.8 us with events,
2.1 us with notifications (one run 5.2 us). Before, a wait on a listener is never woken.

No lower bound or 100x claim is made for any of these calls.
