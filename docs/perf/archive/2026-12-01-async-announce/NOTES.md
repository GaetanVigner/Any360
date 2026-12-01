# The asynchronous renderer announces draws in batches (2026-12-01)

What: `AsyncRenderer::Publish` stores `published_` (the position the worker thread watches) only every 2 KB of
queued draws and register blocks, about 32 draws. Every other call announces at once: flushes, swaps, waits, marks,
shader loads, wraps. So do a sleeping worker, `Drain` and the destructor. Before, each draw moved that cache line
between the command processor's thread and the renderer's thread.

Measured with `gfx_cp_tests`' `AsyncDrawHandoff`: 200,000 draws through `AsyncRenderer::Draw`, shaders changing in
runs, the producer's time a draw. It runs on cores 8-13, with a 1 MB queue warmed by a first pass. Fresh pages of the
default 64 MB queue were timed otherwise: a first touch, which a title pays once. Seven runs each, sorted:

| variant | ns a draw (7 runs) | median |
|---|---|---|
| original (d63bb30) | 85.7, 89.1, 101.9, 102.4, 121.9, 122.6, 125.4 | 102.4 |
| batched announce | 57.2, 59.9, 63.8, 85.1, 85.5, 86.3, 87.5 | 85.1 |

-17% at the median. The spread is wide and two-humped on both sides (other sessions share the machine). The per-draw
cost that remains is in `SendRegisters` (41 dirty words taken and scanned), the two shader lookups, and the copy into
the queue.

Rejected: a one-entry cache of the last stable shader of each type (`AsyncRenderer::Stable`). With the fresh-page
benchmark it measured 84 ns before and 84 ns after, so it was not kept.

Not measured yet: in game. Game launches are paused. The worker now sees a kick's draws up to about 32 draws later
(each kick still ends with a flush, which announces at once). The route A/B with lows decides whether it stays once
launches resume.
