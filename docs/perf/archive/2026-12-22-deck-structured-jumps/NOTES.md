# Structured jumps on the Steam Deck: A/B on Mirror's Edge (2026-12-22)

First Any360 measurement on real Deck hardware. Asked by gpu-opt-shaders: is `ANY360_STRUCTURED_JUMPS=1` (forward
jumps as guards, the RADV default since 0.1.1036) at least as fast as `0` on the Deck?

## Setup

- Steam Deck OLED (board Galileo), SteamOS 3.9.8, kernel 7.2.15-valve1, RADV VANGOGH (system Mesa 26.2.0-devel),
  Desktop Mode (KWin Wayland; SDL picked Wayland), screen 800x1280 at 90 Hz, on AC, battery 93-100%.
- APU power caps 15 W / 15 W (default), GPU DPM `auto`, CPU governor `powersave` + EPP `balance_performance`, no
  power profile exposed. Steam client running. Idle inhibited per launch (`systemd-inhibit --what=idle`); screen lock off.
- Mirror's Edge, MirrorsEdgeRewrite origin/main 4c68704 on Any360 ef03a0c2 (0.1.1046), Linux release build (WSL
  Ubuntu 20.04, clang-20, SDK `~/lx/burnout-sdk`), run from `~/any360-tests/me/build-1046` (not the Flatpak), game
  files read from the launcher's activated folder, user data reset from the same seed before every launch.
- Route2 replay (`--any360_input_replay=route2.a360input --any360_input_record_from=0`), uncapped
  (`--mirrorsedge_frame_rate=0 --any360_gpu_vblank_hz=1000`, `ANY360_PRESENT_MODE=immediate`), `ANY360_GPU_ROBUST=1`,
  scale 1, no host MSAA (the game's own 2x MSAA), no FSR. 130 s a launch, 5 alternating launches a variant.
- `scripts/run_ab.sh` (the runner, also sampling GPU busy %, sclk, APU W, temperature, RSS, per-core CPU % and MHz
  every second into `runs/*.usage.txt`, power/display state per launch in `runs/*.state.txt`), `scripts/me_common.sh`.

## Result (`frame_lows.txt`)

| | jumps 0 | jumps 1 |
|---|---|---|
| steady FPS mean / median / min (30 periods) | 67.1 / 67.2 / 62.5 | 67.6 / 67.7 / 62.9 |
| 10% low mean / median / min | 58.8 / 59.1 / 52.0 | 59.5 / 59.6 / 53.7 |
| 1% low mean / median / min | 46.6 / 46.8 / 40.6 | 47.3 / 47.8 / 44.6 |
| dips: 1% low mean, slowest frame mean | 36.7, 30.9 ms | 36.7, 30.1 ms |
| CPU % of a core / GPU % (runtime) | 395 / 98 | 394 / 97 |

Rank tests (0 against 1): steady FPS z -1.01, 10% low z -0.92, 1% low z -1.49, dips z -0.52: 1 is at least as fast
as 0, within the launches' spread. The RADV default stays on.

## Where the frame goes (gameplay, t = 65-128 s of every launch, `runs/*.usage.txt`)

| | jumps 0 | jumps 1 |
|---|---|---|
| GPU busy (sysfs) | 98% | 98% |
| GPU clock (sclk, of 1600 MHz) | 1300 MHz | 1307 MHz |
| APU power (of the 15 W cap) | 14.5 W | 14.5 W |
| CPU per core (8 threads) | 53-61% | 54-64% |
| CPU clock (of 3500 MHz) | 2810-2832 MHz | 2790-2818 MHz |
| RSS | 1355 MB | 1351 MB |
| temperature | 66 C | 66 C |

Mirror's Edge on this route at 720p is GPU-bound on the Deck, and the GPU is power-limited: the APU sits at its
15 W cap, the GPU at 1.3 of its 1.6 GHz, the CPU at 2.8 of 3.5 GHz. GPU work saved turns into FPS; CPU work saved
also frees power for the GPU. Private memory reads 0 MB on Linux (not measured there); RSS is given instead.
