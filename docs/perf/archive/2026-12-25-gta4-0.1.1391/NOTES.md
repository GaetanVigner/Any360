# GTA IV on 0.1.1391: checks and the Radeon against 0.1.1324

Any360 0.1.1391 (20f18942), GTA4Rewrite e8700b1 (work branch, not on its main), 2026-12-25.

- `selftest-0.1.1391.txt`: D3D and C runtime self-test, 105 cases, 0 different, none without a compared call.
- `verify-docks-0.1.1391.txt`: the last report of the docks verify (960 s, RTX): 581 million calls, 120 addresses, 0 different;
  2 addresses without a call (strtol entries 829928A0 and 82992BB8).

Radeon, x2 with MSAA 4x, docks replay, 300 s a launch, vsync off, minimized, 0 frames presented in every launch, cores 0xF000,
one warm-up launch not counted. Builds were running and the PC's 594 ms freezes are present; every launch had samples with
more than one core of outside load. Periods without diagnostics, from 60 s, means of the periods' median frame times and lows:

| Launch | Any360 | Frame | FPS | 10% low | 1% low | GPU: MSAA resolves | GPU: resolves | GPU: draws |
|---|---|---|---|---|---|---|---|---|
| 18:45 | 0.1.1324 | 287.3 ms | 3.48 | 3.30 | 3.18 | 83.4 ms | 35.5 ms | 113.2 ms |
| 18:50 | 0.1.1391 | 298.1 ms | 3.35 | 3.25 | 3.12 | 90.5 ms | 38.7 ms | 116.5 ms |
| 19:17 | 0.1.1391 | 318.0 ms | 3.14 | 3.06 | 2.95 | 106.6 ms | 39.7 ms | 120.4 ms |
| 19:22 | 0.1.1324 | 294.7 ms | 3.39 | 3.30 | 3.21 | 83.2 ms | 34.9 ms | 123.0 ms |

All four launches are DISTURBED (more than one core of outside load in 24, 18, 17 and 5 of their samples): none counts, and
the table is indicative only. GPU columns are medians: 0.1.1324 reports a few periods with draw times of up to
15,000,000 ms. `runs-Radeon.txt` and `frame_lows.txt`: the launches and the output of tools/frame_lows.py.

| Side | CPU, of one core | GPU | Private memory, mean |
|---|---|---|---|
| 0.1.1324 | 54% | 92% | 4,963 MB |
| 0.1.1391 | 52% | 97% | 4,952 MB |

## Where the renderer's processor time goes

Medians per frame of the periods from 170 s to 300 s. The RTX runs are the ones that took the pictures (x2, MSAA 4x), one a
version, on different days, their outside load not logged; the scenes are not the same.

| Run | Draws a frame | Draws | of it textures | Resolves | Swaps |
|---|---|---|---|---|---|
| RTX, 0.1.1324, 2026-12-24 22:33 | 4585 | 18.9 ms | 14.9 ms | 31.6 ms | 5.2 ms |
| RTX, 0.1.1391, 2026-12-25 18:33 | 4170 | 70.2 ms | 65.4 ms | 4.0 ms | 16.6 ms |
| Radeon, 0.1.1324, 18:45 | 4028 | 7.5 ms | 3.7 ms | 275.9 ms | 4.7 ms |
| Radeon, 0.1.1391, 18:50 | 4052 | 7.3 ms | 3.5 ms | 1.5 ms | 291.6 ms |
| Radeon, 0.1.1391, 19:17 | 4170 | 8.8 ms | 4.0 ms | 1.5 ms | 306.5 ms |
| Radeon, 0.1.1324, 19:22 | 4052 | 6.0 ms | 2.3 ms | 281.0 ms | 4.8 ms |

On the Radeon the resolves' time moves to the swaps and the frame is not shorter. On the RTX the 0.1.1391 run is faster than
the 0.1.1324 one in its first 90 s, then runs at 10 to 14 FPS where 0.1.1324 runs at 16 to 21.

## Pictures

x2 with MSAA 4x on the RTX: the white first row and first column of 0.1.1324 are gone; the stray lines around the minimap are
still there. The two runs are not at the same place at the same time: nothing else of the pictures compares.
