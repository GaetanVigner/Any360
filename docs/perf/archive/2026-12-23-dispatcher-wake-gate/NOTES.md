# 2026-12-23: dispatcher wake after the lock (item 20), dropped: no gate protects the lows

Nothing was built. The code is in f4133e2f (wait word per thread, wakes sent once the dispatcher's lock is released),
reverted on main by 9ccefe3c; its benches are in [2026-12-02-dispatcher-wake](../2026-12-02-dispatcher-wake/).

## Measured on 2026-12-02

| scene, processors | change | FPS | 10% low | 1% low |
|---|---|---|---|---|
| Test Drive Unlimited 720p, 0xC000 + Radeon | wake and priority boost off | median 26.3 -> 24.3 | 20.2 -> 17.7 | 17.1 -> 15.3 (z about -5) |
| city, 0x3 + Radeon (10 v 10) | wake alone | 292.6 -> 303.3 | 238.1 -> 230.2 (z 2.12) | 200.1 -> 198.7 |
| jobs, 0x3 + Radeon (5 v 5) | wake alone | 281.7 -> 286.1 | 218.7 -> 213.5 | 190.8 -> 189.9 |
| jobs, 0xFF + NVIDIA (5 v 5) | wake alone | 751.6 -> 781.2 (z 1.98) | 623.6 -> 629.8 | 553.7 -> 565.6 |
| city, 0xFF + NVIDIA (10 v 10) | wake and priority boost off | 810.5 -> 811.4 | 658.0 -> 666.8 | 572.4 -> 572.2 |

0x3 and 0xC000 are two hardware threads of one core. The jobs scene on 0xFF is the one result in its favour, on one
synthetic scene; no game was measured with the wake alone on 0xFF. Test Drive Unlimited was measured with both changes
at once, so its loss is not the wake's alone.

## Why it is dropped

- The lows are worse on two processors.
- The gate planned for its return (main's wakes on few cores, wakes after the lock on more) does not cover the case.
  The two forms differ only when a wake finds no idle processor: otherwise the woken thread starts on another one, and
  the lock is free by the time it runs. How busy the processors are decides, not how many there are: a game that keeps
  eight busy is in the situation of two.

## The model, rejected

`wake_model.py` simulates a title thread, three workers, a render thread, a command processor and an audio thread on 2
to 8 processors, with the wake costs measured above (`wake_model.txt`). It had to reproduce the two-processor results
before being used, and does not:

| 2 processors | measured | model |
|---|---|---|
| 3 ms frames (city): FPS, 10% low | +3.7%, -3.3% | -3.5%, -2.1% |
| slow frames (Test Drive Unlimited, both changes): FPS, 10% low, 1% low | -7.6%, -12.4%, -10.5% | -2.5%, -4.3%, +7.6% |

It was not tuned to fit. No figure of it supports a decision here.

## What would reopen it

A rule based on whether an idle processor exists at the moment of the wake, not on a core count, and an in-game A/B
whose lows are not worse on two processors.
