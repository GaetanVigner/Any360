# 2027-01-01: waits on one object that return at once, without the dispatcher's lock

`KeWaitForSingleObject` and `NtWaitForSingleObjectEx` on an object already signalled, or not signalled with a zero
time-out, no longer take `dispatcher_mutex_` (`ObjectManager::QuickWait`, `layer/sys/src/objects.cpp`). How a wait
sleeps, spins, times out or is woken does not change. No game was launched.

## Results

`sys_wait_bench "fast,threads,timeout,wake"` through the PowerPC ABI on the reference runtime's guest threads, four logical
processors (mask 0xF00) under the machine lock, lot G; other sessions built on other processors. Before, after and the
next step's binary alternate, three runs each; medians. Before is main at `e673d0982` with this step's version of the bench.
-O2, no debug information. All figures here are of builds on that commit, made before `QuickWait`'s test of the object's
alignment was added and before the step moved to 57e797557, where `objects.cpp` and `objects.h` are the same. Raw: `sys_wait_bench_before_run*.txt`, `sys_wait_bench_run*.txt`,
`medians_before.txt`, `medians_after.txt` (with the range of the three runs).

| call | original ns | before ns | after ns | against the original |
|---|--:|--:|--:|--:|
| NtWaitForSingleObjectEx, signalled | 251 | 56.8 | 10.5 | 24x |
| the same with the title's wait and stack logs set | - | 90.6 | 10.9 | 23x |
| NtWaitForSingleObjectEx, unsignalled, zero time-out | 426 | 58.2 | 11.4 | 37x |
| NtWaitForSingleObjectEx, semaphore | 253 | 65.3 | 12.1 | 21x |
| KeWaitForSingleObject, signalled | 261 | 40.4 | 9.4 | 28x |
| NtSetEvent + NtWaitForSingleObjectEx, auto-reset | 490 | 75.5 | 28.4 | 17x |
| NtSetEvent, already set | 238 | 16.9 | 16.8 | 14x |
| NtCreateEvent + NtClose | 3262 | 69.9 | 76.5 | 43x |

0 bytes, 0 allocations a call in every row, before and after. Processor time a call with several threads calling at once
(two threads a core from three threads on):

| NtWaitForSingleObjectEx, signalled | original ns | before ns | after ns |
|---|--:|--:|--:|
| 1 thread | 256 | 59.1 | 10.6 |
| 2 threads, an event each | 281 | 138 | 12.3 |
| 4 threads, an event each | 422 | 416 | 21.7 |
| 4 threads, one event | 529 | 449 | 21.8 |

At 800,000 calls a second from one thread, a profile's estimate and not a count, that is 45 ms/s before and 8 ms/s
after.

`NtCreateEvent` + `NtClose` costs 7 ns more: freeing a block looks at the slots of the threads that waited without the
lock (below). `KeWaitForMultipleObjects` was not changed here; its rows have two levels about 95 ns apart from one run of
the process to the next, on the original's side too, so the medians of the two binaries do not compare.

`sys_kernel_bench 9 Wait` and `9 Event`, the same binaries' order, three runs each, medians (`sys_kernel_bench_run*.txt`,
before in `before/`), ns through the ABI:

| call | original | before | after |
|---|--:|--:|--:|
| KeWaitForSingleObject | 257 | 38.1 | 9.2 |
| NtWaitForSingleObjectEx | 252 | 60.4 | 11.2 |
| KeSetEvent / NtSetEvent | 208 / 200 | 15.0 / 16.8 | 15.7 / 17.0 |
| NtClearEvent / NtPulseEvent | 231 / 237 | 13.5 / 16.2 | 13.7 / 16.8 |
| KeResetEvent | 237 | 12.9 | 25.0 |

`KeResetEvent` has two levels: the same binary gave 13.0 to 13.2 in three runs an hour earlier, and the next step's, with
the same function, 12.6. What sets the level was not found. The index shows the event calls slower than
2026-12-11-fx-kernel-rtl did; the binary before this step already is.

## Lower bound

| | ns |
|---|--:|
| a call through the adapter that does nothing | 2.1 to 3.6 |
| the same, the handle's object, one atomic exchange on its state | 3.5 to 4.2 |
| NtWaitForSingleObjectEx, signalled | 10.5 |

The bench times the floor in the same process (rows "floor"). The remaining 6 to 7 ns: the slot's exchange (a full
barrier, 1.7 ns, which cannot go: the lock gave the caller that barrier, and it orders the slot's store before the
second read of the handle), the exits for a due timer, a wait on all under way and pending APCs, and the counters. The
split was not measured. 40% of the bound; 100x the original (2.5 ns) is below the bound, so it is out of reach.

## What took the time

Read in the code: the handles' lock twice (the object's reference and its release, by handle only: 16 ns between the Nt
and Ke rows before), the dispatcher's lock, the clock read by `Poll` with no timer armed. With the logs set, two more
clock reads (`ReportStacks`, `ReportWaits`): 34 ns between the two rows before.

## The races, one by one

- **Two takers, one signal.** A signal is taken by compare-and-swap on the big-endian word: 1 to 0 for a synchronization
  event or timer, n to n - 1 for a semaphore. Set, reset, pulse, release, the timers' expiry and arming and
  `TrySatisfy` change the word in one read-modify-write; the previous value they return is the one they replaced. The
  title's own inline stores are as they were: a plain store can still cover another thread's change, as on the lock.
- **Wait on all.** Under the lock, it takes the objects a thread may race for one after the other, gives back what it took
  if one is missing, then takes the others. A counter is odd meanwhile, and a state read as 0 then sends the caller to
  the lock instead of answering a time-out. An object listed twice is taken once if it has one signal, as before.
- **A blocked waiter.** Each wait is counted under a hash of its objects while it is listed. A taker that finds a count
  other than 0 goes to the lock. Two objects that share a count only cost the lock. The state is read again by the
  compare-and-swap, not the count: a wait listed in between has found the object unsignalled, and a signal sent
  after that is handed to it under the lock.
- **A handle closed during the call.** The thread names the object in its slot (a sequentially consistent exchange), then
  reads the handle again; a freed block still named is kept out of the heap until the next free or allocation finds
  it unnamed. The path under the lock now references the object under the handles' lock: before, the object could be
  freed between the handle's lookup and its reference.
- **Timers.** The earliest due time is kept beside the list. One that is due sends the wait to the lock, where `Poll` makes
  it fire and queues its APC. A due time that something writes straight into an armed timer's header is seen by `Poll`
  as before, by a wait at once only when it goes through the lock.
- **APCs.** `AlertableWait` did not change: pending APCs are delivered before the wait.
- **Watched pages.** A take goes through `Guest::unwatched` and tells the host once the slot is clear.
- **Reports and counters.** One wait in 64 of each thread takes the old path, whose reports can thus come 63 waits late. The
  waits taken at once are counted in the slots and summed.

## What stays on the lock

| | why |
|---|---|
| mutants | the state and the owner are two words |
| an object not on a 4-byte boundary | a word the atomic operations are not defined on; its writers under the lock use them all the same |
| waits on several objects | the lowest signalled index, or none, is an answer about all of them at one moment |
| critical sections, blocked waits | they sleep, or own two words |
| a due timer | it fires, wakes and queues an APC |
| an event, semaphore or synchronization timer with a blocked wait (or one sharing its count) | the order of the waits |
| one wait in 64 a thread; threads past 256 slots | the reports; no slot |

`NtQuerySemaphore` reads the state without the lock and can see a count a wait on all is about to give back.

`NtYieldExecution` was not changed: 0.21 us unpaced against the original's 0.20
([2026-12-31-sys-waits](../2026-12-31-sys-waits/)), so nothing beside the yield is worth removing; the pacer adds 0.06 us of clock reads that
decide when to sleep.

## Tests

`sys_quick_wait_tests` (new, registered): results of every type, one winner a signal with real threads (takers, setters,
resetters, pulses, blocked waits, waits on all; signals given = taken + cleared + left), a waiter's signal never taken by
a running thread, a handle closed and its block asked for again between the look and the take (forced with a page made
read-only) and at any time, a wait on all that loses its second object after the first, timers and their APC, 300
threads, the counters and their log, 0 allocations. `sys_dispatcher_watch_tests` has a case of 70 waits, so by both paths.

Run again under the machine lock, 12 times on four logical processors and 12 on two: no failure (builds as above).

With the take made a load then a store, `sys_quick_wait_tests` fails 24 checks. The first form of `Poll` failed
`sys_object_tests` (a due time written into the header): it now looks at the headers whenever a timer is armed.
Passed: `sys_object_tests`, `sys_dispatcher_watch_tests`, `sys_event_release_tests`, `sys_section_tests`,
`sys_adapter_tests`. No game was run.
