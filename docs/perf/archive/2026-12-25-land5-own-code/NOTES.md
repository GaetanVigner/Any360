# Every bound C runtime, XAPI and XAudio fill address on its title's own code, on 0.1.1439

`xdk_own_code_tests_<title>`, run by the full suite of 0.1.1439 (36489f4d, the same code: 246 of 246 tests, both cards, 0
validation messages). How the rows are made: `2026-12-24-crt-own-code-checks`.

- 724 addresses in 14 titles, 0 different. `table.txt`: calls made, calls the native took, calls different.
- 579 are proofs in `db/native_proofs.json`. The other 145 have no name of their own in `db/xdk_seed.json` for that title
  (mostly character classes and number parsers, one body at several addresses): proven here, not counted there.
- Changed with this version, each found by these checks: memmove's r3, the sign of asin's NaN, a new fiber's rounding mode,
  DepthBias's raw bits, SmackDown vs. Raw 2009's strtol family.

## Cost of the fixes (against the title's own code)

| Function | after the fix |
|---|---|
| memmove | 1.50x or better |
| asin | 1.34x / 1.39x |
| fiber switch | 79.5 -> 82.1 ns; no valid original to compare with: Forza 2's partial statements are a tie, Far Cry 3's about 6x |
| DepthBias | not timed again after the fix (before: 1.62x TDU, 1.75x Burnout, 2.00x Simpsons) |

Not shown by these checks: how long D3dGpuWaitStep's wait lasts, and wcscpy's and _add_exp's speed (under 1x in some titles).
