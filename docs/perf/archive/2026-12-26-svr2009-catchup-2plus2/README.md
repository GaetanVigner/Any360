# SvR 2009: catch-up 2+2, Any360 0.1.865 against 0.1.1391 (2026-12-26, 10:08 to 10:20)

Before: `build-rel-0865` (Any360 0.1.865, the port's last bench build). After: `build-master-1391` (master ab857ab,
Any360 0.1.1391). Both exes come from before 0.1.1403's lock change. The two arms are on different Any360 versions by design:
this measures the catch-up as a whole, not one step. The 0.1.1439 binds and LinkShaders (pushed later, proven on 0.1.1476)
are in neither arm.

Settings: 4 launches alternating before / after, 170 s each, measured from 30 s to 170 s. Minimized, RTX (lot G, mask 0x0F00).
Scale x2, MSAA 4x, `--vsync=false --any360_gpu_vblank_hz=1000`. The input replay `match2.a360input` ran on presented frames
(`--any360_input_frame_cap_ms=34`). One `-Lane AB` machine lock was held for the whole series.

Each launch was checked:

- Outside load was 1.5 to 8.8 s of CPU per 10 s, under the 10 s limit, so no launch was DISTURBED (`procs.txt`).
- fn-handler ran a scan outside the lock from 10:20 to 10:23. Only after 4's window (10:18:11 to 10:20:31) reaches past 10:20:00. Its outside load from 10:20:00 on was 1.9 to 2.9 s per 10 s, and no scan appears among the five busiest processes, so after 4 counts.
- Every launch stayed on the route: GPU max 61 % / 51 % / 61 % / 51 % (system).
- Each launch logged 0 ram-guard lines.
- Free RAM at start was 10.2 / 9.6 / 9.6 / 9.7 GB.

| | Before (0.1.865) | After (0.1.1391) |
|---|---|---|
| Steady FPS, mean (median) | 344.2 (341.6) | 348.1 (386.1) |
| 10 % low, mean (median) | 276.7 (241.7) | 305.9 (274.1) |
| 1 % low, mean (median) | 53.1 (51.1) | 49.8 (54.8) |
| Dips: 1 % low, slowest frame | 23.1 FPS, 121 ms | 24.2 FPS, 113 ms |
| CPU % of a core, mean | 266 | 256 |
| GPU %, mean | 42 | 34 |
| Private memory, mean (max) | 3251 MB (3322) | 3469 MB (3611) |

- **Frame rate:** no significant change. The z scores are steady −0.38, 10 % low −1.72 and 1 % low +0.05 (`frame_lows.txt`).
- **Lows:** both arms have one dip a launch, with slowest frames of 100 to 140 ms. These dips were not attributed to PC
  freezes or to the title. Compare these lows only with series run the same day.
- **Usage:** after uses less of the machine for the same frame rate: CPU z +2.94, GPU z +2.43, FPS per GPU % 9.3 → 13.3.
- **Memory:** after uses 218 MB more private memory on average. About 110 MB of it is there from boot, before any texture: 2300 to 2322 MB against 2410 to 2427 MB at 6 textures. The rest grows during the match, with about the same textures (about 900 to 1000) and pipelines (224 to 242). Its cause is not found yet; a memory-region snapshot of both exes follows in an untimed run.
- **Frame rate range:** a launch spans 180 to 540 FPS. The low end is the match; the high end is menu and loading periods.

Files: `ab.log` (series log), `runs.txt`, `frame_lows.txt` (`tools/frame_lows.py --after 30`), `procs.txt`
(outside load every 10 s), and the 4 launch logs.
