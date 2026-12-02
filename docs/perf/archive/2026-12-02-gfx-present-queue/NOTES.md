# 2026-12-02: present no longer stalls the batch queue

## What was seen

A Crackdown launch logged "swapchain out of date (resize)" at startup (run 535). After that, a batch took 7-10 ms
from submission to completion, against 0.3-1 ms with the same GPU work.

## Reproduction in the bench

There are two new bench options:

- `--startup-resize`, with `--window`: during the first second the window is resized to 3/4, minimized, restored,
  then given its size back, using SDL calls.
- `--present-immediate`: the swapchain presents without waiting for vblank.

Each frame-report period now logs these lines:

- `batches: N, submit to completion X ms on average; swapchain recreated N times`;
- the window's flags (hidden, minimized, occluded, input focus).

On this machine during the session, a windowed run had these properties:

- It presented at about 4 Hz in FIFO: median frame 251 ms. The window was visible, not occluded, and had focus, so
  the display or compositor was pacing vblank slowly. `--present-immediate` ran freely.
- Each batch waited for the display: 760 ms submit-to-completion on average.
- This happened with or without the startup resize. The old build b6686b4 shows the same 4 FPS.
- In Crackdown, at a 60 Hz vblank, the same wait is the 7-10 ms.

## Cause

`Presenter::PresentWith` acquired the image with a semaphore, then submitted its copy on the device's single queue,
waiting on that semaphore. In FIFO the acquire semaphore signals only when the presentation engine releases the
image, around vblank. Every batch the renderer submitted after the present queued behind that wait.

The startup recreate is not needed for the wait. What a recreate changes is when the stall starts: a fresh swapchain
with every image free hides it at first. That is why the in-game A/Bs saw it after "out of date".

## Fix

The acquire now signals a fence (`acquired_[slot]`, a `VkFence`). The presenter waits on that fence on the CPU and
resets it. The present submit then waits on no semaphore.

- **Queue:** it never holds anything for the display.
- **Presenting thread:** it still waits for a free image, as FIFO pacing requires.
- **Frame rate:** unchanged.

Rejected alternatives:

- A second queue for the present: more objects and cross-queue sync for the same result.
- Dropping frames when no image is free: changes the pacing that titles see.

## Results

The test in `tests.txt` (`gfx_present_queue_tests`, in the suite and in its validation pass on both GPUs) times an
empty batch submitted after each FIFO present:

| GPU | Before, median | After, median |
|---|---|---|
| NVIDIA | 251.7 ms (fails) | 0.08 ms |
| Radeon | 0.885 ms | 0.10 ms |

The A/B in `summary.txt` and `ab-*.log` was windowed, on NVIDIA with cores 0-7, 240 frames, 3 launches a cell,
alternating. All launches end on the bench's 20 s timeout because of the 4 Hz display; the per-period lines are what
is compared.

| Build | Without startup resize | With startup resize |
|---|---|---|
| Before | 763.9 ms | 761.2 ms |
| After | 0.94 ms | 0.94 ms |

- **Rank test:** 6 v 6, the launches fully separated, p = 0.002.
- **Frame rate:** 3.9 FPS in every cell, set by the display, unchanged.
- **Process memory:** unchanged (1089-1092 MB private).

`mode-fifo-after.log` and `mode-immediate-after.log` are the FIFO and immediate runs after the fix.

## Left open

While minimized, the bench recreates the swapchain every frame (38-49 recreations in the startup sequence), each one
with a `vkDeviceWaitIdle`. Presenting nothing at a zero extent, instead of recreating, is a separate change.
