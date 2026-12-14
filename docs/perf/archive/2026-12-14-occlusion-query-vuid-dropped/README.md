# Occlusion query VUID-vkCmdBeginQuery-None-00807: stopped at the reproduction (2026-12-14)

Stopped by the 2026-12-14 freeze (finish in-progress work only) before any code change. This branch holds the
reproduction and the analysis so far.

## What the replay showed

`gfx_replay F:\Crackdown\captures\city.a360cap --gpu <NVIDIA|Radeon>` with `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`,
built from main 667cb8ce (Any360 0.1.755), cores 0x0F00 under `-Lane AB` (`occq_repro.ps1`, output in
`replay-validation.txt`). Both GPUs report the same:

- **VUID-vkCmdBeginQuery-None-00807, 7 times**: "All queries used by the command must be unavailable". An occlusion
  query index is begun a second time without a `vkCmdResetQueryPool` in between.
- **VUID-VkClearDepthStencilValue-depth-00022**: 10 reports, after which the layer stops counting. A depth clear
  value outside [0, 1] without VK_EXT_depth_range_unrestricted. This is a separate bug that nothing tracks yet.

## Where it stopped

The renderer's only `vkCmdBeginQuery` is the occlusion query in `RecordJob` (`query_pool_`, layer/gfx/src/vulkan/renderer.cpp).
Indices are `kQueriesPerBatch * current_ + queries_used_`, taken once per chain (`query_chain_`). Each batch range is
reset in `b.cb` when the batch begins. The chain resets at `DispatchChunk`, `EndRendering`, `OcclusionQuery` and the
submit, where `queries_used_ = 0`. Suspects not yet checked:

1. The submit sets `queries_used_ = 0`, but the batch range is reset only when the batch's `b.cb` begins. If
   recording goes on in the same batch slot after a submit without beginning `b.cb` again, index 0 onwards is
   reused without a reset.
2. A chain that outlives a command buffer piece on the inline path. `recorded_.query` is cleared at batch begin, but
   the chain index is not.

Next steps if resumed: log (batch, index, command buffer) at each begin and reset in the replay to see which
suspect it is, then fix it. Add a `gfx_render_tests` case that runs occlusion queries across a submit and across
pieces with validation on, then run the suite on both GPUs.
