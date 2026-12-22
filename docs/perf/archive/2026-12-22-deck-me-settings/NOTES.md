# Mirror's Edge on the Steam Deck: render settings (2026-12-22)

Same Deck, build, route and method as docs/perf/archive/2026-12-22-deck-structured-jumps (Mirror's Edge 0.1.1046,
route2 replay, uncapped, `ANY360_GPU_ROBUST=1`, Desktop Mode, 15 W APU cap, structured jumps at their RADV default).
3 variants, 5 alternating launches of 120 s each (gameplay from ~60 s), run as a user unit (`systemd-run --user`: a
process started over ssh dies with the ssh session). `run_ab.sh` is the runner.

| | scale 1 (720p + the game's 2x MSAA) | + FSR 1 to the 1280x800 window (sharpness 0.2) | scale 2 + host MSAA 4 (launcher 0.3.5 defaults) |
|---|---|---|---|
| steady FPS mean / median / min | 67.9 / 67.9 / 63.3 | 67.7 / 68.2 / 63.3 | 19.5 / 19.6 / 18.6 |
| 10% low mean | 59.8 | 59.5 | 18.0 |
| 1% low mean / min | 47.7 / 43.6 | 47.1 / 41.8 | 16.9 / 14.3 |
| dips: 1% low, slowest frame | 35.8, 31.9 ms | 36.7, 29.4 ms | 14.2, 72.2 ms |
| GPU busy / sclk (of 1600) | 100% / 1261 MHz | 99% / 1265 MHz | 99% / 1574 MHz |
| APU W (cap 15) / temp | 14.4 / 66 C | 14.5 / 66 C | 14.0 / 68 C |
| CPU per thread / clock | 56% / 2812 MHz | 57% / 2794 MHz | 32% / 2411 MHz |
| RSS | 1352 MB | 1349 MB | 1371 MB |

- FSR 1 costs nothing measurable (FPS z -0.02, 1% low z +0.78). It stays the cheap way to fill the Deck's 1280x800.
- Scale 2 + MSAA 4 divides the frame rate by 3.5 (z 6.06 on every measure). With the CPU less busy, the power budget moves to
  the GPU (sclk 1574 MHz against 1261), and it is still far from 30 FPS. The launcher's Deck default is now scale 1 and MSAA
  off (Any360Launcher main 77adb72, not published yet). 0.3.5 users who open the store get 2x / MSAA 4 for Mirror's Edge.
- At scale 1, the GPU runs at ~1.26 GHz because the CPU takes part of the 15 W: saving CPU work would raise the GPU clock.
