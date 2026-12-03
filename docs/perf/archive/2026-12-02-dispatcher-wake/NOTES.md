# 2026-12-02: dispatcher waits on a word per thread, wakes sent after the lock, host priority boost off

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

## The slower 10% low, found: the host's priority boost (boost-1..4/)

**Where the time goes.** On city small the threads' average times a frame improved with the wake change:
- renderer thread: 3.21 -> 2.99 ms;
- title render: 3.39 -> 3.27 ms.

So the slower decile came from the order threads run in, not from the work itself. A woken thread that no longer
finds the dispatcher lock held now really takes the processor at once. Windows raises the priority of a thread woken
from a wait, so on two cores the woken thread preempts the one that woke it, and the render, command processor and
worker threads ping-pong. The 360 has no such ping-pong: its titles pin their threads to six hardware threads.

**Experiment builds** (city small, 5 v 5, boost-1-experiments/), with two flags since removed:

| variant | FPS | 10% low | 1% low |
|---|---:|---:|---:|
| main | 281.8 | 228.0 | 195.4 |
| wake change | 293.4 | 224.8 | 194.6 |
| wake change, wakes sent under the lock | 281.1 | 228.4 | 195.3 |
| wake change, priority boost off | 391.6 | 279.1 | 224.9 |

The wake change sent under the lock is exactly main. The host's priority boost decides the rest.

**Crossed** (boost-2-crossed/, 5 v 5): with the boost off, wakes sent under the lock and wakes sent after it give the
same results on every scene and profile (z within 1.2). The boost alone does the gain.

**Change.** `any360::sys::SetHostPriorityBoost(bool)` (`host_scheduling.h`): SetProcessPriorityBoost on Windows, for
every thread of the process including those made later; nothing to do on Linux, whose scheduler has no such boost.
- The bench turns the boost off at start; `--any360_priority_boost` keeps it.
- The ReXGlue host turns it off when the system binding starts; the cvar `any360_priority_boost` (default false)
  keeps it.
- Test: HostSchedulingTests (off, on, a thread made later sees the setting, off again).

**Final A/B** (main 36e8c6d against this branch; boost-3-final/, boost-4-rest/):

| scene, profile | runs | FPS | 10% low | 1% low |
|---|---|---|---|---|
| city, 0x3 + Radeon | 5 v 5 | 272.8 -> 396.2 (z 2.61) | 232.6 -> 237.7 (z 0.94) | 193.7 -> 217.5 (z 2.61) |
| city, 0xFF + NVIDIA | 10 v 10 | 810.5 -> 811.4 | 658.0 -> 666.8 (z 0.38) | 572.4 -> 572.2 (z 0.53) |
| jobs, 0x3 + Radeon | 5 v 5 | 287.3 -> 386.6 (z 2.61) | 229.0 -> 270.6 (z 1.15) | 200.0 -> 211.4 (z 1.15) |
| jobs, 0xFF + NVIDIA | 5 v 5 | 773.3 -> 789.4 (z 1.98) | 633.4 -> 690.7 (z 2.61) | 565.7 -> 585.0 (z 1.98) |
| stream, 0x3 + Radeon | 5 v 5 | 271.1 -> 376.3 (z 2.61) | 222.4 -> 285.8 (z 2.61) | 189.4 -> 208.2 (z 2.40) |

Every low is at least at its old level, and most rise. On two cores the frame rate rises by 35-45%. On lane A city is
unchanged, and jobs rises in FPS, 10% low and 1% low.

The suite is green on this tree. The ReXGlue host's settings file is built by the suite (out/sys/host/rexglue).
