# Test Drive Unlimited: tick wait A/B (2026-12-26)

`tdu_tick_wait=precise` (the 100 Hz tick loop's wait through `any360::sys::PreciseSleep`) against `original` (the
title's Sleep then its busy wait on QueryPerformanceCounter), on one exe: TDU d1-wip 86888e4 on Any360 0.1.1498
(140e8813). 2+2 alternating, Radeon, game affinity 0xF000 (4 threads), render scale 2 with MSAA 4x, uncapped (vblank
1000, vsync off, immediate present), minimised, 250 s each on the driving route, one machine-lock window (`-Lane AB`)
for the series. Periods from 60 s on; frames drawn = FPS with the diagnostics off x the period's length (a minimised
window presents nothing). Raw report lines and outside load: [runs.txt](runs.txt).

| launch | presented | drawn | FPS | 10% low | 1% low | CPU % of a core | GPU % | tick period median / 99% | wake late median / 90% / 99% |
|---|---|---|---|---|---|---|---|---|---|
| original-1 | 2368: the window was shown at 12:13:13, not counted | 3864 | 16.7 | 11.6 | 6.8 | 22 | 88 | 11111 / 64865 us | - |
| precise-1 | 0 | 2698 | 7.8 | 6.1 | 5.3 | 21 | 93 | 11195 / 69978 us | 284 / 504 / 59063 us |
| original-2 | 0 | 2770 | 8.1 | 7.0 | 5.5 | 25 | 95 | 11111 / 74119 us | - |
| precise-2 | 0: exited (-1) at about 142 s, no exit line, not counted | 1762 | 15.5 | 10.5 | 7.2 | 22 | 93 | 11259 / 103682 us | 347 / 530 / 92762 us |

No launch disturbed (outside load under one core but for one 10 s period in each of original-2 and precise-2).

One valid pair (precise-1 / original-2): FPS 7.8 / 8.1, 10% low 6.1 / 7.0, 1% low 5.3 / 5.5, CPU 21 / 25 % of a core.
The Radeon is the bottleneck at these settings (GPU 93-95%), so the tick's wait cannot move the frame rate. The precise
wait wakes 284 us late at the median and lengthens the tick from 11111 to 11195 us (89.3 Hz instead of 90).
Verdict: ambiguous, precise not better on FPS or lows; `tdu_tick_wait` stays `original` by default.
