# Split/Second: XDK natives and the D3D wait step, timed 2+2 (2026-12-26)

```text
Split/Second timed 2+2, 2026-12-26 10:20-10:44, build-1324 (Any360 0.1.1391, port 1254216), NVIDIA, game cores 0xFF,
one -Lane AB hold per series, uncapped (--vsync=false, vblank 1000 Hz, immediate present), render scale x2 + MSAA 4x,
race_route.rec, 150 s a launch. Builds were running before and after the window. PC freezes present.
Dropped: natives run01-off (10:20:58-10:23:25), during fn-handler's 10:20-10:23 scan outside the lock and CoD's untimed launch;
replaced by bench-natives-normal-20261226-1041/run01-off (10:41:38).

frames presented a launch (sum of FPS x period):
  natives off: 14,519 (run04), 14,199 (replacement)        mean 14,359
  natives on : 14,404 (run02), 14,020 (run03)              mean 14,212   -1.0%
  wait spin  : 14,455 (run01), 14,178 (run04)              mean 14,317
  wait sleep : 13,859 (run02), 14,149 (run03)              mean 14,004   -2.2%
race (the last 30 s, 6 periods of 5 s): FPS / median frame / 1% low (PC freezes present)
  natives off: 42.9 / 19.35 ms / 8.8 ; 37.6 / 23.32 ms / 7.6
  natives on : 39.8 / 19.72 ms / 8.1 ; 36.5 / 22.08 ms / 7.9
  wait spin  : 44.0 / 18.52 ms / 9.5 ; 40.9 / 18.05 ms / 8.5
  wait sleep : 37.6 / 19.39 ms / 8.3 ; 37.8 / 20.72 ms / 7.6
Reading: natives on vs off within the spread of two launches (no gain measured). The wait step sleeping is not faster:
frames -2.2%, race FPS 37.7 against 42.5 (fn-handler's item 12: keep it spinning for this title, pending more launches).
The race runs at 35-44 FPS uncapped on the RTX at x2 + MSAA 4x: far from the 500 target; no 60 FPS limiter shows
(median frame 18-23 ms), so the ~63 FPS seen capped was the cap, not the game.
```

No build ran inside the AB hold (10:20:57-10:44): the runner's sonic06-1502 was waiting for the lock (its .ninja_log untouched since 02:57).
Per-launch lines: runs.txt. Logs kept on the machine: scratch/bind-ready-splitsecond/bench-natives-normal-20261226-1010, -1041, bench-sleep-normal-20261226-1031.
