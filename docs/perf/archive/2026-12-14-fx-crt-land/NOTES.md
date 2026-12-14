# fx-crt-land: six CRT natives, strstr on an empty string, CRT names

`xdk_crt_limit_bench` against Crackdown's recompiled code, fastest of 7, pinned to cores 0x0F00 under the lane-A
lock, main and this step interleaved in one ticket (main, land, main, land). Binaries (SHA-256, first 16 digits):
main `269e6b9e8710dc87`, land `d0d47f5716f584e6`, each built whole from source by clang++.

Files: `ab-main-vs-land-1.txt`, `-2.txt` (`ref` the title's code, `bef` main, `aft` this step, ns a call, with the
call floor, bandwidth floor and bound per row).

## New natives (no native on main)

| Function | Measure | Title's code (ns) | Any360 (ns) | Bound (ns) | Reachable |
|---|---|---|---|---|---|
| floor | one call | 4.0 | 2.5 | 1.4 (call floor) | 2.9x |
| ceil | one call | 4.3 | 2.7 | 1.4 (call floor) | 3.1x |
| unsigned 64-bit to double | one call | 3.0 | 1.9 | 1.4 (call floor) | 2.2x |
| memcpy_s | 1 byte / 1 MiB | 16.9 / 563445 | 4.3 / 19943 | 3.9 / 18994 | 4.4x / 29.7x |
| memmove_s (destination above) | 1 byte / 1 MiB | 16.6 / 274028 | 4.1 / 14365 | 4.0 / 13827 | 4.1x / 19.8x |
| _wcsicmp | 0 / 2048 elements | 9.1 / 8610 | 4.3 / 315 | 4.0 / 50.9 | 2.2x / 169x |

Every row but _wcsicmp's longer ones has reachable under 100x: no implementation can be 100x faster than the
title's code (limit proven). _wcsicmp at 2048 elements stays open (reachable 169x; it uses the 16-byte blocks of
main's other wide-string scans).

## Changed rows

- strstr on an empty string: 7.1 -> 2.2 ns (an early return; main searched the empty string through the host).
- Every other function keeps main's code. Rows flagged slower in both pairs (wcslen 128 +0.7 ns, strncmp 1024 +4,
  wcsncpy 15/1024/2048 +0.7/+9/+17) are functions this step does not touch: the code is main's, in another binary.

## Tests

`xdk_crt_tests`: 4,725,658 checks, 0 failing (models from `tools/crt_reference_models.py`, a sweep of every string
length to 4096 at a page end and every alignment); `xdk_crt_limit_bench` check mode: 0 different.
