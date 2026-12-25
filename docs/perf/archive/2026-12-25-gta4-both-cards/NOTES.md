# GTA IV on both cards, x1 and x2 with MSAA 4x

Any360 0.1.1324 (47111a0d), GTA4Rewrite 0df0375 (work branch, not on its main), 2026-12-24 23:12 to 2026-12-25 01:07.

- Route: the docks replay, 300 s a launch from the same save, vsync off, window minimized, both lanes held.
- 5 launches a setting and a card, alternating; the RTX on cores 0x0F00, the Radeon on 0xF000. Other processes'
  processor time read every 10 s: no sample over one core in any launch (processes whose time Windows does not show are
  not in it).
- Figures: `python tools/frame_lows.py runs-<card>.txt <logs> --after 90`, 100 steady periods a setting.

| Card | Setting | FPS mean | FPS of the median frame time | 10% low | 1% low | CPU, of one core | GPU | Private memory, mean |
|---|---|---|---|---|---|---|---|---|
| RTX | x1 | 24.6 | 25.5 | 21.8 | 15.7 | 218% | 17% | 3,326 MB |
| RTX | x2, MSAA 4x | 19.3 | 19.7 | 17.3 | 13.9 | 186% | 39% | 5,233 MB |
| Radeon | x1 | 12.6 | 12.6 | 11.5 | 10.3 | 129% | 69% | 3,661 MB |
| Radeon | x2, MSAA 4x | 4.0 | 4.1 | 4.0 | 3.9 | 61% | 91% | 5,024 MB |

The lows are means of the periods' lows. Each launch's worst period is left out of them: its 1% low averages 10.7 and
10.2 FPS on the RTX, 8.4 and 3.5 on the Radeon.

Time of the renderer in resolves, median per frame, and the part of it in one resolve done on the processor (colour
format 12, host format 97, to format 6, 1280x720):

| Card | Setting | Median frame | Resolves | That resolve |
|---|---|---|---|---|
| RTX | x1 | 39.2 ms | 21.6 ms | 20.4 ms |
| RTX | x2, MSAA 4x | 50.8 ms | 32.0 ms | 30.2 ms |
| Radeon | x1 | 79.5 ms | 62.0 ms | 60.7 ms |
| Radeon | x2, MSAA 4x | 245.2 ms | 231.0 ms | 229.5 ms |

The time of that resolve includes its wait for the card.

Limits: the replay is timed, so the settings do not show the same scenes, and under 15 FPS the game runs in slow motion
(the Radeon at both settings). Launches of one setting compare with each other.

Profiles: one launch a card at x1, 120 s from 90 s after the start (`RTX-profile.txt`, `Radeon-profile.txt`). These
launches are not in the tables.

verify-docks-0.1.1324.txt: the last report of the docks verify of 2026-12-24 (port 0df0375, 940 s), the source of the title's
entries on 0.1.1324 in db/native_proofs.json.
