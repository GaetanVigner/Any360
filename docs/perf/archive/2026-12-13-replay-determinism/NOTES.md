# City replay non-determinism: already fixed by b77dde1f; guarded by gfx_replay_determinism

Report (opt1, 2026-12-11): two replays of city.a360cap with one gfx_replay build gave 0 of 21 identical frames
(`gfx_replay city.a360cap --gpu Radeon --swaps DIR`, scale 1, affinity 0x5000, SHA-256 of each PNG, run 1 against
run 2). The command processor's packet digest was stable, so the cause was in the renderer.

## Bisect (same setup: Radeon, scale 1, 0x5000, two runs each, SHA-256 of swap_N.png)

| build | identical frames |
|---|---|
| bb1f5410 (opt1's base) | 0 / 21 |
| a0ee2009 | 0 / 21 |
| b77dde1f "2x depth layers loaded whole (partial loads left stale depth tiles on AMD)" | 21 / 21 |
| 26350dd2, 4fc698eb, 1abc33a1, d7e949c7, 3fc8aec7 | 21 / 21 |
| 0cedb024 (0.1.713) | 21 / 21 |

Before the fix the two runs differed in rows 0-245 of every frame (22% of the pixels, 72% of those by more than 16):
partial loads of 2x depth layers left tiles holding whatever the image's memory held, different from run to run.

On 0.1.713 every mode is deterministic: city 21/21 on NVIDIA (sync; --async --threads 2; --threads 4; --bench) and
Radeon (sync; --async --threads 2), scale 1 and 2; interior.a360cap 70/70 on both GPUs (--async --threads 2, scale 2).
NVIDIA's frames are the same in all its modes; NVIDIA against Radeon differ (driver arithmetic), as expected.

## Guard

`gfx_replay --digest` prints an FNV-1a hash of each presented frame. The ctest `gfx_replay_determinism`
(layer/gfx/tests/replay_determinism.cmake), run by layer/sys/test.ps1 on each GPU of the suite, replays each capture
twice in separate processes at scale 1 and 2 with --async --threads 2 and fails on any frame that differs: the
synthetic capture gfx_render_tests writes, and the title captures in ANY360_REPLAY_CAPTURES (never committed).
Proof: the script fails on a0ee2009's replay (0 of 21 at both scales, `ctest-proof-a0ee2009.txt`) and passes on
b77dde1f's (`ctest-proof-b77dde1f.txt`), city on Radeon without the 0x5000 affinity; both builds had only --digest
added.
