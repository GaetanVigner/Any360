# 2026-12-03: two small-lane renderer costs tried after MarkWritten, both rejected

Both changes were measured against main at 8851a53 and left out because their measure did not confirm a gain.
They are kept here so later passes start from what was measured.

Both A/Bs ran 5 v 5, alternating; lane a is cores 0-7 + NVIDIA with 24000 frames, the small lane is cores 0-1 +
Radeon with 7000 frames. Other sessions' builds were running at the start and the end of both. Every bench scene's
`--check` passed on both GPUs for both changes.

## 1. Skipping the constants comparison when their registers were not written

### What the profile showed

At 8851a53, on the small lane, the renderer thread's largest line in a DLL was the dedup of constant buffers in
`Draw` (`put`). Its `memcmp` of each buffer against the last draw's took 1.6% of the cycles.

### What was tried

- `AsyncRenderer` gave each `DrawCall` the register blocks written since the draw before (`DrawCall::written`).
- The renderer gathered those blocks over draws and skipped the comparison, and the float packing, of a buffer
  whose registers no block covered, for the same source (the same shader, or the same registers).
- A `gfx_cp_tests` case checked the blocks handed over.

### Measure (`constants-skip/summary.txt`)

| Scene, lane | FPS before | FPS after | p |
|---|---|---|---|
| city, lane a | 957 | 917 | 0.151 |
| msaa, lane a | 764 | 756 | 0.310 |
| city, small | 294 | 299 | 0.857 |
| msaa, small | 230 | 226 | 0.008 (worse) |

The comparison it saved is cheap next to the rest of `Draw`, and the extra bookkeeping cost as much.

## 2. Recording threads by the processors the process may run on

### What the profile showed

On the small lane, 11% of the renderer thread is spent waking threads (`NtAlertThreadByThreadId`). `AutoRecordThreads`
counts the machine's hardware threads (16 here), so the bench records on 4 threads even when only 2 cores are
allowed.

### What was tried

`AutoRecordThreads(allowed)` counted `UsageMeter::AllowedProcessors()` instead. That gave no recording threads on 2
cores (recording inline) and 2 threads on 8.

### Measure (`record-threads/summary.txt`)

| Scene, lane | FPS before | FPS after | Other |
|---|---|---|---|
| city, small | 315 | 300 (p = 0.063) | draws 2.76 -> 3.09 ms |
| msaa, small | 240 | 229 (p = 0.008) | 10% low 216 -> 163, draws 1.75 -> 2.35 ms (p = 0.008) |
| city, lane a | 865 | 947 (p = 0.095) | |
| msaa, lane a | 769 | 768 | |

- **Small lane:** recording inline on 2 cores is worse. With 4 recording threads, the driver's work on the recording
  threads overlaps the renderer thread's preparation even on 2 cores.
- **Private memory:** 150-170 MB less on the small lane and 41-44 MB less on lane a (p = 0.008). Fewer threads,
  fewer command pools.
- **Possible follow-up:** a variant keeping 2 threads below 6 processors (memory down, no inline recording) is not
  measured yet.

## What is left on the small lane

- **City** stays CPU-bound on the 2 cores.
- **Scheduler waits:** the title thread's `Scheduler::Delay` waits and the wake-ups are opt2's work.
- **`VulkanRenderer::Draw`** is 10% of the cycles, spread over many lines with none above 0.9%.
- **msaa** is GPU-bound at about 4.1 ms of GPU a frame.
