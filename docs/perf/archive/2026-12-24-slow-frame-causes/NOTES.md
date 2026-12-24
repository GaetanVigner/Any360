# The slowest frames, split by cause

State: built and tested on 059fb7c3; the whole suite not run; timed on a busy machine only. Off by default
(`any360_slow_frames`).

## Why

The report's slowest-frame line gives counters (command processor busy, textures, images, files). Of 549 slowest frames
in the logs at hand, 431 (79%) have none of them large enough to explain the frame, 260 of them on Fable II on the Radeon.

## What it prints

With each report, whether the diagnostics are on or not:

- one line for the slowest 1% of the period's frames, at most 32: how many by cause, and the screenshot frames left out;
- one line for each of the three slowest: the cause, the split of its duration, the card's time by kind, the counters.

The parts add up to the frame's duration. Each is measured; what no record covers is "unknown".

## How a frame is split

A frame is the time between two `Report()` calls on the renderer's thread, so that thread's time covers it exactly.

1. Its waits, by cause: free batch, read back, memexport, pipeline, present, submitter, screenshot, report.
2. Its work, less the textures, images and staging buffers the texture cache already timed.
3. Idle: what the command processor did at that moment (work, WAIT_REG_MEM).
4. Both idle: what the title's thread that submitted next did meanwhile (object, spin pacer, delay, D3D's GPU wait, file,
   allocation, else its code). Another thread of the title waiting then is not taken for a cause.

Each thread writes its waits of 5 us or more in its own ring (`sys/wait_lanes.h`, 1024 of them, 64 threads, 1.5 MB of
zeroed memory touched only by the threads that wait). Idle gaps under 5 us are summed and shown apart.

The cause is the part with the largest excess over the period's other frames, if it is half of the frame's excess or more;
else "unknown". A frame under 10% over the others is "as long as the others".

## The card's time

A batch keeps the number of the frame that submitted it and adds its time there when it ends, one or more frames later
(`CardFrames`, 64 frames). The line shows it once all the frame's batches have ended, else "card: not known". A frame that
waited for the card also says how many frames before the awaited batch was submitted, and that frame's card time.

## Screenshots

The frame a screenshot or a burst frame is taken in, and the one after it (the card was drained), are counted apart:
neither ranked nor averaged.

## Tests

- `gfx_slow_frames_tests`: made-up frames, one a cause, two without one; `--bench`.
- `gfx_slow_frames_hook_tests`: the real threads (title, command processor's worker, `AsyncRenderer`), one frame in 60 held
  up 40 ms by a real wait. Over a renderer that draws nothing: a delay, an object, the title's code, WAIT_REG_MEM, the
  renderer's own wait and work. Over a replayed capture on the GPU: the first four again, the card behind (read back; no
  free batch), a screenshot.

## Limits

- "title's code" includes a title spinning (a critical section, a zero delay that only yields).
- The thread that kicks last before the command processor wakes is taken for the one it waited for.
- "title waiting on an object" does not say which thread was to signal it.
- WAIT_REG_MEM is named as such: whether the card or the title was late is not told.
- The report's own log lines fall in the frame after it: they have their own part there.
- No test holds up the presenter, a pipeline, a file read, an allocation, the spin pacer or D3D's GPU wait: their hooks are
  covered by the build and by made-up frames only.

## Results (2026-12-24)

- `gfx_slow_frames_tests`: 60358 checks, 0 failures. `host_rexglue_tests`: 0 failing checks.
- `gfx_slow_frames_hook_tests --no-gpu`: 24 checks, 0 failures. With the synthetic capture of `gfx_render_tests` on the
  NVIDIA card (RTX 5070 Ti): 58 checks, 0 failures, every cause named (`slow_frames_hook_tests_nvidia.txt`).
  Not run on the Radeon, nor on a title's capture, nor under the validation layer.
- Bench, PROVISIONAL (other sessions' work running; `slow_frames_tests_bench_provisional.txt`):

| | ns |
| --- | --- |
| a wait, recording off | 2.5 |
| a kick, recording off | 0.2 |
| a wait, its two times read | 35.3 |
| a kick | 0.5 |
| a frame split and kept, 4 / 32 / 128 / 500 idle spells | 87 / 366 / 1315 / 4985 |

The split alone is 0.004% to 0.25% of a 2 ms frame; the waits recorded in the frame come on top (35 ns each).

## To do

1. The bench on a quiet machine. On by default only if a 2 ms frame loses less than 1%.
2. The whole suite on both cards: `test.ps1` replays the capture with the hook tests.
3. Then, by the ports handler, Fable II on the Radeon with no screenshot in the play window.
