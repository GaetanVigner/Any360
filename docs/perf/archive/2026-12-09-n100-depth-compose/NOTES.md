# Depth bands composed on the GPU (N100 step 1)

Crackdown's city resolves its 1280x720 depth in four predicated-tile bands that overlap (rows -32..455, 0..487, 448..687, 480..719) and land in any order. A newer band erased the older one under it, losing rows 456-479, so no GPU source matched the depth texture: it was read back, waited on and uploaded every frame (19699000, 1280x720, 4 ms an upload). The renderer now keeps an older band that reaches below the new one (overlaid) and composes the texture from every band over it, the newest winning each row.

- In game: Crackdown dfab703 city, 120 s launches, 5 base (Any360 0.1.599, f5bfa78) v 5 fix, interleaved, records off. `summary.txt` holds the medians of each launch's last diagnostics-off line (median frame, 10% / 1% lows in FPS, textures ms a frame, GPU ms a frame, CPU % of a core, private MB).
  - NVIDIA 1440p: median 24.9 -> 10.2 ms (40 -> 98 FPS), lows 38.5 / 36.0 -> 91.9 / 87.1 FPS, textures 19.1 -> 4.6 ms.
  - Radeon iGPU 1440p (cores 8-15): 182.9 -> 166.1 ms, textures 136 -> 75 ms; the GPU is 98% busy.
  - Radeon iGPU 720p, 2 cores (0x300): 56.2 -> 46.0 ms (17.8 -> 21.7 FPS), lows 17.2 / 16.3 -> 21.3 / 20.7 FPS, textures 39.6 -> 17.6 ms; +50 MB.
  - Crashes (crash= column): the TileOps segment overflow in 0x826CD9F8, on both sides, more often the faster the game runs; fixed separately.
- Replay: a city capture (60 kicks, 20 presented frames), base v fix, NVIDIA and Radeon, scale 1 and 2: 0 of 80 frames differ; `replay.txt` holds the times (textures 323.9 -> 146.7 ms on NVIDIA at scale 1).
- Tests: gfx_render_tests "depth texture over a band from above" and "three overlapping bands".
