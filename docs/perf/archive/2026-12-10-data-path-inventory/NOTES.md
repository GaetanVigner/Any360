# Data-path inventory (docs/perf/gpu-functions.md, data path section)

Any360 0.1.625 (509f047), bench v2 at `--scale 2`, uncapped. Lane A: `--gpu NVIDIA`, cores 0-7 (mask 0xFF); lane B:
`--gpu Radeon`, cores 14-15 (mask 0xC000). Each of city, stream, exports and exports-stream ran ~25 s; 6 s after its
start `tools/cpu_profile.ps1 -Seconds 15 -Top 80` sampled it from cores 8-13.

Files: `<lane>-<scene>.bench.txt` (the bench's report: FPS, ms a frame by part, renderer paths, GPU ms by kind),
`<lane>-<scene>.prof.txt` and `.prof.txt.csv` (cycles by thread and function). small-stream has no profile (the
sampler could not load the symbols while the scene started). `rank.py <dir> [prefixes]` (it reads the reports as `<lane>-<scene>.log`, their names when measured) turns the CSVs into ms a frame
for the data-path functions: cycles / (cycle rate x sampled frames), the cycle rate being the CSV's cycles over the
processors used times the seconds sampled.

The sampler slows lane A (city 548 FPS under it, against 642 on main and 775 with 913e85c without it), so the sampled
ms are upper bounds. The bench's own counters (texture load, hash and staging; write-backs; GPU timestamps by kind)
come from the same runs.
