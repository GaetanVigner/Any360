# Renderer-thread memmove (gpu-functions row 6): partial

Branch gpu-rthread-memmove, base 636a3a5c (0.1.694). The row stays **open**: neither >=100x nor a limit proof yet.

## Attribution (city, lane A, --scale 2, cpu_profile by line)

| cost a draw (rdtsc ticks, timer overhead included) | ticks |
|---|---:|
| system constants (buffer 0, 544 B): memcmp, a hit 99.8% | ~57-62 |
| float vertex constants (buffer 1, 64 B): written every draw | ~45 |
| float pixel constants (buffer 2, 16 B): written every draw | ~44-60 |
| DrawJob value-init (768 B) | 38 |
| DrawJob hand-over copy into the recording task (768 B) | 60 |
| bool/loop (160 B) and fetch (768 B) constants: hits 99.96% / 98.6% | small on city |

By line, the profiled memmove on city is mostly renderer.cpp put (the memcmp/memcpy of the constant buffers),
the jobs push, and async_renderer.cpp:267 (the register-run copy). The renderer thread is ~26% of the process
and memmove 14% of it.

## Change landed: draw jobs zero only their head and hand over only the bindings they hold

512 of the job's 768 bytes are views/samplers; only view_count/sampler_count entries are read (MakeTextureSets).
The job is made unset, its head zeroed, and `CopyTo` copies the head plus the used bindings; the recording
thread makes sets in place instead of copying each job again.

| scene (lane A, 6 alternating runs, first dropped) | FPS before | FPS after | renderer thread ms/frame | allocs/frame |
|---|---:|---:|---|---|
| city | 883.2 | 880.5 (-0.3%) | 1.116 -> 1.106 | 56.2 -> 56.7 (no change in kind) |
| gpu | 523.0 | 540.6 (+3.4%) | 1.899 -> 1.825 | 106.1 -> 105.5 |
| exports | 177.1 | 179.0 (+1.1%) | 2.170 -> 2.056 | 987.1 -> 987.0 |

The change adds no allocations. Profiled memmove share: city 14% -> 14% of the renderer thread (4.0% -> 3.9% of
the process); gpu 11% -> 10% (2.5% -> 2.3%). So the job copies were only partly counted as memmove; the city
memmove is the constant-buffer path.

Pixel identity: the Crackdown interior (70 frames) and ss_race (5 frames) replays are identical before/after on
NVIDIA and Radeon, both synchronous and with --async. gfx_cp_tests green.

## Tried and dropped: register write counts (register-counts-tried.patch)

The async renderer counted writes per 8-register block, and the renderer skipped the compare of the bool/loop
and fetch constants when no block had been written since its last put (keyed by renderer, per block).
- Interior replay (NVIDIA, 6 runs): constants phase 54.0 -> 59.8 ms with it, 57.0 with the reuse turned off. Fetch
  constants are written before 99% of draws there, so there was nothing to skip.
- City: -1.2% FPS (noise); the compares it removes are ~0.03 blocks written a draw, but they were cheap
  already.
It also touched AsyncRenderer::Execute (row 8's code). Dropped.

## What is left (the row's next step)

The steady cost is the 544-byte system-constants compare on every draw and the float-constant writes into the
write-combined ring. A >=100x path has to stop rebuilding/comparing the system constants per draw (dirty flags
from the state that feeds them, so that unchanged draws do no work) and to write the float constants straight
from the register run into the ring. The floor is the bytes that change: ~80 B into WC memory a draw (~2-3 ns).
