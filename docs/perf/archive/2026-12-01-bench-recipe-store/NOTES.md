# The pipeline recipe store: settings and launches kept, one set warmed (2026-12-01)

Commits dc2401e (bench: `--pipeline-cache`, `--host-msaa`, `--scale`, the warm-up reported) and 0e7264e (the store
keeps each recipe's settings signature and last launch, warms only this launch's settings, drops entries unused for
20 launches, bounds the store at 4096 entries). Before = dc2401e, after = 0e7264e, `tools/bench-recipe-store.ps1` on
lane A (0xFF + NVIDIA), lock held. `lane-a/summary.txt`, the logs and each store's recipes and population log (the
driver's pipeline cache blobs left out).

| Store | Variant | Warmed / stored | Private MB (3 launches) | Pipelines made in play | Frames over 16.7 ms |
|---|---|---|---|---|---|
| clean (this launch's settings only) | before | 3 / 3 | 947, 944, 944 | 0 | 1, 0, 0 |
| clean | after | 3 / 3 | 943, 943, 943 | 0 | 0, 0, 0 |
| polluted (host MSAA 2 and 4, scale 2, both; city and msaa) | before | 21 / 21 | 947, 949, 950 | 0 | 0, 0, 0 |
| polluted | after | 3 / 48 | 949, 944, 942 | 0 | 0, 0, 0 |

- Before, a store written under other settings is replaced by the last launch's recipes and warms all of them (21,
  most of them for settings this launch never draws). After, it keeps every setting's recipes (48) and warms only the
  3 this launch's settings draw; nothing is compiled in play either way.
- Memory and stutter: no difference beyond launch-to-launch noise (942-950 MB on both). The city draws only 3
  pipelines, so the warm-up saved here is 18 pipelines' compilation at start; titles with hundreds of recipes per
  setting are where it counts.
- Kept: the measure confirms the mechanism (only this launch's set warmed, the other sets kept, nothing compiled in
  play) at no cost in memory or stutter.
