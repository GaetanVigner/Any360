# The bench title's generic gains, on Test Drive Unlimited (2026-11-28)

What the bench title's changes do to another title, on the drive of TDURewrite's benchmark.

- **Before:** Any360 fce30d9 (the parent of 6841697).
- **After:** Any360 main c530396. It brings five changes:
  - 6841697 and 1bb8e99: CPU writes to watched textures applied in kick order, and made visible at memory waits only;
  - 6eec1c3: batch rings start small and grow;
  - e30f379: targets taken as they were when depth sits below the scissor;
  - c530396: texture-set caches without allocations, draws in chunks of 128.
- **Both builds:** TDURewrite a8a25a6 (with its 34 bound natives). The before tree also has `xdk_cases.h` copied in, so the
  title compiles.
- **Arguments:** `--any360_gpu=true`, all eight `any360::sys` groups, `--any360_gpu_vblank_hz=1000 --vsync=false`
  (uncapped), `--any360_cpu_affinity=0xFF` (8 processors, mask applied: the frame report says
  "8 processors allowed, mask 0xFF"), and the input route
  `15:start,20:start,25:start,30:start,100:a,160:b,166:b,175:rt/90000`.
- **Runs:** 262 s each, 5 v 5, alternating. Lane A: Ryzen 7 7800X3D cores 0-7, RTX 5070 Ti, 1280x720.
- **Analysis:** `tools/frame_lows.py runs.txt logs --after 185`, the drive only. `frame_lines/` holds each launch's
  lines without diagnostics and its usage lines, trimmed from the 1.6 MB of logs. Run on them, the same command gives
  80.4 -> 97.0 FPS over 28 and 27 periods: within 0.3 FPS of the table, which the full logs give (33 and 32 periods).

| | before | after | rank test z |
|---|---:|---:|---:|
| FPS, mean (median) | 80.1 (82.2) | 96.7 (95.2) | -5.51 |
| 10% low, mean | 72.1 | 86.8 | -5.71 |
| 1% low, mean | 64.2 | 79.2 | -5.49 |
| private memory, mean | 3,208 MB | 3,003 MB | |
| CPU% of a core | 272 | 285 | -3.49 |
| GPU% | 32 | 37 | -3.51 |
| FPS per CPU% | 0.29 | 0.34 | -5.00 |
| FPS per GPU% | 2.48 | 2.62 | -5.46 |

After is 21% faster on average, with both lows up by the same amount, 205 MB less private memory and better
efficiency.

**Variance:** before varies between launches (steady 62-73 up to 90-95 FPS); after stays at 84-117.

**Rendering:** checked at 110 s (title menu), 158 s (the house) and 180 s (the road), every launch. The pictures match
between the two builds:
- textures, the car, the road and the house's targets are right;
- no stale texture;
- 0 errors and 0 failed draws in all ten logs.

**Not explained:** one frame of 389.7 ms in one after launch (tdu_153, at 233 s), with the command processor busy
2.4 ms. The rest of that launch is steady at 89-98 FPS.

**Small profile (2 cores, Radeon):** not run. It goes only on an idle machine (rules, 2026-11-28).
