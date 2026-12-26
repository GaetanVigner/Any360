# The Simpsons Game: ReXGlue against Any360 by default, x2 at equal work (2026-12-26, 11:24 to 11:52)

One exe, `exe-default`: the port's any360-default branch 6e9b79f0, whose code is the port main's 552dd189. It is built on
Any360 0.1.1391 (20f18942), before 0.1.1403's lock change. The two arms are the same exe launched two ways:

- **rexglue:** `--any360_gpu=false --any360_sys_groups=input --unlocked_vblank_hz=1000`. The runtime's GPU draws, and every
  system group but input runs on ReXGlue. Input stays on any360::sys because the route's input script needs it.
- **any360:** the default (all eight groups on any360::sys, the GPU on any360::gfx), plus `--any360_render_scale=2
  --any360_msaa_samples=1 --any360_gpu_vblank_hz=1000` and `ANY360_PRESENT_MODE=immediate`.

Both arms: `--resolution_scale=2 --vsync=false --frame_rate=0 --menu_frame_rate=0` (uncapped), no host MSAA, because
ReXGlue has no host MSAA. It is labelled "x2, comparaison à travail égal". The x2 + MSAA 4x target figure is an Any360-only
measure for the batch bench, not part of this series.

Settings: 4 launches alternating rexglue / any360 / rexglue / any360, 420 s each, measured from 60 s. Minimized, RTX, game
affinity 0x0F00, fresh user data each launch, the same input route. One `-Lane AB` machine lock (no `-Cores` / `-Lot`) was
held for the whole series.

Each launch was checked:

- All four launches ran their full 420 s, and none exited early.
- Free RAM at start was 10.1 / 8.9 / 9.8 / 10.5 GB.
- Outside load stayed small: opera reached up to 0.8 of a core in 7 of 168 ten-second samples, and nothing else exceeded 0.3
  (`procs.txt`). No launch was DISTURBED.
- Frames presented: the any360 lines say "0 frames presented, 0 not" (minimized). The runtime's GPU line has no presented
  count; it counts VdSwap calls. Both arms are therefore read as guest frames.

| | rexglue | any360 |
|---|---|---|
| 60-420 s, time-weighted FPS (launch 1 / 2) | 634 / 644 | 587 / 585 |
| Menus, 60-120 s | 1317 / 1294 | 908 / 906 |
| In game, 180-420 s | ~440 | ~485 |
| Steady 1 % low, median (min) | 70.1 (28.2) | 61.3 (52.0) |
| Dips: 1 % low, slowest frame (means) | 24.1 FPS, 146 ms | 31.3 FPS, 106 ms |
| CPU % of a core, mean | 251 | 191 |
| GPU % (system), mean | 56 | 69 |
| Private memory, mean (max) | 2247 MB (2370) | 2564 MB (2667) |

- **In game:** Any360 runs about 10 % faster, 485 against 440 FPS, every minute from 180 s to 420 s in both launches
  (`timeline.txt`). It also uses less CPU and more GPU.
- **Menus:** Any360 runs about 30 % slower in the front end (60 to 120 s). fn-handler read the logs (tracked as F121):
  the usual frame is slower (median 0.72 ms against 0.59), and about one frame in 100 waits (1 % low about 158 FPS against
  about 1270), with the command processor about 0 ms busy in the slowest frames. GPU 73 % against 80 % points to waiting,
  not to a slower GPU. The line's "the command processor's thread bound" is fixed text of the byte-swap estimate, not a
  measure of what limits the frame. The owner dropped the menu speed item: gameplay FPS and lows stay the target.
- **Whole window:** because of the menus, Any360 is about 8 % lower over 60 to 420 s. The rank test over periods mixes the two
  sections; `frame_lows.txt` gives steady fps z −6.18 and 1 % low z +2.23. The rexglue periods are 5 s and the any360 periods
  are 10 s, so read the per-minute timeline rather than the period ranks.
- **Lows:** PC freezes present. Compare them only with series run the same day.

Files: `runs.txt` (series log), `frame_lows.txt` (`tools/frame_lows.py --after 60`), `timeline.txt` (time-weighted FPS a
minute), `procs.txt` (the five busiest processes every 10 s).
