# 2026-12-02: MarkWritten marks a draw's tile rows with one version, by fills

## Where the generic costs were (small lane, current main at 9c83dd1)

Measured on the small lane (cores 0-1 + Radeon).

**Frame report (`report-*-small-before.log`):**

- **city** is CPU-bound (95% of the 2 cores) at 281 FPS:
  - the renderer's draws take 3.03 ms a frame, of which textures 0.24 ms and the per-draw "submit" part 1.38 ms;
  - the command processor takes 0.67 ms;
  - the GPU takes 1.30 ms.
- **msaa** is GPU-bound: 4.22 ms of GPU a frame, 92% busy.

**Sampled profile of city (`tools/cpu_profile.ps1`, 30 s, `profile-city-small-before.txt`):**

- The title's thread spends most of its share in `Scheduler::Delay` sleeps. That is opt2's scheduler-wake work, left
  out here.
- The renderer thread's own cycles go to:

| Function | Share of the process's cycles | Share of the renderer thread |
|---|---|---|
| `VulkanRenderer::Draw` | 10.4% | 36% |
| `MarkWritten` | 4.0% | 14% |
| `memmove` | 2.7% | 9% |

`Draw` is spread over many lines, with none above 0.9%. `MarkWritten` is the largest single cost, and 3.4 of its
3.9 points are its per-row loop (`profile-city-small-before-lines.txt`):

- each draw marks the tile rows it writes, for each of its targets (about 45 rows at 720p);
- each row got its own `++edram_version_`, writer and `have` store;
- that comes to about 220k dependent iterations a frame.

## Fix

One draw is one write. Every row it covers now gets the same new version, written with three `std::fill_n` over
contiguous ranges, which vectorize.

The comparisons that use the versions keep the same order:

- `SyncAliases`: a row's version greater than what a surface has;
- `SyncDepthIntoColour`: the newest of a colour row and the depth rows over it;
- the shared-group setup.

Two rows of one write never had to be ordered against each other.

## Test

`gfx_render_tests` gains "EDRAM aliasing, writes over many rows":

1. red over all of base 0;
2. green at base 2 over its rows 0-15 (base 0's rows 32-47);
3. blue at base 0 from row 40 down.

Base 0 reads red above row 32, the green it took in before the blue in rows 32-39, and blue below. It passes on
NVIDIA and the Radeon. The existing aliasing, depth-into-colour and bench `--check` scenes are unchanged.

## Measure

`summary.txt` and `ab-*.log`: 5 v 5, alternating, per run the median over its report periods. Lane a is cores 0-7 +
NVIDIA with 24000 frames; the small lane is cores 0-1 + Radeon with 7000 frames. No build was running at the start;
builds were running at the end.

| Scene, lane | FPS | Draws ms a frame | Submit part | Other |
|---|---|---|---|---|
| city, lane a | 646 -> 712 (p = 0.008) | 1.40 -> 1.26 | 0.41 -> 0.28 | 1% low 555 -> 597 (p = 0.095) |
| msaa, lane a | 576 -> 636 (p = 0.008) | 1.53 -> 1.37 | 0.39 -> 0.28 | 1% low 478 -> 518, 10% low 515 -> 565 (both p = 0.008) |
| city, small | 288 -> 306 (p = 0.095) | 3.02 -> 2.73 (p = 0.048) | 1.26 -> 1.16 | lows unchanged within noise |
| msaa, small | 232 -> 234 (p = 0.016) | 2.14 -> 1.92 (p = 0.008) | 0.79 -> 0.57 | 10% low 182 -> 192 (p = 0.008); GPU-bound |

- **Sampled share after the fix:** `MarkWritten` takes 1.8% of the cycles, down from 3.9-4.0%
  (`profile-city-small-after.txt`).
- **Memory:** process memory unchanged, and no allocation is added.

## In game (the in-game handler's A/B, 2026-12-03)

- **Crackdown, 1440p:** median 262 -> 283 FPS (+8%), process CPU -9%, FPS per CPU% up (z 2.0), lows stable.
- **Mirror's Edge:** neutral (175 v 176 FPS).

