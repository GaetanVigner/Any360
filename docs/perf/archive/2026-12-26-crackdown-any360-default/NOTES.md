# Crackdown: Any360 by default against ReXGlue, and Any360's GPU alone (2026-12-26)

## Question
Can Crackdown's port run Any360 by default: Any360's GPU, and every system group but input on any360::sys? The rule was to switch only if it is correct and not slower.

## Setup
- Exe: Crackdown port2 884eed5 = fork/main 5d8ce33 plus:
  - 1a1ee7e: Any360's GPU and seven groups by default;
  - 47be2cb: the lock binds;
  - 08de47e: one player;
  - 884eed5: qsort and QueryPerformanceCounter, unchecked.
  It is built on Any360 0.1.1498 (140e8813) and copied to bench-l1498, SHA-256 610CDD5488F34F8931CDFD37901E93E74421F44504E6C89076B8AD42B7D145F7. Both arms of both series ran this exe.
- Machine: RTX, game affinity 0x0F00 (2 cores + SMT).
- Lock: one `-Lane AB` machine-lock hold for each series, with no cores or lot held (timed-lock rule, 2026-12-26).
- Launches: minimized, 135 s each, alternating off, on, on, off. The window is 70-130 s.
- Uncapped: `--crackdown_frame_rate=0 --vsync=false --any360_gpu_vblank_hz=1000`, and every run shows "not capped".
- Same work at x2:
  - `--resolution_scale=2` drives both renderers: ReXGlue logs "Internal render resolution: 100% 2560x1440", Any360 logs "render scale 2".
  - No host MSAA, two tiles (`--crackdown_single_tile_scene=false`).
- Input is on any360::sys in every arm, because the scripted route needs it.

## Arms
- off, both series: ReXGlue's GPU and kernel, with only input on any360::sys.
  - `--any360_gpu=false --any360_d3d_native_draws=false --any360_d3d_native_refcounts=false`: Any360's D3D natives need its GPU.
  - The XDK natives stay on.
- on, sysdef: `--any360_gpu=true --any360_sys_groups=all`. The log line reads "stateless, files, objects, threads, memory, xam, input, audio on any360::sys": the seven default groups plus input.
- on, sysgpu: `--any360_gpu=true --any360_sys_groups=input`. Only the GPU differs from off.

## Results
The figure is the port's guest frames line, the mean of the six 10 s periods in the window. The 1% lows are per period, and PC freezes were present on this machine.

| series | off (ReXGlue) | on (Any360) | on / off |
|---|---|---|---|
| sysdef (GPU + 7 groups) | 112.7, 107.8 (mean 110.2); 1% low 14-20 | 86.3, 86.3 (mean 86.3); 1% low 9-12 | 0.78 |
| sysgpu (GPU only) | 120.2, 123.6 (mean 121.9); 1% low 14-19 | 85.7, 85.1 (mean 85.4); 1% low 9-12 | 0.70 |

- Disturbances:
  - The sysdef series had no disturbed launch.
  - In the sysgpu series, on 2, on 3 and off 4 were marked DISTURBED: about one core of outside load, from claude and opera processes, in both arms (procs.txt, disturbed.txt). They were kept, because `-Order` replaces nothing.
- Untimed captures followed the sysdef series and are not counted: the "off" capture was not written, because ReXGlue's GPU cannot capture.
- Two launches an arm is the bench budget's 2+2, not the 5-a-variant A/B with a rank test. The direction is clear (every "on" period is under every "off" period in the window), but the exact ratio is approximate.

## Conclusion
- Any360's GPU alone costs at least the whole difference: 0.70 against 0.78 with the seven groups as well, on one exe. That the seven groups cost nothing rests on a comparison across the two series, whose off arms differ by about 11% (110.2 and 121.9 FPS, an hour apart). It is not measured. A direct 2+2 is needed before the groups go on by default: ReXGlue's GPU with the seven groups, against ReXGlue's GPU with its kernel.
- The switch (1a1ee7e) is not pushed to Crackdown's main: it is slower.
- The graphics side goes to the library owner (F123: the 1280x240 resolve waits, MSAA resolves, occlusion queries).
- Any360's per-frame line in the "on" arm: 41 resolves on the GPU, 21 read back, 22 written back later, and 12.76 MB of byte swapping a frame.
- The ReXGlue arm's frame report gives no CPU % or GPU %.

## Files
- sysdef/ and sysgpu/:
  - ab.txt: the series log, with the guest FPS periods of each launch;
  - runs.txt;
  - procs.txt: outside load every 10 s;
  - each launch's full log (off-N-crackdown_NNN.txt, on-N-...);
  - sysgpu/disturbed.txt.
