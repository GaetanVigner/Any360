# 2026-12-11: binding models measured (workstream 3: descriptor indexing, buffer device address)

**Question.** Draws cost 470-710 ns against a ~55 ns floor (gpu-functions.md rows 1-2). Would a global texture/sampler
heap indexed per draw (descriptor indexing, update after bind), constants read by buffer device address, push
descriptors or VK_EXT_descriptor_buffer cut the binding work of a draw?

**Tool.** `gfx_bind_bench` (new, registered with the suite and run under the validation layer on each GPU). It records
one frame of indexed draws in one dynamic-rendering pass by each binding model. Per draw it writes the changed
constant bytes into a mapped ring and binds the resources the model's way. Textures and samplers change every draw
(64 views and 4 samplers). It reports CPU recording ns a draw and checks every pixel of each model's last frame. The
device features it needs are turned on only by `DeviceOptions::binding_models`, which the renderer does not set: titles'
devices are unchanged.

| model | what a draw records |
|---|---|
| sets-hit | the renderer today when the batch's set cache has the set: three sets bound with five dynamic offsets |
| sets-miss | the renderer when it does not: the set allocated, written (an image and a sampler), bound |
| push | VK_KHR_push_descriptor: the texture set pushed, the constants' set bound with its offsets |
| heap | every view and sampler in one update-after-bind set bound once a frame; the draw's indices pushed (8 B), the constants' set bound with its offsets |
| heap-bda | the heap, with the constants' addresses pushed with the indices (48 B): no set bound a draw |
| descbuf | VK_EXT_descriptor_buffer: the constants' five descriptors written into a ring, two set offsets a draw |

## Results (ns a draw, 2000 draws x 29 frames; raw output in bind-A-nvidia.txt, bind-B-radeon.txt)

| model | lane A: RTX 5070 Ti, cores 0x0F00 (runs 1-2) | lane B: Radeon iGPU, small profile 0x5000 (runs 1-2) |
|---|---|---|
| sets-hit | 63.6, 62.1 | 76.5, 81.1 |
| sets-miss | 120.3, 136.3 | 120.5, 120.8 |
| push | 67.5, 74.9 | 124.8, 219.7 |
| heap | 61.0, 58.3 | 73.3, 107.6 |
| heap-bda | 44.4, 45.0 | 75.5, 55.6 |
| descbuf | 91.5, 101.2 | 152.0, 171.7 |
| heap slot written (once a view) | 9.4, 9.5 | 6.9, 8.5 |

All models: 0 wrong pixels. Validation layer on both GPUs: 0 errors (the one warning, WARNING-vkGetDeviceProcAddr-device,
comes from the device loader). Device support: NVIDIA (596 driver) and the Radeon (AMD Windows driver) have
everything; the N100 (Mesa 25.2.8 ANV, vulkaninfo in the any360-stream container) reports descriptor indexing with
update after bind (1M sampled images and samplers), push descriptors, descriptor buffer, buffer device address and
256 bytes of push constants.

Reading:
- Binding a cached texture set costs what a heap with pushed indices costs (lane A 62-64 vs 58-61 ns; lane B 77-81 vs
  73-108, lane B's noise as large as the gap). A heap only gains where the renderer *makes* sets, not where it binds them.
- Push descriptors and descriptor buffers cost more than cached sets on both GPUs: dropped.
- Constants by buffer device address (heap-bda) remove the per-draw set bind: -18 ns a draw on lane A. Lane B's two
  runs disagree (75.5, 55.6); not shown there. It would also move every constant read from uniform buffers to
  address loads on the GPU, whose cost on the GPU-bound lane B is not measured.

## How often the renderer makes a set (replays, lane A, `gfx_replay` with counters; raw in replays-texture-sets.txt)

| capture | sets looked up | sets made | made a frame |
|---|---|---|---|
| Crackdown city | 63837 | 10961 (17.2%) | 522 |
| CoD BO ref_lamp | 821 | 496 (60.4%) | 248 |
| TDU drive | 8315 | 953 (11.5%) | 953 |
| The Simpsons street | 1408 | 292 (20.7%) | 146 |
| Split/Second race | 10004 | 3475 (34.7%) | 695 |

The counters (`RendererStats::texture_sets`, `texture_sets_made`) sit on gpu-fn-submit's `MakeTextureSets` and land
after it (branch hw-bindless). At the micro-bench's ~55 ns between a made and a cached set, the most a heap could save
is 146-953 x ~55 ns = 0.01-0.05 ms a frame of recording-thread time. The renderer's real cost of making a set (key,
cache insert, a signed and an unsigned image per fetch) is larger than the bench's two descriptors: opt1 measured
350-740 ns a miss on the inline path. The threaded path's own cost is being timed next (hw-bindless); that number
decides between sets kept across batches (no shader change), the heap, or a limit proof.

**Status:** open. This step lands the measuring tool and its results; no renderer behaviour changes.
