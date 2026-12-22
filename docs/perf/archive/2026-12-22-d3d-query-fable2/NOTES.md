# 2026-12-22: Fable II's sub_8220BE78, the later runtime's D3DQuery_GetData (unchecked-only)

Fable II's profile in Bowerstone (0.1.1023, Radeon, 90 s sampled) put `sub_8220BE78` first: 45.3 s of its own out of
158.9 s caught running (28.5%), 12.5 s of it in `__savegprlr_15` / `__restgprlr_15`.

## What it is

The XDK's `IDirect3DQuery9::GetData` of a later runtime than Crackdown's (the same code as Black Ops'
`sub_824B8170`; Mirror's Edge's `sub_8280D270` is a narrower build of it, without the 16-byte data). Its device fields
are Crackdown's +128 (the GPU's done frame +10896, the frame now +10908, the flags +10941, RB_DEPTH_INFO's mirror
+10376); its kick `sub_821E8D20` is the runtime's make_room. Both lie outside `titles/fable2/modules.json`'s D3D range
(0x82B90780-0x82BA8718): the range tool did not reach this part of the runtime.

Against Crackdown's `sub_826C0D38` (`state::QueryGetData`), the query has a status byte at +20 (the frame moves to +24,
the blocks to +28, the count to +148), and:
- a query whose status bit 6 is clear (not issued) answers D3DERR_NOTAVAILABLE (0x8876086A, sign-extended in r3) and
  writes nothing;
- occlusion: no answer at once before the sums; the loop reads its first block before it compares the count (a count of
  0 reads one block); the unwritten test is on the last block's words 4 and 5 as stored (0xFFFFFEED), after the sums;
  the flags' bit is bit 1 (Crackdown's bit 2) and comes after the sums (the first word 1, the other sums kept); an
  answer sets the status byte's bit 7;
- extent: no unwritten test.
GetData's frame is 240 bytes (Crackdown's 208): the kick runs with r1 that much lower.

## Where the 45 s go: a spin on the GPU, not the function

`sub_8220BDD8` (the only caller in the sample: its total, 48,481.6 ms, less its own 3,214.9 ms is exactly
`sub_8220BE78`'s 45,266.7 ms) is a blocking wait on one occlusion query:

```
loc_8220BE14: li r6,0; lwz r3,4(r31); li r5,16; addi r4,r1,80; bl 0x8220be78; cmpwi cr6,r3,0; bne cr6,0x8220be14
```

It calls GetData until it returns S_OK, with nothing between two calls (no yield, no sleep), then turns the visible
sample count into a percentage of the total. Two callers walk a list of 12-byte entries (word 0 flags, word 1 the
query) and wait on each in turn: `sub_8220BCF8` (its caller `sub_82192640`) and `sub_82B26AE0` (its caller
`sub_8228D5C0`; it then hands each visible entry to `sub_82B26D68`). So each list costs one full GPU round trip per
query, waited for one after another with the CPU spinning; `sub_82B84060` has the same loop on an event query (a GPU flush, size 4). Every call of the loop but
the last finds the query in flight (S_FALSE: the GPU's done frame behind the query's) and costs a few loads, a compare
and the save and restore of r15-r31 (which is why 27% of the function's time is in `__savegprlr_15` /
`__restgprlr_15`: many very short calls). The last call reads the blocks and returns. So the time is the GPU's result
latency (the command processor reaching the query's end and writing the fence), spent by the CPU spinning; the
function's own work per call is not what costs.

The sampling profile gives no call counts, and S_FALSE against S_OK cannot be counted without a launch. Asked of the
port: a verify run (`--any360_xdk_verify=true --any360_xdk_unchecked=true`) gives the calls verified; the split is
then 1 S_OK per wait (each `sub_8220BDD8` call) against the rest.

A faster GetData shortens each poll, not the wait: the loop turns faster and spins as long. It does not take back the
30%. What would: the GPU writing the result sooner (command processor latency), or the title's wait (`sub_8220BDD8`)
sleeping until the GPU moves instead of spinning, as the GPU wait step does (any360_d3d_wait_sleep): frame pacing's
work (refresh-codbo / cpu-perf), not this native's.

## Frame pacing

Crackdown's binding is held (2026-11-19-d3d-query-getdata): its faster poll kicked the command buffer more often and
lowered the 1% lows. Fable II's loop kicks only on the first call of a wait whose query was issued this frame (the kick
moves the frame on: the next calls compare unequal), so a faster poll adds no kicks there; it changes only how fast the
spin turns. Binding it should not change pacing, but that is the in-game A/B's to show (5 v 5, lows), after the verify.

## Tests

- `xdk_d3d_state_tests` `TestQueryGetDataLater`: the model (`D3dQueryGetData` with the layout's `query_status`) against
  `state::QueryGetDataLater` (instruction by instruction, Fable II's offsets) on 20,000 random calls: `unit_test.txt`.
- `host_d3d_query_bench check`: the binding (`D3dState<QueryGetData>`, any360_xdk_unchecked) against Fable II's own
  recompiled `sub_8220BE78` (tools/ppc_model.py, its kick an external that counts) on 20,000 random calls: r3 (64
  bits), the data and the bytes around it, the query, the kicks; and with any360_xdk_unchecked off the title's own
  code runs: `bench_check.txt`.
- In game: the port's verify run (0 different) is still to come; until then the binding runs the native only with
  `--any360_xdk_unchecked=true`.

## Bench

`host_d3d_query_bench` (title's recompiled code / Any360 through the binding / empty call floor, 2^20 calls a run,
median of 9 alternating runs), lane G (cores 8-11) and lane R (cores 12-15), 5 launches each:
`host_d3d_query_bench_run_G*.txt`, `host_d3d_query_bench_run_R*.txt`. Table below.
