# The C runtime's qsort

**Tested on eleven titles' own code and timed; no game has run it.**

Thirteen copies in eleven titles, four builds of one algorithm (`any360/xdk/crt_sort.h`): Burnout Paradise 8278DB78 and its
update's 8885CFB8, Crackdown 82AB6A20, Forza 2 82417BB0, GTA IV 82990EC0, The Simpsons Game 82A3D3C8; Sonic '06 826E2C68
and Test Drive Unlimited 82642A48; Fable II 82CA5868, Mirror's Edge 829E89A0, SvR 2009 8257DE80; Split/Second 888BE490 and its skipper's 980C6E60.
The builds differ in registers and in how a byte loop counts, not in what they compare: read in TDU's and Mirror's
Edge's code in full, to be shown by the test for the other two.

## What a title can see

The order of equal elements, each call of its comparator (arguments, number, order) and the array as each call finds it.
The native therefore keeps the title's algorithm: the first, middle and last elements ordered as pivot, a selection sort
for 8 elements and fewer, the smaller range first, sizes compared signed. No swap is put off and no element is copied out
of the array between two calls. r1 is lowered by the function's own 416 bytes with the back chain stored, ctr and
r3, r4 are the title's. Not the title's: lr (the caller's, not the call's own return address), what the function's own
frame holds, and the registers r14 to r31, which a comparator only saves.

Left to the title's code: the calls it refuses with EINVAL, an array outside plain memory.

## Where a gain can come from

The title's code swaps a byte at a time and finds the comparator at every call. The native swaps up to 16 bytes at a time
and finds it once. The comparator's own time stays: in TDU's race profile, 394 ms of the function's own against 283 ms
in its comparator 827B4FA8 (caller 827B6130), so at most 2.4x there with a sort that costs nothing.
`xdk_crt_qsort_bench` prints that bound for each size beside the times. If the native does not reach 1x, its table goes
here and the binding stays out.

## What shows it

`xdk_crt_qsort_tests_<title>`: 6,000 sorts on each title's own function, 0 to 2,000 elements of 1 to 260 bytes, six
shapes of array, seven comparators, one of them inconsistent; every call compared one by one, with a hash of the array at
that moment below 200 elements. The control returns 1 for equal elements and must be caught in more than nine sorts of ten.

The native is behind `any360_xdk_unchecked`. The verify mode sorts twice and compares the arrays only: the comparator
runs twice as often, which is wrong for one that counts or draws.

## Times

2026-12-26, landing build aae8660b, lane A, cores 8-11, a game test running on cores 12-15, two rounds of 21 runs (15 for the sort), the best of the two; 0 bytes and 0 allocations a call on every row. Test Drive Unlimited 82642A48, a comparator that reads one word. 1.10x to 8.31x: at least 1x on
every row. The comparator's own time is the floor of both sides, so 100x cannot be reached.

| Elements | Bytes each | Order | Comparator calls | Title ns | Native ns | Gain | Comparator alone ns |
|---:|---:|---|---:|---:|---:|---:|---:|
| 8 | 4 | random | 28 | 159.9 | 145.4 | 1.10x | 56.0 |
| 8 | 4 | sorted | 28 | 112.2 | 86.8 | 1.29x | 57.0 |
| 32 | 4 | random | 179 | 1,226.9 | 717.0 | 1.71x | 358.4 |
| 32 | 4 | sorted | 160 | 634.4 | 430.1 | 1.48x | 319.7 |
| 128 | 4 | random | 1017 | 7,649.4 | 5,068.6 | 1.51x | 2,035.9 |
| 128 | 4 | sorted | 874 | 3,327.6 | 2,142.3 | 1.55x | 1,764.1 |
| 1024 | 4 | random | 11804 | 103,794.7 | 68,757.9 | 1.51x | 23,478.9 |
| 1024 | 4 | sorted | 9997 | 34,921.1 | 22,410.5 | 1.56x | 19,942.1 |
| 8 | 8 | random | 28 | 200.4 | 139.9 | 1.43x | 56.0 |
| 8 | 8 | sorted | 28 | 111.1 | 84.6 | 1.31x | 56.2 |
| 32 | 8 | random | 181 | 1,594.4 | 726.9 | 2.19x | 359.8 |
| 32 | 8 | sorted | 160 | 649.0 | 429.9 | 1.51x | 319.8 |
| 128 | 8 | random | 1025 | 10,073.7 | 4,946.2 | 2.04x | 2,057.1 |
| 128 | 8 | sorted | 874 | 3,372.4 | 2,173.1 | 1.55x | 1,803.2 |
| 1024 | 8 | random | 11743 | 124,900.0 | 69,636.8 | 1.79x | 23,526.3 |
| 1024 | 8 | sorted | 9997 | 35,068.4 | 22,415.8 | 1.56x | 19,984.2 |
| 8 | 16 | random | 28 | 288.4 | 141.5 | 2.04x | 55.9 |
| 8 | 16 | sorted | 28 | 109.8 | 86.9 | 1.26x | 55.6 |
| 32 | 16 | random | 177 | 2,276.5 | 717.3 | 3.17x | 355.2 |
| 32 | 16 | sorted | 160 | 647.8 | 435.5 | 1.49x | 321.6 |
| 128 | 16 | random | 1017 | 14,292.9 | 4,732.7 | 3.02x | 2,040.4 |
| 128 | 16 | sorted | 874 | 3,273.7 | 2,127.6 | 1.54x | 1,738.5 |
| 1024 | 16 | random | 11832 | 167,294.7 | 68,873.7 | 2.43x | 23,710.5 |
| 1024 | 16 | sorted | 9997 | 34,721.1 | 22,347.4 | 1.55x | 19,884.2 |
| 8 | 32 | random | 28 | 470.5 | 144.8 | 3.25x | 55.7 |
| 8 | 32 | sorted | 28 | 110.4 | 86.8 | 1.27x | 55.8 |
| 32 | 32 | random | 178 | 3,669.1 | 748.0 | 4.91x | 357.1 |
| 32 | 32 | sorted | 160 | 641.8 | 439.7 | 1.46x | 321.4 |
| 128 | 32 | random | 1013 | 22,337.2 | 4,517.3 | 4.94x | 2,023.7 |
| 128 | 32 | sorted | 874 | 3,250.0 | 2,133.3 | 1.52x | 1,739.1 |
| 1024 | 32 | random | 11788 | 256,426.3 | 70,957.9 | 3.61x | 23,642.1 |
| 1024 | 32 | sorted | 9997 | 35,457.9 | 22,642.1 | 1.57x | 19,978.9 |
| 8 | 64 | random | 28 | 815.0 | 150.5 | 5.42x | 56.4 |
| 8 | 64 | sorted | 28 | 111.4 | 86.4 | 1.29x | 56.3 |
| 32 | 64 | random | 180 | 6,670.2 | 802.4 | 8.31x | 361.6 |
| 32 | 64 | sorted | 160 | 643.0 | 429.6 | 1.50x | 321.1 |
| 128 | 64 | random | 1027 | 38,201.9 | 4,882.1 | 7.82x | 2,079.5 |
| 128 | 64 | sorted | 874 | 3,273.1 | 2,121.8 | 1.54x | 1,751.3 |
| 1024 | 64 | random | 11958 | 425,684.2 | 73,900.0 | 5.76x | 24,215.8 |
| 1024 | 64 | sorted | 9997 | 35,000.0 | 22,215.8 | 1.58x | 20,110.5 |
