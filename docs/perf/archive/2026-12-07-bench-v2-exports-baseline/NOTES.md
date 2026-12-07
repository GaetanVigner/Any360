# 2026-12-07: bench v2 exports and exports-stream, baseline before the MemExported fix

**Scenes:** bench v2 `exports` and `exports-stream` (docs/BENCH.md), pushed in Any360 0.1.582.

**Build measured:** Any360 0.1.578 (db63e0d) with those scenes' code, the same as 0.1.582's for them; the renderer is
unchanged apart from the `memexport_bytes` counter.

**Conditions:** `--scale 2`, uncapped. Lane a is cores 0-7 + NVIDIA, lane small is cores 0-1 + Radeon. `exports` ran 5
runs a lane of 600 frames; `exports-stream` ran 3 runs a lane of 20 frames (4 of warm-up). No build was running.
Medians are in `summary.txt`, with the runs' logs and JSON next to it.

Every memexport today submits the batch and waits for it (`VulkanRenderer::MemExported`: `Flush` + `WaitIdle`). It
sends the stream's whole declared range to the GPU again, reads it back and compares it word by word.

## exports (125 memexports a frame: 2.2 MB of streams sent and read back, 126 batches, 125 waits for every batch)

| Lane | FPS | Median frame | 10% low | 1% low | CPU % of a core | GPU % | Host allocations a frame |
|---|---|---|---|---|---|---|---|
| a | 60.3 | 16.23 ms | 56.3 | 50.6 | 178 | 29 | 1587 (1.5 MB) |
| small | 40.3 | 24.44 ms | 38.5 | 30.5 | 139 | 54 | 1650 (1.6 MB) |

## exports-stream (130 memexports a frame: 8320 MB of streams sent and read back, 131 batches, 130 waits for every batch)

| Lane | FPS | Median frame | 10% low | 1% low | CPU % of a core | GPU % | Host allocations a frame |
|---|---|---|---|---|---|---|---|
| a | 0.72 | 1383.5 ms | 0.70 | 0.67 | 176 | 24 | 8154 (5222 MB) |
| small | 0.46 | 2185.1 ms | 0.43 | 0.42 | 157 | 38 | 10562 (5576 MB) |

Every case's data was right in every run: 0 wrong elements, the guard words kept.

`exports-stream` is Split/Second's pattern: 122 of 162 exports a frame declare a 66 MB stream and write a few KB,
which ran the race at 1-1.3 FPS.

## The (c) guard

`exports` (c) and `exports-stream`'s guard bands are written by the CPU once a `MEM_WRITE` after the exports shows
the GPU has taken them. With today's synchronous path, that is after the copy back, so a whole-range copy-back does
not show here: tried, and it gave 0 wrong words. Once exports are asynchronous, the copy back comes after the CPU's
writes, and a whole-range copy would turn them to noise, which these checks catch.
