# 2026-12-22: GPU functions and render pipeline inventory at 0.1.983

Re-measure of [gpu-functions.md](../../gpu-functions.md) at Any360 0.1.983 (7cbdb7ca), last measured at 0.1.622
(2026-12-10, [2026-12-10-gpu-functions-inventory](../2026-12-10-gpu-functions-inventory/)), with title captures
added to the bench title's scenes and the GPU side split by kind of work and by shader.

## What ran

All at `--scale 2`, uncapped (the bench and the replays have no frame limiter, vblank or present wait), built from
this commit (`bench\build.ps1`: `any360_bench`, `gfx_replay`).

- Lane A: RTX 5070 Ti, `Invoke-WithMachineLock -Lane A -Cores 0x0F00`, processes on 0xF00 (cores 8-11). Unlocked
  builds of other sessions ran on cores 0-7 meanwhile. The old inventory ran on cores 0-7, so lane A FPS and CPU ms
  do not compare with its rows: with the whole lane held (profile runs) city ran at 685 FPS, as at 0.1.622 (684).
- Lane B: Radeon iGPU (AMD Radeon(TM) Graphics of the Ryzen 7 7800X3D: 2 RDNA 2 CUs), `-Lane B -Cores 0xF000`; the
  bench on 0x5000 (cores 12 and 14), the replays on 0x5000 too (`start /affinity`).
- Bench title v2, scenes city, gpu, exports: 5 alternating runs of 600 frames (`<scene>-r<n>.json/.txt`), one
  `--packet-stats` run (`<scene>-packets.*`); lane A also a 15 s `tools/cpu_profile.ps1` sample of each scene with the
  whole lane held (`<scene>-prof.txt`; the FPS of those runs: city 685, gpu 437, exports 148).
- Capture replays, `gfx_replay <capture> --bench --async --repeat 3 --scale 2 --gpu <GPU>`, 5 alternating runs
  (`replay-<capture>-r<n>.txt`), last pass, divided by the frames a pass presents: Crackdown city (city.a360cap,
  60 kicks, 21 frames), Mirror's Edge elevator (elev_s1_multi.cap, 2026-11-25, 12 frames), Split/Second race
  (ss_race.a360cap, 5 frames), Far Cry 3 in game (fc3_ingame_0.1.968.a360cap, 8 frames). Then one
  `ANY360_DRAW_TIMING=1` run each (`-timing`, `--repeat 2`) and one diagnostics run (no `--bench`, `-diag`) for the
  renderer's CPU counters. Lane B also ran Mirror's Edge at scale 1 (`-s1`), the scale its players get today.
- Scripts: `measure.ps1`, `run_lane.ps1`, `run_diag.ps1`, `run_a_bench.ps1`; summaries: `parse_bench.py <dir>`,
  `parse_replays.py <dir>`.

## Results

The ranked tables are in gpu-functions.md. Summary, lane B (the target), GPU ms a frame at scale 2:

| capture | all GPU | draws | 2x layer copies | resolves | depth resolves | other | texture copies | write-backs |
|---|---|---|---|---|---|---|---|---|
| Crackdown city | 195.1 | 120.4 | 49.5 | 10.7 | 7.0 | 2.9 | 4.2 | 0.6 |
| Mirror's Edge elevator | 189.2 | 105.7 | 46.8 | 19.4 | 8.0 | 2.2 | 4.6 | 2.4 |
| Mirror's Edge elevator, scale 1 | 44.0 | 24.9 | 9.7 | 4.7 | 2.4 | 0.6 | 1.0 | 0.6 |
| Split/Second race | 212.9 | 84.0 | 65.3 | 28.4 | 4.0 | 22.3 | 7.9 | 0.7 |
| Far Cry 3 | 474.7 | 90.2 | 0 | 344.9 | 1.5 | 22.4 | 7.7 | 8.1 |

Lane A (same order): 8.94 / 9.47 / 14.24 / 10.90 ms, draws 3.4-4.4, 2x layer copies 3.6-4.2 where the title uses
2x MSAA. Lane A replays are held by the CPU in FC3 (renderer thread 60.2 ms a frame against 10.9 of GPU: the HDR
resolves done on the CPU, 61.7 ms a frame in the diagnostics run) and the Split/Second race (29.1 against 14.2: submit
with its fence waits, memexports drawn and read back).

Findings beyond the old rows:
- The guest 2x MSAA's layer copies cost as much GPU as all the draws on lane A (city, ME, SS race) and half of them on
  lane B.
- FC3's GPU resolves are 255x slower on the Radeon than on NVIDIA (draws 21x): a path specific to the Radeon, first
  thing to find for gpu-opt-resolves and hdr-resolves.
- The "other" kind holds 22 ms a frame on lane B in SS race and FC3; split by interval below ("G4 split") and sent to drawpath, datapath and resolves.
- Textures read over a GPU resolve they cannot use (offset, pitch, format or rows) are loaded again from memory:
  9.9-10.3 ms a frame of renderer thread on lane A in FC3 and the race.
- The exports scene loads 367 shaders a frame through IM_LOAD_IMMEDIATE (474 ns a call on lane A).
- The draw path's CPU cost fell about a third since 0.1.622 (renderer counter `draws`, lane B: city 1.79 -> 1.17 ms,
  gpu 2.47 -> 1.67, exports 2.51 -> 1.80); the lock hand-off row is below the sampling floor.

Caveats: the Mirror's Edge capture is from 2026-11-25 (0.1.5xx era), replayed by today's renderer; Split/Second's
lane B diagnostics run wrote no output (its `--bench` runs are complete). Replays count host allocations over the
whole process (capture load included), so they are not given as a function's allocations.

## Mirror's Edge in game

`me_lane_b.ps1` (driven by `run_me_game.ps1` under `-Lane B -Cores 0xF000`): mirrorsedge.exe built at 0.1.983
(MIRRORSEDGE_CODEGEN=OFF), route2 input replay, minimized, Radeon, `--any360_cpu_affinity=0xF000`, 130 s a launch,
variants alternating. Logs in `B/me/` (`log.txt` lists each launch, its peak private memory and whether it exited
on its own). Periods are the reports' "FPS with the diagnostics off" lines; the first period of each launch (load)
is left out.

- default: 30.0 FPS, median 33.3 ms: the title's 30 FPS pace on a 60 Hz guest vblank.
- uncapped scale 1: 27.1 FPS, median 30.1 ms, 10%/1% low 22.6/18.5, worst 3.9.
- uncapped scale 2: 6.3 FPS, median 158.7 ms, 10%/1% low 5.2/4.7.
- uncapped-s1 r1/r2/r3/r5 and s2 r2 logged "batch N not finished by the GPU after 1 s" and a renderer stall;
  s1 r1/r4/r5 and s2 r1/r2/r3/r5 exited before 130 s with no error line, no `any360_exit.txt` and no Application
  event. Not reproduced at the default cap. The workaround (passing the uncapped arguments by hand) lifts the cap but
  is not stable on this iGPU; not tested on a Deck.
- Rerun on 0.1.995 (`me_rerun.ps1`, `B/me2/`): 3 uncapped scale-1 launches with ANY360_GPU_CHECKPOINTS=1 (NVIDIA-only,
  so no checkpoints on the Radeon). r2 and r3 logged VK_ERROR_DEVICE_LOST from vkQueueSubmit 46 s in, then the stall
  lines; the process stayed up until killed. r1 (a GPU capture taken at 33 s) ran the 130 s. Handed to the GPU handler.

## G4 split ("other" by interval) and replay allocations per frame

A local diagnostic build (not committed: `diag-kinds.patch` here) gave the three marks that open "other" (a batch's
start, a pass's end, a segment's end) kinds of their own and marked the untimed functions (clears, CopyFormatWords,
GetSurface, MemExportWithoutRasterization, ApplyMemExportLogs, ReadBack, ReadVideoMemory, RecordFrameBlit, Flush).
Two cautions:

- The Flush marks sit in command buffers submitted apart. On the Radeon their timestamps were garbage (one interval of
  1.5e8 ms), and on NVIDIA whole batches' kinds went missing (lane A's kinds summed to 8 of 72 ms). `g4/A` and
  `g4/B` are therefore not used. The lane B rerun without them (`B/g4/`, `run_g4b.ps1`) sums to the batches' time
  within 1%.
- The pass totals of the diag run were 1.6x the inventory's (SS race 1052 -> 1694 ms a pass). This was first put
  down to the extra marks serializing the GPU. That is not the cause: gpu-opt-drawpath alternated 0.1.983 and
  0.1.1020 without the diag marks, 3x3 in one lane B lock, and both gave 1678 ms a pass (kicks 1.8-2.06 s for both).
  The Radeon iGPU's own state changes between locks (clocks, or memory bandwidth taken by lane A's load). The 1052
  run and the diag run were measured in two such states. So lane B totals compare only within one lock.
  The split is still given as proportions of the old 22.3 / 22.4 ms of "other".

Per pass, lane B, scale 2, passes 1-2: SS race (5 frames a pass): batch start 71, pass end 71,
MemExportWithoutRasterization 45-66 ms. FC3 (8 frames a pass): batch start 134, pass end 170, CopyFormatWords 95 ms.
The other new kinds were 0 after the first pass.

Host allocations over replayed passes only ((repeat 3 - repeat 1) / 2, lane A, the same binary):

| Capture | Frames a pass | Allocations a frame | MB requested a frame |
|---|---|---|---|
| SS race | 5 | 2212 | 50.4 |
| FC3 | 8 | 3360 | 62.5 |
| city | 21 | 982 | 9.3 |
| ME elev_s1 | 12 | 978 | 15.4 |

The 4.4 M allocations a replay reports are the capture's load: 1-3.4 thousand a frame remain once it is excluded, not
200-300 thousand.
