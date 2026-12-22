# Memexports without rasterization: a prologue before the pass, a cleared log per batch, no allocations a call

Data-path rows G4c and C11 of `docs/perf/gpu-functions.md` (2026-12-22 GPU optimisation phase, session
gpu-opt-datapath). Built on 0.1.983 for the measures, rebased on 0.1.1003 for the commit.

## What changed

- `MemExportWithoutRasterization` no longer ends the open render pass when the dispatch cannot see what the pass
  reads: with secondary command buffers, the dispatch goes to a prologue command buffer submitted before the
  pass's segment. The pass's guest reads (vertex bindings, DMA indices) are tracked per segment, at most 64 ranges;
  a dispatch whose stores overlap one of them, or a segment whose reads overflowed, ends the pass as before.
  Tracking runs only for two frames after a memexport dispatch, so titles without memexports pay nothing a draw.
- The store log is cleared at the start of each batch for the dwords the batch used (`memexport_log_used`) instead of
  once per dispatch; a new log buffer is zero-filled when it is created.
- Synchronisation fixes found by sync validation on main (10-20 messages on exports, exports-stream, city
  --memexport): an execution barrier ALL_GRAPHICS -> COMPUTE before a dispatch outside the prologue (write after
  read of the log), and COMPUTE -> COMPUTE read/write barriers between dispatches in one prologue.
- No per-call allocations: the dispatch reuses `memexport_ranges_` and writes its constants straight into the ring.
- Measures: `kGpuMemExports` GPU time kind, `ns_swap_calls`, `memexports_before_pass` (bench profile line, replay
  kinds).
- Tests: `gfx_submit_tests` memexports between draws, 0 and 2 recording threads, normal and saturated reads
  (70 draws over 64 ranges), pixels against a CPU model; `gfx_submit_tests` now also runs under sync validation in
  `test.ps1`.

## Results (5 alternating runs a variant, `--scale 2`, uncapped, `--bench v2`; medians)

`instr` = main + the counters only, `fill` = + log cleared per batch, `pro4` = the change.

Lane A (NVIDIA, cores 0-7):

| scene | variant | FPS | 1% low | 10% low | median ms | CPU% | GPU% | MB | allocs/frame | bytes/frame | GPU ms | renderer thread ms | memexport GPU ms |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| exports | instr | 160.3 | 116.8 | 148.5 | 6.20 | 25.5 | 40.8 | 1101 | 894 | 67365 | 2.52 | 2.45 | 1.03 |
| exports | pro4 | 303.3 | 212.0 | 275.1 | 3.29 | 28.6 | 27.0 | 1015 | 644 | 45094 | 0.86 | 1.74 | 0.52 |
| exports-stream | instr | 234.7 | 169.2 | 216.0 | 4.18 | 26.7 | 39.9 | 1060 | 548 | 44403 | 1.63 | 1.85 | 1.06 |
| exports-stream | pro4 | 274.5 | 195.5 | 250.3 | 3.60 | 28.2 | 33.6 | 1057 | 288 | 32425 | 1.17 | 1.75 | 0.61 |
| gpu | instr | 423.9 | 238.1 | 372.6 | 2.16 | 52.2 | 23.0 | 1115 | 75 | 12618 | 0.52 | 2.34 | 0 |
| gpu | pro4 | 462.6 | 331.8 | 393.9 | 2.11 | 55.4 | 24.9 | 1111 | 75 | 12618 | 0.52 | 2.16 | 0 |

Lane B (Radeon iGPU, 2 cores):

| scene | variant | FPS | 1% low | 10% low | median ms | CPU% | GPU% | MB | allocs/frame | bytes/frame | GPU ms | renderer thread ms | memexport GPU ms |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| exports | instr | 85.2 | 67.1 | 77.5 | 11.61 | 63.5 | 80.5 | 1219 | 882 | 65917 | 9.23 | 1.66 | 0.73 |
| exports | pro4 | 112.8 | 83.8 | 101.4 | 8.66 | 63.4 | 86.0 | 952 | 632 | 44448 | 7.56 | 1.19 | 0.49 |
| exports-stream (10 runs) | instr | 102.2 | 67.9 | 91.5 | 9.58 | 63.8 | 86.6 | 1022 | 561 | 45692 | 8.35 | 1.33 | 0.91 |
| exports-stream (10 runs) | pro4 | 101.5 | 69.4 | 91.6 | 9.58 | 63.9 | 86.5 | 1024 | 301 | 33749 | 8.38 | 1.36 | 0.93 |
| gpu | instr | 115.7 | 91.6 | 106.0 | 8.63 | 96.8 | 99.8 | 1057 | 75 | 12781 | 8.63 | 1.99 | 0 |
| gpu | pro4 | 118.2 | 94.0 | 109.1 | 8.41 | 97.4 | 99.8 | 1059 | 75 | 12781 | 8.44 | 1.65 | 0 |

- exports: 125 dispatches a frame go before the pass (`memexports before the pass`): 1.89x FPS and 1.81x 1% low on
  lane A, 1.32x / 1.25x on lane B. exports-stream hoists 1 a frame: lane A +17%, lane B neutral over 10 runs (rank
  U 51/100 for FPS and for the 1% low).
- Per dispatch: 2 allocations and 173 bytes less ((882 - 632) / 125 and (65917 - 44448) / 125), 0 left on the call.
- Replays (`--repeat 3`, pass 2 totals; raw/repA, raw/repB): SS race memexport GPU time 42.4 -> 30.4 ms on lane B,
  1.74 -> 1.36 ms on lane A, total GPU unchanged (1677 -> 1672 ms; 71.5 -> 71.6 ms); city and FC3 unchanged.
- An earlier version tracked reads on every draw: the gpu scene lost 13% of its lane B renderer-thread time and its
  1% low fell 121 -> 100; tracking only for two frames after a memexport removed that (gpu above).
- Sync validation: 0 messages on both GPUs for `gfx_submit_tests` and the exports, exports-stream, city --memexport,
  gpu and city scenes with `--check` (raw/valA-pro3, raw/valB-pro4, raw/sub-*.txt).

## Limit / what is left

- The remaining memexport GPU time on exports (0.5 ms lane A) is the barriers between the 125 dispatches of one
  prologue; they are required (each dispatch reads and writes the shared log).
- Not at 100x: the SS race replay spends 255 ms of its 1794 ms pass (14%, lane B) waiting on 40 memexports drawn with
  rasterization (Flush + wait idle each). That synchronous chain is the next step on row G4c.

## Addendum: CPU time a call, and Mirror's Edge (2026-12-22, later the same day)

`memexport calls` (bench profile, added with this addendum) times `MemExportWithoutRasterization` from the point its
vertex shader is known to export. Both variants carry the timer: `base` = 0.1.1020 + the timer, `new` = 0.1.1021 +
the timer. 5 alternating runs a variant, `--scale 2`, uncapped, `--bench v2`, on the machine's resource lots (lot G:
NVIDIA, cores 0x0F00; lot R: Radeon, cores 0xF000), so the frame rates are not comparable with the tables above.

| scene | lane | variant | FPS | 1% low | 10% low | ns a dispatch | allocs/frame | bytes/frame |
|---|---|---|---|---|---|---|---|---|
| exports | G (NVIDIA) | base | 164.0 | 138.2 | 152.5 | 7447 | 894 | 61033 |
| exports | G (NVIDIA) | new | 334.1 | 274.1 | 307.1 | 1448 | 644 | 45093 |
| exports-stream | G (NVIDIA) | base | 245.8 | 195.4 | 227.5 | 2989 | 548 | 38142 |
| exports-stream | G (NVIDIA) | new | 297.6 | 240.4 | 277.2 | 2167 | 288 | 32457 |
| exports | R (Radeon) | base | 78.7 | 62.6 | 73.5 | 6023 | 882 | 61516 |
| exports | R (Radeon) | new | 144.3 | 108.4 | 128.4 | 802 | 631 | 44518 |
| exports-stream | R (Radeon) | base | 103.1 | 86.3 | 95.5 | 1934 | 561 | 39106 |
| exports-stream | R (Radeon) | new | 138.0 | 115.2 | 127.2 | 1536 | 301 | 33522 |

(raw/tA, raw/tB). The call is 5.1x (NVIDIA) and 7.5x (Radeon) faster on exports, where the old call ended the pass
each time; 1.3-1.4x on exports-stream, where it rarely did. What is left a call (0.8-1.4 us): the ring writes, the
barriers and the dispatch's vkCmd calls.

Mirror's Edge elevator replay (elev_s1_multi.cap, no memexports; raw/me, pass 2 totals): GPU 113.7 -> 113.6 ms
(NVIDIA), 2254 -> 2259 ms (Radeon), unchanged. 5 of its 20 runs exited -1 with no output, in both variants alike
(2 NVIDIA, 3 Radeon); the medians use the runs that finished.
