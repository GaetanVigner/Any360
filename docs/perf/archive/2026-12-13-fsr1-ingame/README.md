# FSR 1 in game: 720p + FSR 1 -> 1080p against the linear blit and against 1440p shown at 1080p

Any360 0.1.729 (7cf40824, branch `fsr-impl`: FSR 1 at present, opt-in) plus the `gfx_replay --present` tool commit, on
origin/main 0.1.726 (5bddf466). The titles' windows log "Any360 0.1.729 (7cf40824, modified)": the only uncommitted
change at their build was gfx_replay, which is not linked into the titles. Crackdown dfab703 (worktree
`F:\Crackdown\crackdown-fsr`, Release), The Simpsons Game 3aba5004 (`recomp-refresh`, build folder `out\build-fsr`,
RelWithDebInfo, ThinLTO, x86-64-v3). Windows 11, run 2026-12-13.

## Method

- Variants, in a visible window whose client area is held at exactly 1920x1080 (`fsr-ab.ps1`; every launch logs
  `swapchain 1920x1080, ... immediate, ... for a 1920x1080 window`):
  - (a) scale 1 (1280x720 frame) + the linear blit;
  - (b) scale 1 + FSR 1 (`ANY360_UPSCALE=fsr1`, sharpness 0.2 stops, the default); also (b0) at sharpness 0 (sharpest);
  - (c) scale 2 (2560x1440 frame) shown at 1080p by the linear blit (a downscale): the "native or better" reference.
    The renderer's scale is an integer 1-4, so true 1080p (1.5x) is not possible.
- Uncapped on every variant: `ANY360_PRESENT_MODE=immediate`, `--any360_gpu_vblank_hz=1000`, the game's own limiter off
  (Crackdown `--crackdown_frame_rate=0`; Simpsons `--vsync=false --frame_rate=0 --menu_frame_rate=0`). No variant sits
  on a cap (Simpsons c at 467 FPS on the RTX is GPU-bound: the batches 95% busy).
- Cores 0-7 (`--any360_cpu_affinity=0xFF`, "mask 0xFF" in every report) on both GPUs; RTX 5070 Ti (`-Device NVIDIA`, lane
  A) and the AMD Radeon iGPU (`-Device Radeon`, lanes A+B). The task fixed cores 0-7 for both GPUs, so the "small
  machine" here is the iGPU with 8 cores, not 2.
- 17 launches a title and GPU, alternating a b c b0 a b c a b c b0 a b c a b c: 5 of a, b, c and 2 of b0. Crackdown 120 s
  on the city route (`12:start ... 50:a`, about 3,750 draws a frame); Simpsons 200 s on `tools/any360-route.txt`, periods
  after 150 s (gameplay, about 460 draws a frame). `tools/frame_lows.py` (steady periods, rank test z), outputs in
  `frame_lows-*.txt`, the logs in `logs/`, the runs in `runs-*.txt`.
- GPU ms a frame: the report's "GPU per frame ... running the batches" does not include the present (the gamma pass,
  FSR and the blit run in the presenter's command buffer). The total is from the system's count instead: GPU% (system)
  x 10 / FPS. Simpsons c on the RTX gives unusable system GPU% (0% to 246% from period to period), so only its batches.

## Results (steady periods: FPS median; 10% and 1% lows median; CPU% of a core and GPU% mean; private memory mean)

### The Simpsons Game

| GPU | Variant | FPS | 10% low | 1% low | CPU% | GPU% | GPU ms a frame: batches / total | Private MB |
|---|---|---|---|---|---|---|---|---|
| RTX 5070 Ti | a linear | 761.1 | 641.9 | 513.2 | 275 | 51 | 0.42 / 0.67 | 2495 |
| | b FSR 1 | 760.1 | 637.5 | 504.9 | 276 | 57 | 0.43 / 0.75 | 2495 |
| | b0 FSR 1, sharpness 0 | 746.0 | 622.4 | 505.0 | 272 | 56 | 0.43 / 0.75 | 2520 |
| | c scale 2 | 467.1 | 455.1 | 419.1 | 176 | (95 batches) | 1.88 / n.a. | 2744 |
| Radeon iGPU | a linear | 100.2 | 99.0 | 93.8 | 59 | 99 | 8.79 / 9.97 | 2495 |
| | b FSR 1 | 74.9 | 74.0 | 69.9 | 49 | 100 | 8.77 / 13.42 | 2509 |
| | b0 FSR 1, sharpness 0 | 74.7 | 74.0 | 68.5 | 52 | 100 | 8.78 / 13.40 | 2512 |
| | c scale 2 | 18.2 | 18.1 | 17.9 | 30 | 100 | 53.31 / 53.8 | 2705 |

Rank tests, a against b: RTX FPS z +0.32, 1% low z +1.62 (no difference), GPU% z -5.69 (real: +6 points);
Radeon FPS, 10% and 1% lows z +6.06 (real: -25%).

### Crackdown

| GPU | Variant | FPS | 10% low | 1% low | CPU% | GPU% | GPU ms a frame: batches / total | Private MB |
|---|---|---|---|---|---|---|---|---|
| RTX 5070 Ti | a linear | 175.1 | 145.3 | 130.9 | 318 | 48 | 2.60 / 2.77 | 2356 |
| | b FSR 1 | 171.2 | 143.0 | 129.1 | 319 | 49 | 2.60 / 2.86 | 2384 |
| | b0 FSR 1, sharpness 0 | 168.4 | 143.2 | 130.5 | 314 | 48 | 2.60 / 2.86 | 2387 |
| | c scale 2 | 107.8 | 102.2 | 95.8 | 208 | 86 | 7.84 / 7.97 | 2940 |
| Radeon iGPU | a linear | 22.3 | 22.1 | 21.7 | 56 | 98 | 42.77 / 43.9 | 2358 |
| | b FSR 1 | 20.8 | 20.6 | 20.4 | 50 | 99 | 42.67 / 47.8 | 2368 |
| | b0 FSR 1, sharpness 0 | 20.7 | 20.6 | 20.4 | 50 | 99 | 42.88 / 47.8 | 2370 |
| | c scale 2 | 5.7 | 5.7 | 5.6 | 30 | 100 | 172.94 / 175 | 2955 |

Rank tests, a against b: RTX FPS z +2.14 (-2.2%, at the edge), 10% low z +1.57, 1% low z +1.25 (no difference), GPU%
z -1.56; Radeon FPS and lows z +6.65 (real: -6.7%). Crackdown on the RTX is CPU-bound (the command processor's thread),
so FSR's GPU time barely shows. Crackdown's c on the Radeon reached fewer draws a frame (about 3,180 against 3,750): at
5.7 FPS the route does not reach quite the same place.

### FSR's cost

The batches are the same with and without FSR; the present grows by:

| | RTX 5070 Ti | Radeon iGPU |
|---|---|---|
| In game (total minus batches, b - a) | +0.08 ms (Simpsons), +0.09 ms (Crackdown) | +3.45 ms (Simpsons), +3.9 ms (Crackdown) |
| gfx_fsr_bench, 1280x720 -> 1920x1080 (archive 2026-12-12-fsr1) | +0.066 ms | +3.48 ms |

Memory: +0 to +30 MB private (the two window-size RGBA8 images are 15.8 MB of video memory). CPU: unchanged on the
RTX; lower on the Radeon only because fewer frames are made. Sharpness 0 costs the same as 0.2 (it changes a constant).

CPU-path frames: every frame of the three replayed captures is a GPU frame (`replay.log`: "GPU frame"); neither title
presented a CPU frame on these routes, so the CPU path was not exercised in game.

## Images (docs/img/fsr1-ingame-*.png)

One frame captured in game (`--any360_gpu_capture`, RTX, scale 1), replayed by `gfx_replay --present 1920x1080
--fsr-sharpness 0.2,0` at scale 1 (a, b, b0) and scale 2 (c): the same frame through the window path, so the crops
match exactly. Shown 2x, nearest. `*-sharpness.png`: b at 0.2 against 0.

- `fsr1-ingame-crackdown-hud.png` (ammo counter), `-icons` (skill icons), `-title-text` ("Press START"), `-logo-edge`
  (title logo), `fsr1-ingame-simpsons-text` (bag lettering), `-outlines` (cel outlines).

Edge energy (mean absolute neighbour difference of the crop's luma) and PSNR against c (QUALITY.md):

| Crop | PSNR a vs c (dB) | PSNR b vs c | PSNR b0 vs c | Edge energy a | b | b0 | c |
|---|---|---|---|---|---|---|---|
| crackdown-hud | 31.24 | 31.22 | 29.79 | 10.2 | 15.0 | 16.9 | 11.5 |
| crackdown-icons | 31.03 | 30.06 | 29.07 | 7.3 | 11.1 | 12.8 | 9.9 |
| crackdown-title-text | 30.06 | 31.81 | 31.81 | 7.3 | 8.0 | 8.1 | 8.0 |
| crackdown-logo-edge | 37.77 | 33.57 | 31.82 | 10.7 | 14.2 | 15.9 | 11.3 |
| simpsons-text | 31.98 | 28.44 | 27.71 | 18.9 | 24.8 | 26.2 | 20.9 |
| simpsons-outlines | 34.31 | 32.39 | 32.08 | 10.7 | 12.9 | 13.3 | 11.7 |

Read: b's edges are as sharp as c's or sharper (edge energy above c on 5 crops of 6: RCAS over-sharpens a little), and
text and HUD read crisper than a, close to c. FSR does not bring back detail 720p does not hold (the ammo bar's stripes,
fine texture): c keeps it, so b is not nearer c by PSNR (its sharpened edges differ from c's true ones); only the
title text, a large clean shape, is nearer c. Sharpness 0 adds more edge (and more halo) for no gain: 0.2 is the better
default.

## Verdict

- RTX 5070 Ti (the usual machine): decent. FSR 1 costs 0.08-0.09 ms a frame, no difference in the 1% lows and none in
  FPS on Simpsons (-2.2% on Crackdown, at the edge of the rank test), about +20 MB; it looks clearly sharper than a and
  approaches c on text, HUD and outlines, at about 1.6x c's frame rate (c costs 3 to 4.5x the batches).
- Radeon iGPU (2-CU desktop iGPU, the small machine): not decent as a default. FSR costs about 3.5-3.9 ms a frame, the
  same as the bench: -25% FPS on Simpsons (100 -> 75), -7% on Crackdown (22.3 -> 20.8), both real. It is still 4x
  cheaper than c. On a GPU this small it is a choice for the player, not a default.
- So FSR 1 at 720p -> 1080p meets "costs close to a, clearly sharper than a, approaching c" on a discrete GPU, and fails
  the cost half on the iGPU. Keep sharpness 0.2.
