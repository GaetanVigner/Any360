# 2026-12-23: GetData's kicks do not depend on how often a query is polled

## Question

Items 13 and 14 of the unshipped list: the native `D3DQuery_GetData` returns sooner than the title's, so a title that
polls a query in a loop polls it more often. The suspicion was that each poll that finds the query's commands unsent
kicks the command buffer, so more polls would make more, smaller segments and more fences, and cost the lows.

## Answer

No. On Crackdown's runtime a poll kicks only while the query's fence is still the device's current one
(`resource_fence` and `segment_counter` are the same word there, device + 10780). The first kick closes the segment
and moves that word on by 2, so the next poll finds the query's commands sent and does not kick.

`host_d3d_ring_tests` (`TestQueryKicks`), one issue of a query, the GPU behind, N polls:

| state of the segment | kicks for 1 / 10 / 1000 polls | segments | fences | tile ops |
|---|---:|---:|---:|---:|
| open | 1 / 1 / 1 | 1 | 1 | 0 |
| tiled | 1 / 10 / 1000 | 0 | 0 | 1 |
| recorded | 1 / 10 / 1000 | 0 | 0 | 1 |
| no segment open | 1 / 10 / 1000 | 0 | 0 | 0 |

The same for the title's GetData and the native, commands written as PM4 or as records. In the three states where a
poll does kick again, the kick finds nothing to send: no segment, no fence, no further tile op.

Random programs (240 of 120 operations: issues, draws, polls, GPU progress over eight queries), each poll made once, 7
or 200 times in a row: the same segments, fences, tile ops, waits and memory, byte for byte, whoever polls and however
often.

## What runs

- Everywhere: a line by line transcription of the title's kick and segment close (sub_826BB408, sub_826BB1A0) and the
  reference GetData (sub_826C0D38).
- Where Crackdown's generated code is on the machine: the same scenarios again on its own recompiled functions,
  modelled at build time by `tools/ppc_model.py`: GetData, the kick with the title's segment close, and the kick with
  that close bound to Any360's (falling back to the title's own where the native declines, as the binding does).

## Limits

- The submit, the segment allocator, the wait on a fence and the pending range are stand-ins; no game ran.
- Crackdown's layout. TDU's layout also gives 10780 for both fields; other titles were not checked.
- It does not explain the lower 1% low measured on 2026-11-19 (58.4 against 60.3 FPS): the cause is unknown, and the
  segment code has changed since (2026-12-09). Only an in-game A/B can clear the two items.
