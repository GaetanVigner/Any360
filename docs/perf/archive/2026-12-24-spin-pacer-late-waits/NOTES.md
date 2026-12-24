# Spin pacer: two waits it could still sleep past their end (2026-12-24)

Follows `../2026-12-24-spin-pacer-interrupted-waits/`. All of it on a simulated clock (`sweep.cpp` there, second part,
`-DPLACES` for the code after): no game run yet.

## The two waits

1. The deadline of one frame is later than the cadence by 0.6 ms or more, and the host interrupts the wait just before
   the usual deadline: the pacer took the rest of the wait for the next one and slept a period.
2. A thread that waits at a cadence also waits for something else (a lock, a job) by zero delays: that wait was slept to
   the first one's deadline.

## The change

- A streak that may be the rest of the last wait only yields: it starts within 0.5 ms of the end that was due, or after
  less than a quarter of the usual work between two waits (2 ms at most). A thread that usually works less than 1 ms
  between two waits would then never sleep: it sleeps again 2 ms after the end that was due, unless this work was under
  half its usual.
- One pacer a waiting place (`SpinPacers`, 8 a thread). A place is the system call's return address and the two above it
  on the title's stack (`Scheduler::WaitingPlace`). One address is not enough: in Fable II KeDelayExecutionThread has one
  call site, below two functions called from 13 and 37 functions.
- The first 50 us of a wait yield, and a place whose waits usually last less than 0.5 ms never sleeps.
- No predicted sleep for a cadence under 3 ms (at 500 frames a second it slept 1% of the wait), and 0.25 ms more margin
  for one under 8 ms.
- The place is looked up only for a zero, non-alertable delay.
- The "zero delays" log line gives the thread's number of waiting places.

## Threshold and margin for short cadences

`thresholds.txt`: thresholds of 2, 3, 4 and 5 ms, margins of 0.5, 0.75, 1 and 1.5 ms, periods of 2 to 6.9 ms. At 240 frames
a second (late frames of 30000, share of a processor spun):

| | before | 5 ms, 0.5 | 3 ms, 0.5 | **3 ms, 0.75** | 3 ms, 1.0 |
|---|---|---|---|---|---|
| steady | 0, 46% | 0, 60% | 0, 37% | **0, 25%** | 0, 32% |
| work 5% of the period | 6, 24% | 0, 95% | 5, 72% | **0, 68%** | 0, 81% |

The wider margin sleeps more: with 0.5 ms the timer's extra step now and then ended a wait at a sleep's return, and the
cadence was learnt again. At 144 it spins 15% instead of 13% and has no late frame (2 before). A threshold of 2 ms gains
at most 5% of a processor at 400 and makes 31 cut waits late instead of 20 at 500.

## Results

`sweep-compared.txt` (before -> after, 30000 frames a row, "late" over 0.4 ms or a twentieth of the period).
`sys_object_tests`' pacer cases, compiled alone: 8 failed checks on the code before, 0 after. Six of the 8 are the new
wait cases; the other two are the drop of the oldest place, which the code before does not have.
Cost of a zero delay (`cost.txt`, 8 alternating runs, no build running): 11.0-11.4 ns before, 12.3-13.9 after, and 3.3 ns
to find the place; no allocation. About 4 KB a waiting thread.

`WaitingPlaceTests` pass alone (`place.cpp`). The touched files pass a syntax check. `sys_object_tests` and
`sys_adapter_tests` whole were not built.

## Changed test

"3 ms overshoots" depended on its random draw: over 120 draws it failed 26 times with the code before and 26 with this one
(`seeds.py`, run on the test before its change). It now sums 20 draws; the cases after it keep the draw they had.

## Not covered

- Another wait longer than 50 us from the same place, late in the work: still slept to the deadline (up to 21 ms at 30
  frames a second in the sweep).
- A thread that works about 1% of its period, with a deadline 2 to 6 ms late and a cut: 1 late frame in 500 such cuts at
  33 ms, 377 at 16.7 ms, 336 at 8.3 ms.
- A thread that works 50 us or less between two waits, at 200 frames a second or more: the idle back-off, not the
  prediction, makes it up to 1.5 ms late. At 200 it needs no cut: 22136 late frames of 30000 in `thresholds.txt`.
- The first wait after a change to a shorter cadence, as before.
