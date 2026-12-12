# 2026-12-12: hw-bindless (global heap, buffer device address) dropped for now

**Status:** dropped, branch `hw-bindless` kept on origin as it was (61f7f1ad) for a later pass.

## What landed

v0.1.683 (4fc698eb, archive `2026-12-11-hw-bind-models`): `gfx_bind_bench` and the binding-model device features
(descriptor indexing with update after bind, buffer device address, VK_KHR_push_descriptor,
VK_EXT_descriptor_buffer), enabled only by `DeviceOptions::binding_models`. It is used by the bench only, and the
renderer's device is unchanged.

## Why the rest was dropped

The CPU cost a draw from `gfx_bind_bench` (2000 draws x 29 frames, two runs each, 0 wrong pixels, 0 validation
errors; raw output in `2026-12-11-hw-bind-models/bind-A-nvidia.txt` and `bind-B-radeon.txt`):

| model | NVIDIA RTX 5070 Ti, cores 0x0F00 (ns a draw) | Radeon iGPU, small profile 0x5000 (ns a draw) |
|---|---|---|
| cached texture set (renderer today, set found) | 63.6, 62.1 | 76.5, 81.1 |
| set made for the draw (allocated, written, bound) | 120.3, 136.3 | 120.5, 120.8 |
| heap (one update-after-bind set, indices pushed) | 61.0, 58.3 | 73.3, 107.6 |
| heap + buffer device address (no set bound a draw) | 44.4, 45.0 | 75.5, 55.6 |
| push descriptors | 67.5, 74.9 | 124.8, 219.7 |
| descriptor buffer | 91.5, 101.2 | 152.0, 171.7 |

- A heap binds no faster than a cached set: 58-61 vs 62-64 ns on NVIDIA, and on the Radeon 73-108 vs 77-81 ns, a gap
  inside the Radeon's noise. Its gain is only where the renderer makes a set, about 55-70 ns a set made.
- Push descriptors and descriptor buffers are slower than cached sets on both GPUs.
- Buffer device address saves 18 ns a draw on NVIDIA. The Radeon's two runs disagree (75.5 and 55.6 ns), and it would
  move every constant read in the translated shaders from uniform buffers to address loads. That GPU cost was not
  measured on the GPU-bound Radeon lane.

The sets made were the cost to remove, and keeping texture sets across batches (`hw-texsets`, archive
`2026-12-12-hw-texsets`) removed them without touching the shader translator. The sets made a frame went from
146-953 to 0-78 on the TDU, Simpsons, CoD and Split/Second replays; Crackdown city went from 587 to 419.

## When to reopen

Reopen if a later profile shows set binding, rather than set making, as a draw's cost on the small devices. Reopen
buffer device address only with a GPU-side measure of address loads against uniform buffers on the Radeon. The branch
holds the instrumentation (the counters and the `MakeTextureSets` timers); the counters have since landed separately
with `hw-texsets`.

## This branch

`hw-bindless-dropped` is origin/main (bf9c9d65) with this session's own two commits cherry-picked: the WIP 61f7f1ad
(as eb84e1f6) and this note. The WIP was written on top of unmerged branches (gpu-fn-submit, gpu-fn-writeback,
gpu-fn-packets, gfx-memexport-log, gfx-async-queues). Its conflicts were resolved by keeping the WIP's file versions,
so the code does not build alone on main: it is kept for reading, not for building.
