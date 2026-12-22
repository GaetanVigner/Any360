# G4: GPU barriers and layout transitions (gpu-opt-drawpath round 2, 2026-12-22)

Question: what do pipeline barriers and image layout transitions cost on the GPU, and which ones can go.
Result: plain barriers cost nothing; nearly all transition time is one depth transition that follows transfer
writes to 2x depth layers, removed by writing those layers with draws (gpu-opt-edram's change). No code change
here: this archive is the measurement and the limit proof.

Capture: Split/Second `ss_race.a360cap`, `gfx_replay --bench --async --repeat 4 --scale 2 --gpu Radeon`
(lane B, the 2-CU Radeon iGPU). Figures are per pass of 5 frames ("ms a frame" in these builds is per pass, the
capture has no reference frames).

## Method

A temporary probe build (`probe.patch`, on 7a6b021f, not committed):
- GPU marks of their own around every `Transition` (tagged with call line and layouts), batch open, render pass end
  and `ApplyMemExportLogs`; per-site sums printed at exit (`ANY360_BARRIER_PROBE=1`).
- `ANY360_EXP` bits switch parts off or on: 1 no memexport-apply barriers, 2 no batch-open barrier, 4 no upload
  barrier, 8 STORAGE usage on colour surfaces, 64 an extra 3->7->3 after each depth 7->3, 128 every depth image in
  GENERAL.
Runners: `exp.ps1` (lane B, 0x5000), `expR.ps1` (lot R, 0xF000), `gen.ps1` (whole machine, may fault the GPU).

## Results

| Experiment | GPU ms a pass | Digests | Reading |
|---|---|---|---|
| base | ~1673-1710 (lane B, earlier machine state); 1084-1131 (lot R) | - | |
| 1, 2, 4, 7: no memexport / batch-open / upload barriers | ~1673, same as base | same | plain memory barriers are free |
| 8: STORAGE colour (meant to turn DCC off) | same as base | same | not proven: DCC state not checked |
| 64: two more depth transitions after each 7->3 | 1962 vs ~1710 | - | the transition cost is real, ~4 ms each |
| 128: every depth image in GENERAL | 1107-1130 vs 1084-1131 (4 alternated runs each, lot R): +2% | same | transitions -71 ms, draws +48, resolves +33: depth loses compression. Dropped |

Per-site transition time over the run (probe, scale 2):
- depth TRANSFER_DST -> DEPTH_ATTACHMENT at pass start, after the 2x layer copies: 558 ms, 145 times, 3.85 ms each
  (114 ms at scale 1: it follows the image's pixels; most likely AMD rebuilding HTILE after transfer writes);
- CopyViews TRANSFER_SRC -> TRANSFER_DST: 164 ms, 156 times, ~1 ms each;
- together ~95% of transition time; everything else is noise.

Batches: ~126 a frame, most closed by the WhenDone flush; ~94 a pass carry only memexport work (log clear, dispatch,
read-back), ~0.55 ms each at either scale: memexport data path, not barriers (gpu-opt-datapath's rows).

## Limit and hand-off

- Barriers: at their bound (0 measurable cost).
- Depth transitions: the cost comes from writing depth with transfers. Keeping depth in GENERAL trades it for slower
  draws and resolves. The fix is depth rows <-> layers copied by draws (depth/stencil export), which gpu-opt-edram
  is writing ("2x layer copies 355 -> 127 ms" in its notes); measurements sent to it.
- The inventory's 1051 ms base was machine state, not code: 0.1.983 and 7a6b021f alternated 3x3 both gave ~1678 ms.

## Addendum: already fixed on main (v0.1.1031+)

These measurements were taken on 7a6b021f (v0.1.1020). gpu-opt-edram's change on main (ef03a0c2, past v0.1.1031)
loads 2x depth layers by draws; on that build, ss_race at scale 2 on the Radeon makes no transition of a 2x depth
layer image into or out of TRANSFER_DST (its trace of every Transition on those images). Main at 44b4b693, lot R,
3 runs (`raw/g4main2`; "ms a frame" is now per presented frame): 139-144 ms a frame (~700 ms a pass, against
1084-1131 ms a pass above), 2x layer copies 7.3 ms a frame (~36 ms a pass, against ~300). The depth transition
cost described above no longer exists on main; the barriers result (0 cost) stands.
