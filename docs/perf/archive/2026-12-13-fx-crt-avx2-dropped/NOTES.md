# fx-crt-avx2: AVX2 string scans, dropped

The branch rewrote the C runtime string scans (strchr, strrchr, strcmp, strncmp, _stricmp, strstr, strncpy, strncat)
around AVX2 blocks past a size threshold, one-pass strstr and an SSE strncpy for short counts. It is dropped: the
scans are faster than main only from 2048 bytes and about 1 ns slower from 33 to 256 bytes, the sizes titles call
most. A string scan cannot be gated by size at entry, since the length is only known once the scan has found the
terminator. What was faster or equal landed on main separately (fx-crt-land): six CRT natives, the empty-string
strstr return, the CRT names and inventory, the scan sweep test and the bench lengths.

All runs: `xdk_crt_limit_bench` against Crackdown's recompiled code, fastest of 7, pinned to cores 0x0F00 under the
lane-A lock, main and branch interleaved in one ticket (main, branch, main, branch). Columns: `bef` main, `aft`
branch, in ns a call.

Files:
- `ab-main-vs-inlined-1.txt`, `-2.txt`: main against the branch with CrtStrncpy and CrtStrstr forced inline and the
  SSE strncpy from 16 bytes (the best state; binaries main `00065e831f83964e`, branch `5c20799bb53ab094`).
- `ab-main-vs-tip-1.txt`, `-2.txt`: main against the branch tip, which adds a length pass to strstr and the lengths
  8, 128, 512, 1024 (main `269e6b9e8710dc87`, branch `10ce360c353bc120`).

## Rows slower in both pairs (branch tip, more than 0.4 ns and 5%)

| Function | Length: main -> branch (ns) |
|---|---|
| strchr | 33: 5.1 -> 5.8, 64: 5.9 -> 6.8, 128: 7.8 -> 8.8, 256: 12.6 -> 14.2 |
| strrchr | 33: 6.7 -> 7.3, 64: 8.1 -> 8.9, 128: 11.5 -> 13.4 |
| strcmp | 33: 6.3 -> 7.2, 64: 7.0 -> 8.0, 128: 9.1 -> 10.1, 256: 12.9 -> 13.7 |
| _stricmp | 33: 16.1 -> 17.7, 64: 18.1 -> 19.3, 128: 22.0 -> 23.3 |
| strncmp | 64: 19.8 -> 20.8, 512: 34.5 -> 48.3, 1024: 50.5 -> 58.5 |
| strncpy | 7: 4.6 -> 5.2, 8: 4.9 -> 5.6, 128: 16.7 -> 18.0 |
| strstr | 1 to 512 (the length pass): 64: 10.4 -> 18.0, 256: 20.4 -> 30.3; without it (inlined state) 256: 20.5 -> 25.6 |

Gains at 2048 (inlined state): strstr 158 -> 108, strncpy 87 -> 64, strchr 94 -> about 50, strcmp 70 -> 46.

## What was learned

- An AVX2 noinline function costs a fixed few ns to enter (5 GPR pushes, xmm6/xmm7 saved, vzeroupper): short
  strings must never reach it.
- A size check inside the 16-byte loop (the hand-over to AVX2) costs about 1 ns from 33 to 256 bytes against main's
  loop. A rework would need main's loop untouched below the threshold, the hand-over outside the loop.
- Adding a branch to CrtStrncpy or CrtStrstr stopped clang from inlining them (1.5 ns on every short call); forced
  inlining with the new path out of line restored main's short rows.
- strstr from 65 to 1023 bytes: the host's memchr + strstr (main's path) beat the one-pass scan.
