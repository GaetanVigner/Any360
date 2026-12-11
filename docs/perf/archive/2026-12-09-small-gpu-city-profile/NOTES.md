# Crackdown's city on the small GPU: where the GPU time goes, and two fixes to the tools that measure it (2026-12-09)

Any360 0.1.606 (50d56e1) plus this change. The Crackdown city capture of the N100 depth-band step (60 kicks, 20
presented frames, 720p, guest 2x MSAA in predicated tiles), `gfx_replay --bench --repeat 3`, cores 8-15, scale 1,
the last pass. NVIDIA = RTX 5070 Ti, Radeon = the Ryzen 7800X3D's 2-CU iGPU (the small profile's GPU).

## GPU ms a frame by kind (no per-draw time stamps)

| | Radeon, views (default) | Radeon, rows | NVIDIA, views | NVIDIA, rows |
|---|---|---|---|---|
| all | **41.1** | 30.3 | 2.29 | 1.74 |
| draws | 28.4 | 23.9 | 1.04 | 1.02 |
| MSAA resolves (the layers' copies) | 5.9 | 0 | 0.51 | 0 |
| texture copies | 2.3 | 2.2 | 0.16 | 0.17 |
| resolves | 2.1 | 1.8 | 0.20 | 0.17 |
| depth resolves | 1.3 | 1.5 | 0.13 | 0.13 |
| other, write-backs | 1.0 | 1.0 | 0.22 | 0.22 |

The totals were the same within 0.1% over two launches, each kind within 1.5%. The raw files `radeon-views.txt`, `radeon-rows.txt`,
`nvidia-views.txt` and `nvidia-rows.txt` come from the replay before its fix (below): their "a frame" figures are a
pass's 20 frames.

- The in-game figure of the depth-band step (Radeon 720p on 2 cores, "GPU 40.9 ms") is this 41.1 ms: the frame is
  GPU work, not a CPU wait.
- **Against 2026-11-16 (17.9 ms a frame on another city capture, 60 FPS, before 2x MSAA was drawn as views): views
  account for 10.8 ms of the 23.2 ms between the two.** Rows (`ANY360_2X_AS_ROWS=1`) give back the per-draw times of
  that day on the Radeon: the world shader 6A6A 10.8 us a draw (10.1 then), the depth pass 694E 2.6 us (2.65). Views
  cost the Radeon 10.8 ms a frame (+36%): the layers' copies (5.9 ms) and the draws themselves (+4.5 ms). On NVIDIA
  they cost 0.55 ms (+32%), nearly all of it copies. The other 12.4 ms are not explained. This capture has more work
  a frame than that one (about 3160 draws against 2320, 633 of the world shader against 339, 40 resolves against
  33), which would fit, but the old capture is gone and the same frame was not replayed on both builds.
- Rows put both samples at the pixel's x (2026-11-26-2x-msaa-views: Mirror's Edge's walls went black): they are not
  an option. What takes the views' cost away while keeping the console's sample positions is a design question for
  the owner (the report of this step).
- Full-screen passes on the Radeon (1x passes, timed without distortion): the shadow pass F97F 3.6 ms a frame,
  B3D1 2.3 ms, 9147 1.65 ms: 7.6 ms, 18% of the frame. A draw of each costs what it did on 2026-11-16 (1.86, 1.18,
  0.85 ms against 1.96, 1.13, 0.87).

## By pixel shader (`ANY360_DRAW_TIMING=1`, after the fix)

`radeon-views-draw-timing.txt`, `nvidia-views-draw-timing.txt`. With a time stamp between the draws, the draws of
passes drawn as views take more GPU time: 37.6 instead of 28.4 ms a frame on the Radeon, 4.46 instead of 1.04 on
NVIDIA. Drawn as rows they do not (23.9 both ways on the Radeon, `radeon-rows-draw-timing.txt`); why the drivers
slow down there was not looked into. The per-shader times of 2x passes are upper bounds; read the kinds without the
variable.

## Tool fixes in this change

1. **`ANY360_DRAW_TIMING` wrote a query twice without a reset.** A draw set up before its batch's command buffer
   began took query 0; beginning the batch then emptied the batch's timing list, so the next draw took query 0 again.
   The first draw's time was lost and the validation layer reported `VUID-vkCmdWriteTimestamp2-None-03864` (20 in one
   pass of the city). In a pass drawn as views a time stamp also takes one query a view, which the next draw's query
   overlapped. The list now empties when the batch's results are read, and a draw in a pass drawn as views takes two
   queries. `gfx_render_tests` "draw timing": 3 draws at 1x and 2 drawn as views, twice. Before: 8 of 10 draws timed,
   4 validation messages on each GPU. After: 10 of 10, 0 messages.
2. **`gfx_replay --bench` divided by the reference frames**, of which a capture made in game has none: every "ms a
   frame" was a pass. It now divides by the frames the pass presented (`49.494 ms a frame over 20 frames`).

## Left open

- On the Radeon with views only, "copying ... of guest memory" reads millions of ms: the upload's first time stamp
  comes back 0 (the batch's own stamps are right). Not found; it touches no other figure.
