# Register write counts for the bool/loop and fetch constants: dropped

Branch gpu-rthread-memmove-register-counts (on 636a3a5c, 0.1.694), gpu-functions row 6. Not on main.

The async renderer counted writes per 8-register block (AsyncRenderer::Execute, kRegisters), and the renderer
skipped the compare of the bool/loop (160 B) and fetch (768 B) constants when no block in their range had been
written since their last put. The final version compares and copies per 32-byte block, and keys the kept bytes
by renderer (counts start 2^40 apart per renderer). gfx_cp_tests covers the rule (two renderers, MMIO writes).

Why dropped:
- Crackdown interior replay, NVIDIA, --scale 2 --async, 6 runs (median of 5): constants phase 54.0 ms before,
  59.8 ms with it, 57.0 ms with the reuse turned off. Total 1930 -> 1943 ms (+0.6%). Fetch constants are written
  before 99% of draws there (1.4% hits), so nothing is skipped, and the counting costs on every run.
- Bench city, lane A, --scale 2, 6 alternating runs: 890.9 -> 880.0 FPS (-1.2%, noise); 1% low 535.9 -> 447.0.
  On city the ranges are written on ~0.03 blocks a draw, but those puts were cheap already (~91 and ~186 ticks
  only on the rare draws that write them).
- It edits AsyncRenderer::Execute, row 8's code.

What landed instead for row 6: 0.1.695 (draw jobs zero only their head and hand over only used bindings); see
docs/perf/archive/2026-12-12-gfx-renderer-memmove on main.
