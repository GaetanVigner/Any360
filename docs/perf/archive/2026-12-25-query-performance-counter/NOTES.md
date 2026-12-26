# QueryPerformanceCounter

**No game has run it.** The clock it reads: [2026-12-25-guest-time-base](../2026-12-25-guest-time-base/NOTES.md).

## Who calls it in Test Drive Unlimited

The title's own profile (its race, profile.csv) gives 82692D38 2,274 ms, and 2,268 of them under one caller, 8294B5F0.
That function is the title's fixed-rate loop: it sleeps the whole milliseconds left of the frame (82692CD8), then reads
the counter in a loop at 8294B828, with no sleep in it, until `frequency / rate` ticks have passed since the frame
began. **It is a wait loop.** A faster clock makes it turn more often and wins nothing: about 4% of one core stays
spent. What would win it is a precise sleep of the remainder in the port's 8294B5F0; that is the port's subject.

RtlQueryPerformanceCounter's 3,309 ms: at most about 1.6 s can lie under 82692D38 (its 2,274 ms less its own 69 ms and
QueryGuestTickCount's 583 ms). The rest is host code the profile does not attribute.

The gain of the time base is for titles that read the clock for its value: 5,400 inline `mftb` over the fourteen titles
(Far Cry 3 880, Split/Second 853, The Simpsons Game 667, Fable II 652, TDU 601, Crackdown 576, Sonic 494).

## The function

| Build | Titles |
|---|---|
| one `mftb` | Test Drive Unlimited 82692D38, Need for Speed: Most Wanted 8284DE88 |
| a second `mftb` when the first's low half is 0 | Burnout Paradise 825A99B0 and its update 88678068, Crackdown 827438A0, Forza 2 82411900, GTA IV 829A46E0, The Simpsons Game 82432FD0, Sonic '06 826FCE58, Black Ops 824CF3F8, Fable II 8221EB58, Far Cry 3 8362B920, Mirror's Edge 829F9470, Split/Second 888FC818 and its skipper 980D7BB8, SvR 2009 8224C778 |

Both store 64 bits at r3 in the guest's order and return 1. The second build comes in two instruction orders. All
sixteen are found by `tools/xdk_crt.py`.

## What shows it

`xdk_xapi_clock_tests_<title>`: each title's own function on a scripted clock, 20,000 calls with zero low halves among
them: bytes, r3, number of reads; the control, the other build's form, must be caught. `host_clock_bench` times it.

The native reads the image's own `mftb`, so the two cannot part. It is behind `any360_xdk_unchecked` until a verify in a
game: that mode runs the title's code, then the native, and wants the same r3 and a count that has not gone back; two
reads of a clock cannot be equal.

## Times

2026-12-26, landing build aae8660b, lane A, cores 8-11, a game test running on cores 12-15, two rounds of 21 runs (15 for the sort), the best of the two; 0 bytes and 0 allocations a call on every row.

| Call | ns a call | Against the original |
|---|---:|---:|
| the title's code on the runtime's clock (original) | 21.7 | 1x |
| the title's code on Any360's time base | 15.7 | 1.4x |
| the native | 15.7 | 1.4x |
| the host's own QueryPerformanceCounter | 15.4 | 1.4x |

The gain is the time base's; the native adds nothing to the title's code on the same clock. Its limit is the counter's
read, 13.2 ns. Since [2026-12-26-time-base-switch](../2026-12-26-time-base-switch/) a title has that clock only with
`any360_time_base_processor`, off by default.
