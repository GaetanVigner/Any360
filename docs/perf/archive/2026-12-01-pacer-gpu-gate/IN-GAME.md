# Pacer GPU gate (480facb) in game, 2026-12-03 (the in-game handler's runs)

The gate was dropped: no game shows a lead that holds, CoD leans lower, and the bench's small lane loses its lows.

## The Simpsons Game, 1440p (`--any360_gpu_scale=2`), lane A (0xFF, NVIDIA)

Main 0.1.576 (592aa81) against main + the gate (c77e2ad). Uncapped, 300 s, same route, 2 alternated pairs,
`tools/frame_lows.py --after 150`; z < 0 means main is below the change.

| | main | + gate |
| --- | --- | --- |
| FPS | 421.2 | 426.3 |
| 10% low | 404.3 | 413.2 |
| 1% low | 346.1 | 358.6 |
| CPU % of a core | 149 | 145 |
| GPU % | 99 | 95 |
| FPS per CPU % | 2.84 | 2.96 |
| private memory | 2.52-2.58 GB | 2.52-2.58 GB |

Rank test z (FPS / 10% / 1% low): -3.51 / -3.10 / -2.01. The small lane (0x3, Radeon) was not run.

## Call of Duty: Black Ops, 1440p, lane A

| | before (c75f181) | + gate (480facb) |
| --- | --- | --- |
| FPS mean (median) | 107.1 (107.7) | 103.2 (103.7) |
| 10% low | 91.0 (88.9) | 86.2 (87.8) |
| 1% low | 78.5 (73.9) | 63.8 (70.7) |
| CPU % of a core / GPU % | 584 / 88 | 602 / 72 (one period's GPU reading off; median 1.20 FPS per GPU %) |
| private memory | 4.0-4.1 GB | 4.0-4.1 GB |

Rank test z (FPS / 10% / 1% low): +1.60 / +0.48 / +1.92: not significant, leaning lower. Logs: `F:\COD BO\routes\ab-pacer1440`.
