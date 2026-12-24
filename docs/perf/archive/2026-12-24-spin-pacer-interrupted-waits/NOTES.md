# Spin pacer: a wait interrupted before its deadline no longer sleeps a whole period (2026-12-24)

Found by the Fable II port (0.1.1242, lot R): every late tick of its 30 Hz loop was a guest yield called 0.1 ms before
the tick was due that returned 29 to 32 ms later (`fable2-lot-r-0.1.1242.txt`: from the second minute on, nearly every
predicted sleep is an unsafe end).

Cause: the pacer ends a streak when more than 50 us pass between two zero delays. When the host takes the processor for
longer than that within 250 us of the deadline, the streak's end still falls on the cadence, so the pacer predicted the
next end one period later and slept until then, while the title was still in the wait it had just left.

Change: no predicted sleep before 0.5 ms after the end that was due, and a streak that ends within 0.5 ms of the last
end belongs to the same wait (its end replaces the last one, when the ends are roughly periodic).

Simulated clock (`sweep.cpp`: 8.3, 16.1 and 33.3 ms periods, interruptions of 60 to 360 us, 30000 frames a row):

| 33.3 ms period | before: late, worst, slept | after: late, worst, slept |
|---|---|---|
| no interruption | 0, 0.001 ms, 96% | 0, 0.001 ms, 96% |
| 1 wait in 7, last 200 us | 3378, 33.026 ms, 29% | 29, 0.708 ms, 83% |
| 1 wait in 30, last 200 us | 975, 32.841 ms, 59% | 0, 0.344 ms, 93% |
| 1 wait in 30, last 600 us | 394, 32.796 ms, 64% | 0, 0.351 ms, 90% |

Over the whole sweep the worst delay goes from 33.0 to 0.8 ms; what is left is one slice of the idle back-off.
Rejected: joining only when the last end was predicted (`sweep-narrow.txt`): same worst delay, 2390 late instead of 29.

Cost of a zero delay in the pacer (`cost.cpp`, best of 15, 4 alternating runs): 10.2-10.8 ns before, 11.0-11.3 after;
no allocation. A thread switch costs far more.

Not measured in a game yet: the frame lows of a title that waits by yielding.
Test: `sys_object_tests` (waits interrupted before their deadline); it fails on the code before.

The existing case "back-off on, Windows sleeps" depends on its random draw: over 4000 draws (`win.cpp`) it is late in 319,
by 0.013 ms at most, with the code before and after alike. The new test runs last, so that case keeps its draw.
