# The bench's xma scene: expected values, checks and its baseline (2026-12-01)

Commits 9d9cd04 and 6f0f68d (the XMA2 encoder, the xma scene's sound engine, `--scene xma`). Executable built at
6f0f68d (`out/bench-xma-run`), lane A lock held for every run.

## Expected values and checks

- `write-expected.log`: `--scene xma --frames 240 --write-expected bench/expected/xma.txt` on 0xFF + NVIDIA.
  Command stream 1ccb7ca5dab86db3 (the city's: the scene adds no draw), audio b26a8a69f160175d (256 audio frames,
  decoded on FFmpeg's C paths).
- `check-NVIDIA.log`, `check-Radeon.log`: `--check` on each GPU, 0 failing checks on both: the same command stream and
  audio hashes, 0 voices short of 256 samples, 195 input buffers refilled in 256 audio frames, the last frame 0 and 1
  of 255 from the expected picture.

## Baseline: xma against city, 5 launches each, alternating, 1200 frames, uncapped (`summary.txt`, `run-*.log/json`)

| Profile | Scene | FPS (median of 5) | 1% low (median) | CPU% | GPU% | Audio callback a frame |
|---|---|---|---|---|---|---|
| 0xFF + NVIDIA | city | 766.6 | 493.0 | 324-339 | 7-9 | - |
| 0xFF + NVIDIA | xma | 770.9 | 512.1 | 328-352 | 8-9 | 0.171-0.216 ms |
| 0x3 + Radeon | city | 277.0 | 187.6 | 166-194 | 42-44 | - |
| 0x3 + Radeon | xma | 269.7 | 180.9 | 170-194 | 43-44 | 0.238-0.665 ms |

- The 32 voices cost the audio thread 0.17-0.22 ms of each 5.33 ms audio frame on lane A (3-4% of a core: about 94
  XMA frames decoded and 32 kicks a 256-sample frame), 0.24-0.67 ms on two cores, where it shares them with the title
  and the renderer. No voice was ever short in any run.
- The frame rate does not move measurably on either profile (the audio runs on its own thread, at the audio clock).
  The scene is the baseline for XMA work on the decoder (`layer/sys/src/xma.cpp`): its figure is the audio callback
  time, with no voice short.
- "System calls a frame" in the xma scene includes the audio thread's XMA calls (about 6,000 a second) divided by the
  video frames, so it falls as the frame rate rises; compare it only at equal frame rates.
