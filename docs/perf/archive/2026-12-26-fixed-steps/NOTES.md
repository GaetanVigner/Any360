# FixedSteps: a simulation that catches real time up

Asked by the owner (2026-12-26): a game drawn below its simulation's rate must keep its speed, by running several fixed
steps before the next image; no slow motion, no interpolation. Only a long stall may drop time, and says so.

`any360::sys::FixedSteps` gives the steps to run now; `any360::host::StepsDue` adds the clock and the log line. Counted
from one origin rather than by summing frames: a step of 1/60 s is no whole number of nanoseconds, and a sum of rounded
frames drifts. The cap is 250 ms by default: 15 steps at 60 a second, over any ordinary slow frame and over this PC's
stops (37.5 ms on average), below a load.

- `sys_fixed_steps_tests`: 0 failing. The same game time after 20 s drawn at 7, 20, 24, 30, 47, 60, 144 and 500 frames a
  second; a slow frame's steps all run in the next; a stall of 3 s runs 15 steps and drops 165; a day of uneven frames
  without one step of drift; a clock that stands still or goes back.
- `Due`: 2.3 ns a call, no allocation (dev PC, best of 7 passes of 20 million).

No title calls it yet: each port moves its own loop to it, with the title's step count and its game time checked against
the original at 30, 60 and uncapped.
