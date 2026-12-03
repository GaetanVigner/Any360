# 2026-12-03: recording threads counted on the processors the process may run on, two below 12

## Change

`VulkanRenderer::AutoRecordThreads(allowed)` counts the processors the process may run on
(`UsageMeter::AllowedProcessors()`, passed by the bench and the ReXGlue binding), not the machine's.

| Processors | Recording threads |
|---|---|
| 1 | 0 |
| 2 to 11 | 2 |
| 12 and up | 4 |

**Before:** the count came from the machine's hardware threads, so 4 threads ran on this 16-thread machine even on a
2-core mask.

**Rejected variant:** no recording threads below 6 processors, recording inline. It lost on 2 cores: msaa 240 -> 229
FPS and its 10% low 216 -> 163 (archive 2026-12-03-gfx-rejected-small-lane). Two threads keep the overlap of the
driver's recording with the renderer thread's preparation.

**Memory:** each recording thread holds a command pool per batch and its descriptor pools, so fewer threads take
less memory. RAM is tight on the targets.

**When the mask is applied:** the ReXGlue binding counts the processors when the renderer is made. If the mask is
applied later than that, the machine's processors are counted, as before.

## Test

`gfx_render_tests` checks the counts: 1 -> 0, 2 -> 2, 8 -> 2, 11 -> 2, 12 -> 4, 16 -> 4. Every bench scene's
`--check` passed on both GPUs, and the suite is green.

## Measure

Before: main at 8851a53, 4 recording threads. After: 2. Other sessions' builds were running throughout.

**Both lanes, 5 v 5 (`both-lanes/summary.txt`):**

| Scene, lane | FPS | 1% low | Private memory |
|---|---|---|---|
| city, lane a | 930 -> 930 (p = 0.841) | 660 -> 663 | 960 -> 917 MB (p = 0.008) |
| msaa, lane a | 767 -> 775 (p = 0.421) | 516 -> 515 | 991 -> 948 MB (p = 0.008) |

On the small lane the 5 v 5 was too noisy to decide (city 303 -> 257 FPS, p = 0.22), so it was run again 7 v 7.

**Small lane, 7 v 7 (`small-7v7/summary.txt`):**

| Scene | FPS | 10% low | 1% low | Private memory |
|---|---|---|---|---|
| city | 284.0 -> 283.6 (p = 1.0) | 237 -> 241 | 196 -> 194 | 914 -> 860 MB (p = 0.001) |
| msaa | 214.8 -> 215.8 (p = 0.165) | 168 -> 168 | 134 -> 134 | 953 -> 889 MB (p = 0.001) |

**Memory saved:** 43 MB on lane A, 54-64 MB on the small lane. No frame rate or low is worse.
