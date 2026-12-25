# Test Drive Unlimited, four-row bench of its master build (2026-12-25)

TDU's batch of proven D3D and XAudio natives on its master, measured on the machine's four profiles, 2 launches each
(the bench budget: one four-row bench after a batch, no before/after arms, no reruns).

- **Build:** TDURewrite master ace1b44 on Any360 v0.1.1391 (20f18942), `--tdu_d3d_natives=true`.
- **Arguments:** `--any360_gpu=true`, the eight `any360::sys` groups, `--any360_gpu_scale=2 --any360_gpu_msaa=4`
  (2560x1440, MSAA 4x), `--any360_gpu_vblank_hz=1000 --vsync=false`, `ANY360_PRESENT_MODE=immediate` (uncapped), window
  minimized, the input route `15:start,20:start,25:start,30:start,100:a,160:b,166:b,175:rt/90000`.
- **Runs:** 250 s each, 2026-12-25 17:15-19:12, each under its machine lock; every launch presented 0 frames
  ("0 frames presented, 0 not" in every period), so no launch was held by presentation.
- **Analysis:** `tools/frame_lows.py runs.txt frame_lines --after 185` (per row: `frame_lows.txt`; per launch:
  `runs-each.txt`, `frame_lows-each.txt`). `frame_lines/` holds each log's first line, its lines without diagnostics and
  its device lines, trimmed from the 1.6 MB of logs; they give the same figures as the full logs.
- **Outside load:** `load/` holds the five busiest other processes every 10 s. A launch is DISTURBED when they took more
  than 1 core on average from 185 s. Every launch is kept as measured.
- **Lows:** builds were running and the PC's periodic freezes (every processor, about 16 ms every 594 ms) are present in
  every launch; the 1% lows are read with that.

| Row | Launch | FPS mean (median) | 10% low | 1% low | CPU% of a core | GPU% | outside load (cores) | |
|---|---|---:|---:|---:|---:|---:|---|---|
| Radeon 4 threads (0xF000, AMD Radeon(TM) Graphics) | 1 | 8.2 (8.2) | 7.6 | 6.5 | 28 | 98 | 3.38 | DISTURBED |
| | 2 | 8.4 (8.4) | 7.7 | 7.0 | 28 | 98 | 0.40 | |
| RTX 4 threads (0xF00, RTX 5070 Ti) | 1 | 108.9 (109.4) | 110.2 | 21.9 | 150 | 87 | 2.17 | DISTURBED |
| | 2 | 110.4 (110.6) | 116.7 | 23.8 | 140 | 87 | 1.57 | DISTURBED |
| RTX, 12 threads (0xFFF, builds running) | 1 | 107.4 (107.4) | 113.4 | 18.0 | 132 | 85 | 0.81 | |
| | 2 | 107.8 (107.6) | 111.6 | 19.1 | 143 | 86 | 0.77 | |
| small machine 2 threads + Radeon (0x5000) | 1 | 7.7 (7.7) | 7.1 | 6.1 | 22 | 98 | 5.57 | DISTURBED |
| | 2 | 8.4 (8.4) | 7.4 | 6.9 | 20 | 97 | 0.98 | |

(Per launch: the medians of its steady periods; private memory 3.77 GB mean in every row.)

## Reading

- **Radeon rows:** GPU-bound (98% GPU, 7-11% of the allowed processors): the integrated Radeon at 1440p with MSAA 4x
  gives about 8 FPS, far from the 60 FPS 1% low target. Renderer work, not the title's code. No earlier timed Radeon
  bench of TDU exists.
- **RTX rows:** about 108-110 FPS at 85-87% GPU. The 1% lows (18-24) sit far below the 10% lows (110-117): a few long
  frames a period, as the PC's freezes give; not chased in the title's code. Same day: 12 threads against 4 gives no
  gain (107.6 against 109.6).
- **Against the archive (medians only, another day):** 0.1.751's 2x column (2026-12-13, 16 processors, no MSAA
  recorded) has 80.6; this build at 2x with MSAA 4x has 107.5 on the clean 12-thread row. Settings differ, so this is an
  indication, not an A/B.
- `titles/tdu/bench.json` gets the clean row only, "RTX, 12 threads (0xFFF, builds running)".
