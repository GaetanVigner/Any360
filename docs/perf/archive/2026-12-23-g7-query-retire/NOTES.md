# 2026-12-23: G7, how long an occlusion query takes to retire, and what Fable II's GetData spin waits for

Fable II's render thread spent 45.3 s of a 90 s profile (0.1.1023, Radeon) in `sub_8220BE78`, the later runtime's
`IDirect3DQuery9::GetData`, called in a loop by `sub_8220BDD8` until the query answers. This step finds where that
time goes on Any360's side, fixes what is wrong in the retire path, and gives a harness that measures it.

## How a query's end and its fence reach the CPU

- GetData answers "in flight" while the query's frame stamp is ahead of the device's GPU-done word (a fence the GPU
  writes, EVENT_WRITE_SHD) and, once that passes, while the end block still holds D3D's 0xFFFFFEED markers
  (`xdk::D3dQueryGetData`). It calls the runtime's make_room (fence + kick) only when the query was issued in the
  current segment.
- The command processor (`CommandProcessor::Event`, EVENT_WRITE_ZPD) hands the end to the renderer
  (`VulkanRenderer::OcclusionQuery`), which keeps it with the open batch (`Batch::queries`).
- A fence (EVENT_WRITE_SHD) is `StoreAfterDraws(..., fence = true)` -> `WhenDone`, which submits the open batch at once
  (`VulkanRenderer::WhenDone` calls `Flush`); every kick ends with a `Flush` too (`CommandProcessor::Execute`). So the
  batch holding a query is submitted at the next fence or the end of the kick, never later: no flush-on-poll needed.
- With `fences_when_captured` (default), the fence's write is released when its batch is submitted (`TakeReleased`):
  the GPU-done word moves before the GPU has run the batch. The end block is written only when the completion thread
  sees the batch's VkFence (`Complete` -> `FinishBatch` -> `WriteQuery`).

## What was wrong

`WriteQuery` wrote the counts without waking anything. A thread waiting on the command processor's progress
(`WaitProgress`: the port's `--fable2_query_wait=2`, Any360's own GPU waits) saw the fence land at submission, read
the block still unwritten, went back to sleep, and slept until some later progress or its timeout (1 ms in the
port's wait), though the counts had landed.

Fix: `Renderer::SetProgressListener`, set by `CommandProcessor::SetRenderer` to its `NotifyProgress` (AsyncRenderer
forwards it): `FinishBatch` calls it once its queries are written, and so does a query written after the batches
already submitted.

## Where Fable II's wait goes (no game run: its capture and an existing log)

- Its stream (D:\fable2-capture\bowerstone.a360cap, `capq.py` in the g7 scratch folder): 14 frames; 4.3 kicks, 6.4
  fences, 2,572 draws and 71 query ends a frame, in two runs of 20-60 queries. Each run is followed in the same kick
  by 127-244 draws (and for the first run a swap) before the next fence, which submits the query's batch.
- 0.1.1116 A/B log (port-fable-2 ab-20261223-0113 run1-defaults, ~58 FPS): "end to result median 0.6-1.9 ms, max
  2.3-3.0 ms" over ~36 queries a frame, from the renderer reaching the end to the counts written: the retire path
  itself costs about a millisecond.
- The same log: the renderer's thread spends draws 6.4 ms + resolves 10.4 ms of each 17 ms frame (23 flushes for 27
  resolves, "the command processor's thread bound"). A resolve on the CPU path does `Flush(); WaitIdle();`
  (`VulkanRenderer::Copy`): a full GPU round trip each. When the title kicks and polls, the renderer is still busy
  with earlier work: the title's spin is mostly that backlog before the renderer reaches the query, not the retire
  step. See resolves below.

## Harness

- `gfx_render_tests`, "query polled": the command processor on its own thread (`Start`), the renderer behind an
  AsyncRenderer, a title thread writing the ring, kicking CP_RB_WPTR and polling the fence word then the end block as
  GetData does. Shapes: the fence right after the end, and Fable II's (200 draws between). Reports polls and the time
  from the kick to the fence and to the counts, and the renderer's stages (`TakeQueryTimings`: end to submit, on the
  GPU, to write). Then each batch held 40 ms (`SetCompletionDelay`): a waiter on progress must see the counts within
  200 ms of the kick (before the fix it slept to its 400 ms timeout).
- `gfx_replay --poll-queries`: after each kick of a capture that ended queries, waits for their counts as GetData
  would and reports the kick-to-counts time (the command processor's share apart), the polls and the renderer's stages.
- The host's report line adds the stage medians: "occlusion queries: N, end to result median X ms, max Y ms (medians:
  A to submit, B on the GPU, C to write)".

## Results

RESULTS_PLACEHOLDER
