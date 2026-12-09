# The title's 2x MSAA drawn as one sample (N100 step 2)

An opt-in, off by default (it gives up the title's edge smoothing): `GraphicsOptions::guest_msaa_one_sample`, `VulkanRenderer::SetGuestMsaaOneSample`, `ANY360_GUEST_MSAA_ONE_SAMPLE=1`, `gfx_replay --guest-msaa-one-sample`. A guest 2x pass is drawn as views with sample 0's layer alone (view mask 1, at the console's position of sample 0); what reads sample 1 reads sample 0 (copies of the layers into the rows, the views resolve, depth resolves from a layer), and the rows loaded into the layers fill layer 0 alone. A resolve averaging the samples gives sample 0; a "one sample" depth resolve is what it was. 4x MSAA (drawn as rows and columns) is unchanged.

- Test: gfx_render_tests "2x MSAA drawn as one sample" (both renderers side by side: a rectangle whose edge falls between column 32's samples; with both samples its sample rows alternate and its averaged resolve lies between lit and unlit, with one every pixel's sample 1 is its sample 0 and the resolve is lit; every other sample and resolved pixel the same).
- Replay of a city capture (Crackdown 720p, 21 frames), `replay_bench.txt` (ms are a pass of the 21 frames): GPU a frame, Radeon iGPU views 44.3 ms, rows (ANY360_2X_AS_ROWS=1) 32.3, one sample 30.3 (draws 31.5 -> 18.4); NVIDIA 2.46, 1.85, 2.16. Off: NVIDIA frames identical to before; on: `edge_off_on.png` (4x zoom: the edges step), `quadrant_off_on.png`.
- In game: Crackdown dfab703 city on Any360 50d56e1 + this change, 120 s launches, 5 off v 5 on interleaved, records off, no crash. `summary.txt` (median frame, 10% / 1% lows in FPS, textures ms, GPU ms, CPU % of a core, private MB):
  - NVIDIA 1440p: 10.3 -> 9.3 ms, lows 94.6 / 92.4 -> 101.1 / 98.2 FPS, GPU 7.3 -> 5.7 ms.
  - Radeon iGPU 1440p (cores 8-15): 167.0 -> 115.8 ms (6.0 -> 8.6 FPS), GPU 163.9 -> 113.3 ms.
  - Radeon iGPU 720p, 2 cores (0x300): 47.0 -> 35.7 ms (21.3 -> 28.0 FPS), lows 20.3 / 19.2 -> 25.8 / 24.4 FPS, GPU 41.7 -> 28.1 ms; memory the same.
- The Radeon replays are not deterministic (base included: black blocks over rows 0-245, a separate bug), so the image checks are NVIDIA's.
