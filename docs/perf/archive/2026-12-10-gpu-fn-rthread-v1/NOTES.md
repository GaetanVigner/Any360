# gpu-fn-rthread v1 (dropped, superseded): renderer-thread hand-off, first branch

Branch gpu-fn-rthread (local, 5 commits on main as of 2026-12-10, tip dd339432), kept here so nothing is lost. Its
code no longer applies to main: every code file conflicts with what landed since, so the commits are stored as
`git format-patch` files in [patches/](patches/) instead of cherry-picks (apply with `git am` on their old base).

What it held and where each part went:

| commit | content | status |
|---|---|---|
| 5bcaa44e | LandMemExports lock-free when no exporting batch runs; dirty-word summary for SendRegisters; register-file ctest; gfx_rthread_bench | the skip landed as 65b5187 (main: `memexport_unlanded_` flag, same effect: no lock on draws while no batch holds logged stores); the dirty-word summary landed with gpu-fn-packets (1bc08126, 6fe5eed8); the ctest and gfx_rthread_bench are in gpu-fn-rthread-v2 (e8cb93d8) |
| cc3c345a | LandMemExports compares the exporting batches' ranges without the lock, locks only on an overlap | not on main: a finer variant (lock-free range compare while batches export) of what 65b5187 does with a flag; not measured against 65b5187 |
| 2a81994a, 91b5e087 | #3 handed to opt1's equivalent change, then taken back when opt1 dropped its copy | history only |
| dd339432 | archive of rows #3/#6/#8 | carried into gpu-fn-rthread-v2's archive 2026-12-10-gpu-fn-rthread, except the two city line profiles kept here ([prof-city-base.txt](prof-city-base.txt), [prof-city-new.txt](prof-city-new.txt)) |

Why it was dropped (numbers in v2's archive 2026-12-10-gpu-fn-rthread/NOTES.md): row #3's lock hand-off on the
renderer thread went from 0.22 / 0.21 / 0.18 ms a frame (89 / 81 / 67 ns a draw, city / gpu / exports) to 0.0027 ms
on city (1.1 ns a draw) once the skip was in, 85x in situ and at its limit (lock + scan 6.6 ns vs an acquire load
0.124 ns in gfx_rthread_bench). Main's 65b5187 reaches that with one flag, so v1's range compare had nothing left to
gain on the measured scenes; row #8 landed through gpu-fn-packets. v2 replaced this branch on fresh main.
