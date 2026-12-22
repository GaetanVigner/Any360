# Split-Second race replay: where the data path's time goes (dropped diagnostics)

Branch `gpu-opt-datapath-3-dropped`, on top of 0.1.1066. These are diagnostics, not a step. The session was retired
before landing them, and the work was handed to fn-handler.

## Build and runs

- `gfx_replay ss_race.a360cap --scale 2 --bench --repeat 3`, pass 2 only.
- Lane A: NVIDIA, lot G. Lane B: Radeon iGPU, lot R.
- Runs: 2 plain, 2 with `DBG_TEX_MARK=1` and 1 more plain with the always-on wait clocks. Raw outputs are in `raw/`.
- The current main's `--bench` divides by 5 presented frames, so its "a frame" figures are a pass / 5.

## Texture copies (G7)

| | lane A | lane B |
|---|---|---|
| GPU ms a frame, plain | 0.57 | 9.3 |
| GPU ms a frame, mark after the copy | 0.55 | 8.5 |

A pass makes 148 copies from resolves: 112 Mpx, about 0.9 GB read and written. It also makes 238 buffer uploads
(43 MB) and has 146 render-pass breaks caused by texture recording (`EndRendering` with a pass open).

- About 180 MB a frame in 9 ms is about 20 GB/s on Radeon. In 0.55 ms it is about 330 GB/s on NVIDIA.
- Both are near each device's copy bandwidth. The copies are bandwidth-bound, and the copies from resolves dominate
  (448 MB against 43 MB of uploads).
- Only about 0.8 ms a frame on Radeon falls after the copy (the barrier to ALL_COMMANDS).
- The gain is in not copying: sampling the resolve in place, or C3's reloads. Making the copy faster would not help.
- Hoisting uploads into the pass prologue would save at most the 146 pass breaks a pass. The mark runs gave no
  measurable wall change.

## Sync chain (C2, G4c drawn memexports)

Pass 2 of the race:

| | lane A | lane B |
|---|---|---|
| wall a pass | 164 ms | 834 ms |
| GPU a pass | 64 ms | 715 ms |
| waits for logged exports (116) | 44.4 ms | 262 ms |
| idle waits (72) | 15.8 ms | 326 ms |
| of which drawn synchronous memexports (40) | 9.2 ms | 121 ms |

- **Lane B (Radeon):** wall minus GPU is 119 ms (14%). Even if every wait became asynchronous, the pass would be at
  most 1.17x faster: it is GPU-bound. The waits overlap GPU work that would run anyway.
- **Lane A (NVIDIA):** the CPU side bounds the pass. The waits are 60 ms of 164, and the GPU is busy only 64 ms.
  Overlapping the logged-export waits and the idle waits with recording is the lever here (up to about 1.6x if fully
  hidden).

## The commit

- `ns_memexport_waits` and `ns_idle_waits` (always-on clocks) in RendererStats, printed by gfx_replay. Worth landing
  as is.
- Temporary counters `g_dbg_tex`, the `TextureCache::recorded_` hook and the `DBG_TEX_MARK` mark. Do not land them.
