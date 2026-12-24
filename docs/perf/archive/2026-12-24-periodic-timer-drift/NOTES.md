# Periodic timers keep their due times (2026-12-24)

A periodic timer (NtSetTimerEx, KeSetTimerEx with a period) was due again one period after the time its expiry was seen.
Waits end up to about 1 ms after a due time (whole milliseconds, then the host's 1 ms tick), so the lateness of each
period added to the next: a 16 ms timer fired every 17 ms.

Now the next due time is a whole number of periods after the last one, the first later than the time of the expiry
(`NextTimerDue`). Periods passed whole while nobody looked are skipped, not fired in a burst. A periodic timer set with a
due time already past starts its periods at the call.

`drift.cpp`, simulated clock, 1000 periods waited one after the other (`drift.txt`):

| Period | before | after |
|---|---|---|
| 5 ms | 6.000 ms | 5.002 ms |
| 16 ms | 17.000 ms | 16.002 ms |
| 33 ms | 34.000 ms | 33.002 ms |
| 16 ms, host busy up to 3 ms | 18.027 ms | 16.003 ms |

Unchanged: a 1 ms timer still ends every 2 ms, from the rounding of the wait itself. A single gap can still be 1 ms long,
or more on a busy host.

Titles: 12 of the 13 known import a timer call; how many use a period is not known. A title that does now gets its
callbacks about 6% more often at 16 ms.

Tests: `sys_object_tests` (Timers): due times over 1000 late expiries, a real timer seen 2 and 56 ms late, a due time in
the past. The two files pass a syntax check; the suite was not built or run. Not measured in a game.
