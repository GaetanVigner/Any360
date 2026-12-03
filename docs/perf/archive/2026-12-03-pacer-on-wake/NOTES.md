# 2026-12-03: the spin pacer's idle back-off and GPU gate on top of sys-wake-latency (branch sys-wake-pacer)

## Why

I profiled jobs and stream on the small lane at the tip of sys-wake-latency (3b75129) and counted the any360::sys
costs a frame that take CPU, leaving out the waits that block:

- **KeDelayExecutionThread, jobs:** 442 calls a frame for 2.4 ms. These are the bench title's render thread polling
  with zero-interval delays (yields): the fence of two frames ago, the occlusion queries, ring space. Titles' D3D
  polls their fences the same way.
- **Stream:** NtReadFile 0.45 ms a frame, LDIDecompress 0.50 ms, the layer's file time 0.14 ms.
- **Locks, heap and the rest:** under 0.02 ms a frame each.

The yields are the biggest cost. The spin pacer's idle back-off (c75f181) and its GPU-keyed gate (61e1289), which were
on branch pacer-gpu-gate, target exactly them. They are cherry-picked here onto sys-wake-latency: 9200b45 and 536bdd3.

## Results (5 v 5, uncapped; 720p/, 720p-split/, 1440p/)

At 720p (the bench's base resolution), wake = sys-wake-latency, pacer = wake + back-off + gate:

| scene, profile | FPS wake -> pacer | 10% low | 1% low |
|---|---|---|---|
| jobs, 0x3 + Radeon | 359.9 -> 397.9 (z 2.19) | 279.8 -> 279.1 | 253.3 -> 211.6 (z 2.61, worse) |
| stream, 0x3 + Radeon | 387.6 -> 401.4 (z 1.98) | 282.4 -> 276.7 | 233.3 -> 210.3 (z 0.94) |
| city, 0x3 + Radeon | 418.3 -> 420.2 | 289.4 -> 284.2 (z 1.98, worse) | 242.6 -> 226.5 (z 1.57) |
| jobs, 0xFF + NVIDIA | 843.8 -> 924.1 (z 2.61) | 733.2 -> 775.7 (z 2.40) | 620.2 -> 678.9 (z 2.61) |
| city, 0xFF + NVIDIA | 858.5 -> 929.6 (z 1.78) | 718.0 -> 779.6 | 630.0 -> 671.0 |

The two commits measured apart on small at 720p (720p-split/, wake / back-off only / back-off + gate):

| scene | 1% low |
|---|---|
| jobs | 257.0 / 198.7 / 203.7 |
| city | 238.4 / 209.2 / 217.6 |

The idle back-off alone costs the lows. The gate on top changes nothing measurable (z within 1). With the host's
priority boost now off, a thread that backed off into a sleep is picked up later on two busy cores.

At 1440p (`--scale 2`, the owner's target resolutions; main = 36e8c6d):

| scene, profile | FPS main / wake / pacer | 10% low | 1% low |
|---|---|---|---|
| city, 0x3 + Radeon | 169.5 / 169.7 / 169.6 | 150.5 / 150.5 / 149.7 | 133.1 / 133.4 / 132.6 |
| jobs, 0x3 + Radeon | 168.3 / 168.5 / 168.4 | 148.7 / 148.6 / 148.8 | 132.0 / 130.0 / 131.7 |
| city, 0xFF + NVIDIA | 752.8 / 736.4 / 785.1 | 608.9 / 632.0 / 657.3 | 543.0 / 548.9 / 549.5 |
| jobs, 0xFF + NVIDIA | 664.3 / 685.6 / 690.2 | 567.0 / 610.7 / 605.5 | 480.0 / 525.9 / 517.3 |

At 1440p the small lane is GPU-bound (GPU 100%, about 169 FPS) and all three builds are equal. On lane A the wake
change and the pacer raise the lows: jobs 10% low +7-8%, 1% low +8-10%, though not proven at 5 runs. sys-wake-latency
loses no low at 1440p either.

## Decision

- sys-wake-latency (3b75129) stays as sent to the in-game check. It has no regression at 1440p.
- The pacer stack is kept off sys-wake-latency. Its proven 1% low loss on two cores at 720p goes against the
  lows-first rule, although it gains on lane A and is neutral at 1440p.
- Next step: make the idle back-off not cost the lows on two busy cores, then measure again at 720p and 1440p. For
  example, back off only while no thread is ready on the process's processors, or back off by yielding rather than
  sleeping.
