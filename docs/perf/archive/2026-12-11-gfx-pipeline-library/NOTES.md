# 2026-12-11: pipelines from VK_EXT_graphics_pipeline_library (workstream 4: pipeline stutter)

**Verdict: kept, switched off by default.** On the title-recipe bench it does not pay off as a default. Cold, it saves
2-15% of the time to make the titles' pipelines on NVIDIA and is mixed on the Radeon. With the driver's caches warm
(every launch after the first), the Radeon makes a whole pipeline in 0.1 ms and one through libraries in 0.6-2.5 ms.
`DeviceOptions::pipeline_library` or `ANY360_PIPELINE_LIBRARY=1` (`=fast`: linked pipelines only) turns it on. The
suite runs it (gfx_render_tests and gfx_pipeline_bench turn it on).

## What it does when on
- Device: VK_KHR_pipeline_library + VK_EXT_graphics_pipeline_library, only with graphicsPipelineLibrary and
  graphicsPipelineLibraryFastLinking.
- Renderer: a pipeline key splits into four library keys:
  - vertex input: topology, primitive restart;
  - pre-rasterization: vertex shader, layout, cull, front face, polygon mode, view mask;
  - fragment shader: pixel shader, layout, depth control, depth format, samples, view mask;
  - fragment output: colour formats, blend, colour masks, depth format, samples, view mask.

  Each library is made once for every pipeline sharing it.
  - Sync: the missing libraries are made at the draw and linked; nothing is ever dropped.
  - Async: linked at the draw when all four libraries exist, otherwise the compiler threads make them and link, as
    main's async path does for a whole pipeline (1 ms wait, then the draw waits a frame).

  The optimized pipeline is today's CreatePipeline, unchanged, compiled on the compiler threads after the new keys,
  and put in place at Swap. The linked pipelines it replaces are destroyed with the renderer. Tessellated keys and
  ANY360_PIPELINE_STATS take the whole path.
- Same image: gfx_render_tests draws three pipelines (shared vertex-input, pre-rasterization and output libraries) in
  four ways: whole, linked only, linked then optimized, and asynchronously linked at the draw. The pixels are
  identical on NVIDIA and the Radeon, under the validation layer too (0 validation errors,
  `gpu-tests-nvidia-radeon.log`). The rest of gfx_render_tests runs with the libraries on.

## Capability (2026-12-11)
| device | GPL + fast linking | shader_object |
|---|---|---|
| RTX 5070 Ti, NVIDIA 610.88 | yes | yes |
| Radeon iGPU, AMD Windows 2.0.353 | yes | yes |
| N100, ANV Mesa 25.2.8 | yes | no |
| Steam Deck, RADV | yes from Mesa 23.1 (not probed live) | yes from Mesa 24.1 |

VK_EXT_shader_object was left out because ANV does not have it, and it would not change the cost below: the shader
compiles are the same work.

## Library reuse in the titles' recipe stores
Taken from the stores (`recipes_stats.py`: validated parse, streamed counts, run under a 512 MB job cap, peak 9 MB).

| store | pipelines | shader pairs | pre-raster libs | fragment libs | output libs |
|---|---|---|---|---|---|
| TDU | 741 | 250 | 235 | 280 | 43 |
| Simpsons | 134 | 54 | 55 | 42 | 19 |
| Crackdown | 664 | 231 | 156 | 156 | 37 |
| Split-Second | 660 | 550 | 587 | 491 | 46 |
| Mirror's Edge | 4096 | 1702 | 672 | 2748 | 50 |
| CoD BO | 527 | 161 | 180 | 250 | 37 |

## Title-recipe bench (gfx_pipeline_bench --recipes)
- Run on fe68dca3 (`Assert-FreshBuild`), both lanes, 3 rounds, one mode a process, the mode order alternated by round.
- The store's warmed recipes are made one after another on one thread, with a fresh application pipeline cache.
- `__GL_SHADER_DISK_CACHE=0` did not keep NVIDIA's disk cache off (round 0 cold, rounds 1-2 warm). The Radeon's cache
  has no such switch. Round 0 is therefore the only cold sample, rounds 1-2 are warm launches.
- Full table: `title-recipes-by-round.md`. Raw output: `title-recipes-bench.log`.

Time to a pipeline, sum over the store, cold (round 0):

| title | NVIDIA whole s | NVIDIA libraries s | Radeon whole s | Radeon libraries s |
|---|---|---|---|---|
| TDU | 19.37 | 16.46 | 12.46 | 12.57 |
| Crackdown | 6.32 | 5.37 | 0.61 | 0.46 |
| Simpsons | 2.59 | 2.41 | 1.87 | 1.51 |
| CoD BO | 25.58 | 24.11 | 13.65 | 19.87 |
| Split-Second | 44.28 | 43.66 | 28.11 | 37.31 |
| Mirror's Edge | 188.12 | 176.82 | 74.68 | 89.27 |

Warm (round 2):
- Radeon, whole: median 0.1 ms on every title.
- Radeon, libraries: median 0.6-2.5 ms, p99 up to 169 ms (CoD BO).
- NVIDIA: equal on most titles. Split-Second is 11.5 s whole against 33.9 s through libraries.

A pipeline whose four libraries all exist links in 2-4 us. Against a cold whole pipeline (median 25-90 ms) that is
over 10,000x. It applies only to the pipelines whose libraries an earlier pipeline already made, among the warmed
recipes:

| title | pipelines linked only | of |
|---|---|---|
| TDU | 48 | 355 |
| Crackdown | 17 | 107 |
| Simpsons | 7 | 65 |
| CoD BO | 7 | 275 |
| Split-Second | 34 | 660 |
| Mirror's Edge | 420 | 2634 |

That is 3-16%. Every other new pipeline pays its shader compiles through the libraries, at the same cost as the whole
pipeline or more.

## Why it is off by default
- **Warm launches.** A cached whole pipeline (0.1 ms on the Radeon) comes back inside main's 1 ms async wait and is
  drawn. The library path takes 1-2.5 ms and more draws wait a frame.
- **Cold launches.** The gain is 2-15% of the compile time on NVIDIA, with losses on the Radeon for CoD BO,
  Split-Second and Mirror's Edge.
- **Background work.** The optimized pipeline compiled after each link doubles the compile work in the background,
  which the 2-core profile pays for.

It would pay if the libraries existed before the first draw. That needs the ahead-of-time shader list, from the AOT
pack session (gpu-fn-renderer-thread, branch `aot-shaders`). Even then, a warm whole pipeline (0.1 ms) leaves little to
win.

## Not measured
- No bench v2 run and no in-game A/B: with the default off, nothing changes for the titles.
- Steam Deck and N100: not run (no machine lane). The capability was probed on the N100 (NAS container).
- The bench's application pipeline cache is fresh each run, while titles keep theirs. A run keeping it would show the
  warm case with both caches.

## Files
- `title-recipes-bench.log`: raw output of the 72 runs.
- `title-recipes-by-round.md`: the table by round (`recipes_rounds.py`).
- `gpu-tests-nvidia-radeon.log`: gfx_render_tests on both GPUs, with and without validation.
- `vulkaninfo-desktop.txt`: the desktop GPUs' extension and feature lines.
- `recipes_stats.py`: the library reuse count from recipe stores.
