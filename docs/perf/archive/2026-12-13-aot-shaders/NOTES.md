# AOT shaders and pipelines: where first-run time goes (2026-12-13)

Before any pack: `gfx_replay <capture> --gpu NVIDIA` on aot-shaders 56d7bd69 (first-run counters), no recipe store,
lane A (cores 8-11), RTX 5070 Ti. The driver's pipeline cache was left as it was (warm from earlier runs): creation
times below are a lower bound of a cold start. Logs: [first-run/](first-run/).

| capture | shaders analysed | translated (SPIR-V) | pipelines created (incl. compile threads) | translation share |
|---|---|---|---|---|
| Crackdown city | 108 in 2.5 ms | 112 in 60.8 ms | 88 in 144.8 ms | 29% |
| Crackdown interior | 116 in 2.2 ms | 120 in 67.8 ms | 93 in 144.8 ms | 32% |
| CoD BO ref_spawn3 | 243 in 8.8 ms | 248 in 278.0 ms | 181 in 13639.4 ms | 2% |
| Split-Second ss_race | 405 in 7.7 ms | 412 in 232.7 ms | 235 in 401.0 ms | 36% |
| TDU drive | 212 in 2.9 ms | 250 in 106.2 ms | 236 in 273.2 ms | 28% |
| Simpsons homer | 51 in 1.0 ms | 54 in 25.7 ms | 36 in 187.0 ms | 12% |

Translation share = translated / (analysed + translated + created).

- Analysis (AnalyzeUcode) is 1-9 ms: not worth shipping.
- SPIR-V translation is 26-278 ms per capture, 0.22-1.12 ms a shader: what a pre-translated pack removes.
- Pipeline creation is the rest, 145 ms to 13.6 s (CoD: 75 ms a pipeline even with a warm driver cache). A pack
  cannot ship it (driver blobs are never shipped); its recipes let warm-up create these pipelines before the first
  draw that needs them, and the graphics pipeline library session can prebuild its libraries from the pack's
  shader list.
- Next: the same split with the driver cache emptied (-Lane AB), then the three variants (no pack, recipes only,
  recipes + SPIR-V) on cold start to first frame, lows and dropped or late draws, NVIDIA and the Radeon 0x5000 profile.
