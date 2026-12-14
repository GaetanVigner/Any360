# AOT shaders and pipelines: where first-run time goes (2026-12-13)

**Paused by the 2026-12-14 freeze; measurements done, pack not started** (branch aot-shaders-dropped): only the measurement phase was
done. Why the pack was worth building, from the tables below: a cold driver cache costs 1.2-17.8 s of pipeline
creation per capture (NVIDIA 36-51x warm, Radeon 426-942x), which recipes shipped in a pack can move to warm-up
before the first draw; on a warm driver cache SPIR-V translation (24-263 ms) is 29-38% of a first run on NVIDIA and
84-91% on Radeon, which pre-translated SPIR-V removes. Not done: the pack format, the offline tool, the runtime load
and fallback, their ctests, and the variant runs with compile threads on. Warm-up already creates pipelines from
recorded microcode (WarmUpPipelines, only with compile threads), so the pack would feed it.

`gfx_replay <capture> --gpu NVIDIA` on aot-shaders 56d7bd69 (first-run counters), no recipe store, compile threads
off (pipelines made at the draw), lane A (cores 8-11), RTX 5070 Ti.

## NVIDIA, cold and warm on a private driver cache

Each capture gets its own empty driver cache folder (`__GL_SHADER_DISK_CACHE_PATH`, `__GL_SHADER_DISK_CACHE=1`,
`__GL_SHADER_DISK_CACHE_SKIP_CLEANUP=1`; the user's caches untouched), replayed twice: cold (empty folder), then warm
(same folder). The folders filled on the cold run (1.5-12 MB) and did not grow on the warm one: the driver honours
the redirect on Windows. Logs and runner: [nvidia-cold-warm/](nvidia-cold-warm/).

| capture | shaders translated, cold / warm | pipelines created, cold | created, warm | cold / warm | translation share, cold | warm |
|---|---|---|---|---|---|---|
| Crackdown city | 112 in 72 / 64 ms | 88 in 5231 ms | 145 ms | 36x | 1% | 30% |
| Crackdown interior | 120 in 77 / 65 ms | 93 in 5328 ms | 129 ms | 41x | 1% | 33% |
| CoD BO ref_spawn3 | 248 in 258 / 218 ms | 181 in 17761 ms | 366 ms | 49x | 1% | 37% |
| Split-Second ss_race | 412 in 254 / 222 ms | 235 in 17723 ms | 350 ms | 51x | 1% | 38% |
| TDU drive | 250 in 117 / 104 ms | 236 in 9386 ms | 252 ms | 37x | 1% | 29% |
| Simpsons homer | 54 in 27 / 24 ms | 36 in 1718 ms | 43 ms | 40x | 2% | 35% |

Share = translation / (analysis + translation + creation). Analysis (AnalyzeUcode) is 1-9 ms everywhere.

- A cold driver cache costs 1.7-17.8 s of pipeline creation per capture (36-51x the warm cost): the stutter a first
  run sees. A pack cannot ship it (driver blobs are never shipped); its recipes let warm-up create these pipelines
  before the draw that needs them, and the graphics pipeline library session can prebuild libraries from the pack's
  shader list.
- SPIR-V translation is 24-258 ms per capture whatever the driver cache: 1-2% of a cold first run, 29-38% of a warm
  one (once the driver cache is warm, translation is what is left). A pre-translated pack removes it.

## Radeon (0x5000 profile), cold and warm with the user's VkCache set aside

AMD's Windows Vulkan driver has no known cache-path variable, so under -Lane AB (cores 0x5000) the user's
`%LOCALAPPDATA%\AMD\VkCache` was renamed aside, each capture replayed cold then warm on a fresh cache, that cache
renamed aside (`VkCache.aot-run-<stamp>-<capture>`, kept), and the user's folder put back: 1725 files and 1822303172
bytes before and after. The driver wrote a fresh one-file VkCache each time (0.5-4 MB), and cold creation is
426-942x the warm one, so the runs were cold. Logs, runner and its output: [radeon-cold-warm/](radeon-cold-warm/).

| capture | shaders translated, cold / warm | pipelines created, cold | created, warm | cold / warm | translation share, cold | warm |
|---|---|---|---|---|---|---|
| Crackdown city | 112 in 68 / 57 ms | 88 in 3761 ms | 6.6 ms | 570x | 2% | 87% |
| Crackdown interior | 120 in 69 / 64 ms | 93 in 4000 ms | 7.5 ms | 533x | 2% | 87% |
| CoD BO ref_spawn3 | 248 in 253 / 224 ms | 181 in 14037 ms | 14.9 ms | 942x | 2% | 91% |
| Split-Second ss_race | 412 in 263 / 228 ms | 235 in 12406 ms | 18.5 ms | 671x | 2% | 90% |
| TDU drive | 250 in 120 / 103 ms | 236 in 7241 ms | 17.0 ms | 426x | 2% | 84% |
| Simpsons homer | 54 in 26 / 25 ms | 36 in 1242 ms | 2.7 ms | 460x | 2% | 87% |

- Cold: 1.2-14.0 s of pipeline creation per capture, translation 2%-2% of the first run.
- Warm: the driver's own cache makes creation almost free (2.7-18.5 ms), and translation (25-228 ms) is
  84%-91% of what is left: on this driver a pre-translated pack removes most of a warm first run.

## Earlier runs on the shared driver cache (not controlled)

The same six captures on the user's shared NVIDIA cache, twice ([first-run/](first-run/), [first-run-run2/](first-run-run2/)):
pipeline creation city 145 -> 5958 ms, interior 145 -> 2421 ms, CoD 13.6 -> 20.8 s from the first pass to the
second. The shared cache's state is not under the run's control (other runs evict from it), so those passes are
neither cold nor warm; the first report of them as "warm" was wrong. Translation matched the table above.

## Next

The three variants (no pack, recipes only, recipes + SPIR-V) with compile
threads on: cold start to first frame, lows, dropped or late draws, CPU and RAM, images identical.
