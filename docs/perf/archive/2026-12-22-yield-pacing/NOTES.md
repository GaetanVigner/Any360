# NtYieldExecution: yield pacing

## Change

- `NtYieldExecution` (XAPI `SwitchToThread`, which spin locks call) can go through
  the same pacer as `KeDelayExecutionThread(0)` when `any360_sys_yield_pacing`
  is on. It is on by default.
- With `--any360_sys_yield_pacing=false`, the yield is the host's `SwitchToThread`. It returns
  `STATUS_NO_YIELD_PERFORMED` when no other thread ran.

## Per call: 100x is impossible

`sys_abi_bench` row `NtYieldExecution`. Each figure is the fastest of 1 run;
each run was repeated three times.

| | ns | bytes | allocations | speed |
|---|---|---|---|---|
| Original (rexglue stub) | 207-229 | 0 | 0 | 1x |
| Any360 | 221-250 | 0 | 0 | 0.9-1.0x |
| Host `std::this_thread::yield` alone | 215-243 | 0 | 0 | - |
| Any360 with yield pacing | 263-304 | 0 | 0 | 0.8x |

The floor is the host kernel's yield, about 215 ns. The guest asks for that
same work, so a call cannot be 100x faster than it. Any gain has to come from
the CPU the game uses.

## In game: Fable II walk in Bowerstone

- Each pass is 5 + 5 launches, minimized and uncapped, alternating the two
  variants.
- The route and replay are in `yield-ab.ps1`.
- The figures cover only the walk periods: `tools/frame_lows.py --after 215`.

### Dev PC (mask 0xFF, NVIDIA): `frame-lows-dev.txt`

| | pacing off | pacing on | z |
|---|---|---|---|
| FPS mean (median) | 54.0 (57.3) | 53.9 (57.3) | -0.05 |
| 10% low median | 44.1 | 41.6 | +0.33 |
| 1% low median | 36.8 | 35.8 | -0.58 |
| CPU% of a core | 239 | 163 | +8.17 |
| GPU% | 28 | 28 | |
| Private memory | 2830 MB | 2834 MB | |

### Small profile (mask 0x5000, 2 cores, Radeon)

Launches here run either at about 105 FPS or at about 10 FPS. The ~105 FPS mode is the title menu: on 2 cores
the boot to the menu takes 31-121 s, and the input script runs on the wall clock, so on a slow boot the presses land
before the menu and the route never starts. The ~10 FPS mode is the Bowerstone walk, with 12.7-15.4 MB of byte
swapping a frame against 2.75 MB in the menu.

Which launches reach the walk depends on boot timing, not on pacing:

- First pass (presses as on the dev PC, `runs-small.txt`, `frame-lows-small.txt`): 1 unpaced launch of 5 and 4 paced
  launches of 5 reached the walk.
- Second pass (every press 30 s later, recording from 245 s, `runs-small2.txt`, `frame-lows-small2.txt`): 4
  unpaced launches of 6 and 1 paced launch of 5 reached it.

So both passes' summaries compare different scenes and are not results. The comparison is the launches that reached
the walk, from both passes: `runs-small-gameplay.txt`, `frame-lows-small-gameplay.txt`, from 245 s on. Unpaced:
fable2_016, 024, 026, 028, 032. Paced: fable2_015, 017, 019, 021, 033.

| | pacing off | pacing on | z |
|---|---|---|---|
| FPS mean (median) | 9.9 (9.8) | 10.5 (10.4) | -2.90 |
| 10% low median | 8.9 | 9.3 | -3.24 |
| 1% low median | 7.8 | 8.3 | -2.89 |
| Dips: 1% low mean / slowest frame | 5.9 / 171.5 ms | 7.1 / 141.9 ms | -2.51 / +2.61 |
| CPU% of a core | 180 | 136 | +7.36 |
| GPU% | 75 | 79 | -4.04 |
| FPS per CPU% | 0.05 | 0.08 | -7.33 |
| Private memory | 2840 MB | 2816 MB | |

The unpaced set is mostly second-pass launches and the paced set mostly first-pass launches; both walk the same
recorded route, from 245 s.

## Decision

Pacing is on by default (`any360_sys_yield_pacing=true`).

- Dev PC: the same FPS and lows, with about a third less CPU.
- 2 cores: FPS and every low up 5-8%, the slowest frame 30 ms shorter, and a quarter less CPU.
- `--any360_sys_yield_pacing=false` gives the host yield back.
- The fable2_001 stop at about 80 s was the RAM guard (2.2 GB private), not a crash.
