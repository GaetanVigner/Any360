# Waits for the global lock under guest reservation sections

`cpu_global_lock_wait_tests 8 F00`: 4 processors, a single run of 8 s a case (`run.txt`). "locked" is ReXGlue's form
(`--keep-global-lock --rexglue-rules`: 2 lock takes a section), "Any360" the translator's default. The taker locks
the lock about every 250 us and times each wait.

| loopers (yielding) | locked: longest wait, waits over 1 ms / takes | Any360: longest wait |
|---|---|---|
| 3 (0) | 3.9 ms, 10 / 31481 | 0.00 ms |
| 6 (0) | 15.5 ms, 75 / 1030 | 0.00 ms |
| 6 (2) | 8.1 ms, 31 / 2310 | 0.00 ms |
| 12 (4) | 19.2 ms, 43 / 647 | 0.00 ms |

No wait over 100 ms: the Black Ops stalls of 5 s and more are not reproduced as one long wait. With more loopers than
processors the taker makes few takes in both forms (scheduling), so those rows rest on few samples. Not tested: many
takes in a row by one thread (a flush watching many page runs), which would add such waits up.
Measured gain of `mfmsr` without the lock (cpu-mfmsr): longest wait 19.2 ms against 0.00 ms in this run. The lead that
the stalls are lock starvation is not supported (nor refuted: sums of waits were not measured).

## Cost of timing the page watches (`renderer stalled` line)

`gfx_replay` watch calls (a temporary counter): city.a360cap 1029 over 21 frames (49 a frame), interior.a360cap 3183
over 70 (45 a frame). Two clock reads and three atomics around a call: 40.3 to 40.8 ns (a 2 M call loop, 3 passes).
Before (around each range): 2.0 and 1.8 us a frame. After: once around Flush's loop, about 40 ns a flush with ranges
to watch (not measured in a replay).
