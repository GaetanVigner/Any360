# 2026-12-23: zero-delay pacing (item 19), dropped: frames seen late

Not on main. The code is on the branch `waits-item-19-dropped` (cvar `any360_sys_zero_delay_pacing`, false there).

## Idea

A thread that calls `KeDelayExecutionThread(0)` or `NtYieldExecution` in a loop burns its core. On main the pacer
sleeps it only when it has learnt an exact cadence, or in slices (the idle back-off) once 16 waits in a row have
followed no cadence at all. Zero-delay pacing replaced the back-off: any run of zero delays past 1 ms and 64 calls
slept in slices of an eighth of the time waited (100-500 us asked, 0.5-1 ms in practice on Windows), stopping short of
the expected end for a thread whose waits are only roughly periodic.

## Why it is dropped

**The figures below are indicative.** They come from a simulation that was never checked against a game or a timed run
(see Limits). The item is off because nothing proves a gain; they say where the risk lies, not how large it is in a
game.

A slice that runs over the end of a wait shows the thread its work late. `simulation.txt` (`simulation.cpp`: the pacer
itself on a simulated clock with Windows' 0.5 ms timer steps, 8 seeds, 11,520 waits a row) gives the share of waits
that end late:

| scenario | main | first form | repaired form |
|---|---:|---:|---:|
| frame limiter, 62 FPS | 0.05% | 0.05% | 0.05% |
| render thread, 16.13 ms +- 0.5 ms | 0.03% | 4.42% | 1.41% |
| render thread, +- 1 ms | 0.01% | **36.63%** | **1.74%** |
| render thread, +- 1.5 ms | 16.73% | 79.46% | 18.74% |
| render thread, +- 2 ms | 57.99% | 93.85% | 57.36% |
| render thread, +- 1 ms, 2% slow frames | 0.15% | 43.24% | 2.92% |
| polling at no cadence | 30.54% | 55.60% | 55.60% |

- **The defect of the first form.** The guard before the expected end held only while the last 8 periods stayed within
  2 ms of their median. Ends within 1 ms of their cadence leave that band every few frames (it held for 67.5% of the
  waits), and the slices then ran over the next end. `sys_object_tests` failed on it (206 of 560 frames late, 10%
  allowed; `sys_object_tests_first_form.txt`, the same in five runs).
- **The repair.** The thread keeps its cadence through 16 ends outside the band, guarded by the widest recent spread.
  It was never tested beyond the simulation.
- **Still worse than main in the simulation.** 1.74% of the frames late by 0.8 ms on average, against 0.01%: more than
  the worst hundredth of the frames, so it would weigh on the 1% low, which must never get worse. No timed bench and no
  game was run.

Slices only after a yield that ran no other thread (`set_slice_only_idle`) were written too, and not simulated: they do
not move a slice away from the end of a wait. On Linux `sched_yield` does not say whether another thread ran, so that
form would never sleep there.

It agrees with two earlier results: a wider prediction took Mirror's Edge's 1% low from 55.9 to 33.8 FPS
([2026-11-24-idle-backoff](../2026-11-24-idle-backoff/)), and the idle back-off itself cost 1% low on two busy cores
on 2026-12-03.

## What would reopen it

A form whose share of late waits is no higher than main's in every row of the simulation. A slice that the arrival of
the work ends early (a wakeable wait) is the only route seen; the work of these threads arrives by a plain memory
write, so something would have to watch it.

## Limits

- What is real in the simulation: the pacer's own code decides every sleep (`simulation.cpp` runs a copy of
  `spin_pacer.h` from the branch, with a switch for the repair), and a sleep takes the 0.5 ms steps measured on Windows.
- What is assumed: when the work arrives (evenly spread around its cadence, the ranges of the table), how long the
  thread works, one longer sleep in a hundred. No recorded arrival times of a title were used, and no measured result
  was reproduced with it.
- `sys_object_tests` gives the same share for the first form (206 of 560, 36.8%), but on the same assumptions: it
  confirms the code, not the figures in a game.
- No other thread and no contention for the cores: it does not show what the freed CPU time would give a game on two
  cores.
