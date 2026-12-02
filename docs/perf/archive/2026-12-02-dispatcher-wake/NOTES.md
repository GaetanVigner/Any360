# 2026-12-02: dispatcher waits on a word per thread, wakes sent after the lock

## What changed (branch sys-wake-latency, not on main)

A sleeping wait (`ObjectManager::WaitRegistration::Sleep`) used to sleep on a `std::condition_variable_any` over the
dispatcher's recursive mutex. The signal (KeSetEvent, KeReleaseSemaphore, KeReleaseMutant, an alert) notified it while
still holding that mutex. A woken thread on the same processor therefore ran, found the mutex held, and slept again
before it could return.

Now:

- **The sleep.** Each thread's `Waiter` sleeps on its own 32-bit word: 0 while asleep, 1 once woken. It releases the
  dispatcher mutex first. The word wait is `any360::sys::WaitWord`, which is WaitOnAddress on Windows and a futex on
  Linux (`layer/sys/src/address_wait.cpp`).
- **The wake.** A signal marks the waiter woken and sets its word under the mutex. `ObjectManager::DeferredWakes`, made
  before the call takes the mutex, sends the wake (WakeByAddressSingle) once the mutex is released. A thread's end
  waits for wakes still being sent to its waiter.
- **What stays the same.** Timers, polling, wait-any, wait-all, auto-reset, pulse, timeouts and APCs keep their code
  path. Only how a thread sleeps and is woken changed. The sys_object_tests dispatcher tests pass unchanged.
- **New tests (AddressWaitTests).**
  - A word already changed returns at once.
  - A 20 ms limit is kept.
  - A wake from another thread ends an unbounded sleep.
  - 2000 event handoffs between two threads never time out: a wake is never lost after the lock is released.

## Handoff latency (`sys_object_tests --bench-wake`, second part; 3 alternating runs a build, the median of the runs' medians and 99th percentiles; wake_table.txt)

The time from the signal to the waiter running again. One waiter, either on the signaller's processor or on another.

| primitive | same core, before | same core, after | other core, before | other core, after |
|---|---:|---:|---:|---:|
| any360 KeSetEvent, 0x3 | 6.4 us (p99 9.2) | 0.8 us (p99 1.6) | 4.7 us | 4.6 us |
| any360 KeReleaseSemaphore, 0x3 | 6.4 us (9.1) | 0.8 us (1.7) | 4.6 us | 4.1 us |
| any360 KeReleaseMutant, 0x3 | 6.4 us (8.5) | 0.8 us (2.0) | 4.2 us | 4.2 us |
| any360 KeSetEvent, 0xFF | 6.4 us (9.2) | 0.7 us (1.4) | 4.6 us | 4.6 us |
| host WaitOnAddress | 0.6 us (1.0) | | 3.8-4.3 us | |
| host SRW + condition variable | 0.7 us (1.2) | | 3.9-4.3 us | |
| host binary_semaphore | 0.6 us (1.1) | | 3.8-4.3 us | |
| host Win32 auto-reset event | 0.6 us (1.0) | | 3.6-4.2 us | |

Four waiters released together, measured to the last one running (median, 99th percentile):

| | 0x3 | 0xFF |
|---|---|---|
| any360 KeReleaseSemaphore(4), before | 11.9 us, 26.2 us | 7.8 us, 20.1 us |
| any360 KeReleaseSemaphore(4), after | 3.2 us, 6.2 us | 6.6 us, 10.1 us |
| host counting_semaphore release(4) | 2.8 us, 5.0-5.8 us | 5.8 us, 8.7-9.1 us |
| host SRW + condition variable, notify_all | 2.8 us, 5.2 us | 5.8-5.9 us, 8.8-9.1 us |

On another processor any360::sys was already at the host's level; the time is the host waking an idle core. On the
signaller's processor it is now 0.7-0.8 us against the host's 0.6-0.7 us, where it was 9-10x slower. With four waiters
it sits within 0.4-0.8 us of the host. The release call itself is unchanged: KeReleaseSemaphore(4) costs 1.9 us on
small and 5.4-6.3 us on lane A.

## Bench A/B (5 v 5, 6000 frames, uncapped; jobs-*/, city-small/, city-small2/)

| scene, profile | FPS before -> after | 10% low | 1% low | rank test |
|---|---|---|---|---|
| jobs, 0x3 + Radeon | 281.7 -> 286.1 | 218.7 -> 213.5 | 190.8 -> 189.9 | none proven (z 0.73-0.94) |
| jobs, 0xFF + NVIDIA | 751.6 -> 781.2 (+3.9%) | 623.6 -> 629.8 | 553.7 -> 565.6 | FPS z -1.98, median z +1.98 |
| city, 0x3 + Radeon (10 v 10) | 292.6 -> 303.3 (+3.7%) | 238.1 -> 230.2 (-3.3%) | 200.1 -> 198.7 | FPS z -3.17, 10% low z +2.12, 1% low z 0.45 |

On city small the frame rate and the median frame are better, and proven. The 10% low is worse by 3.3%, also proven;
the 1% low does not change. The rule is never to trade lows for the average. So the change stays on its branch:
- for the in-game check (Mirror's Edge route2, Black Ops route1, The Simpsons Game, both profiles);
- for a look at what makes the slower decile, a hitch trace on the city scene on small, before it can go to main.

The suite (`layer\sys\test.ps1 -Gpus NVIDIA,Radeon`) is green. Flaky list: gfx_render_tests:1046
(resolve_read_waits == 1) failed once in a suite run and passed when rerun alone. It belongs to another session's
code.
