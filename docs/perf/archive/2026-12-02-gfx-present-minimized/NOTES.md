# 2026-12-02: a minimized window has no swapchain, and nothing is presented

## What was seen

The present-queue step's `--startup-resize` runs recreated the swapchain 38-49 times in under a second. A minimized
window kept its swapchain:

- **NVIDIA:** each acquire returned "out of date". The caller then recreated the swapchain, with a
  `vkDeviceWaitIdle`, and the same thing happened at the next frame.
- **Radeon:** presents to the minimized window kept succeeding, at the display's FIFO rate.

## Fix (`vk::Presenter`)

- **Resize at a zero extent:** the swapchain is destroyed instead of kept.
- **Present while minimized:** a present returns true without doing anything when there is no swapchain and the
  surface extent is zero. When the extent comes back, it recreates the swapchain once, at the size the last
  `Resize` asked for.
- **"Out of date" while minimized:** an acquire or present that is out of date while the window is minimized lets
  the swapchain go (one recreation) and returns true. When the window is not minimized, it still reports the error,
  and the caller recreates the swapchain as before.
- **Radeon, which never reports "out of date":**
  - The surface extent is read every 16th present while a swapchain is up.
  - Without a swapchain, it is read at every present.
  - Each read costs 77 ns on NVIDIA and 20 us on the Radeon: every frame would be 0.6% of a core at 300 FPS, and
    every 16th costs 1.3 us a frame.
- **Counter:** `recreations()` counts the swapchain recreations.
- **Bench:** it logs `recreations()`, and gains `--minimized`, which minimizes the window 300 ms after it opens.

## Results

**Unit test** (`gfx_present_queue_tests`, minimize/restore case, `tests.txt`):

- **Before:** fails on both GPUs.
  - NVIDIA: every present fails "out of date".
  - Radeon: the presents reach the minimized window.
- **After:** on both GPUs, minimized gives 30 of 30 true, 0 presented, 0 recreations; restored gives 10 presented
  and 1 recreation.

**A/B with `--window --minimized`**: 5 v 5, alternating, per run the median over its report periods. Other sessions'
builds were running on cores 8-15. Details in `summary.txt` and `ab-*.log`.

| Lane | Measure | Before | After |
|---|---|---|---|
| Lane A (cores 0-7, NVIDIA, 12000 frames) | swapchain recreations | 11440 | 2 |
| | FPS | 254 | 645 |
| | 1% low | 201 | 552 |
| | median frame | 4.00 ms | 1.60 ms |
| | CPU % of a core | 253 | 339 |
| | CPU % of a core per FPS | 1.00 | 0.52 |
| | private memory | 1074 MB | 1037 MB |
| Small lane (cores 0-1, Radeon, 4000 frames) | FPS (FIFO-paced, display at ~4 Hz) | 6.7 | 283 |
| | 1% low | 3.8 | 185 |
| | median frame | 247.6 ms | 3.56 ms |
| | CPU % of a core | 97 | 191 |
| | private memory | 1042 MB | 948 MB |

- Every difference has p = 0.008, except the swapchain count on the small lane, 2 in both.
- The small lane's before runs end on the bench's 120 s timeout.
