# Occlusion query over a pass break: VUID-vkCmdBeginQuery-None-00807 fixed (2026-12-15)

`VulkanRenderer::Draw` took the draw's occlusion query index from the open chain before the pass check. When the
draw's targets differ from the open pass's, `EndRendering` ends that pass, closing the query and resetting the chain,
but the draw still held the old index. The new pass then began that index again with no reset in between. The
validation layer reports VUID-vkCmdBeginQuery-None-00807, and the first pass's samples are lost: the guest reads a
count too low. The index is now taken once the draw's pass is settled, so a draw that ends a pass starts a new chain.
The lead and the first draft came from the gpu-fn-writeback session.

Hit: every title whose occlusion queries span a change of render targets. Crackdown's city capture had 7 per GPU.

| Check | Before | After |
|---|---|---|
| gfx_render_tests "occlusion query over two passes" (always on; one guest query over draws into two colour targets), both GPUs | 4096 of 8192 samples, 1 host query, exit 1 | 8192 of 8192, 2 host queries, exit 0 |
| 00807 under validation in gfx_render_tests, NVIDIA / Radeon | 2 / 2 | 0 / 0 |
| 00807 in the Crackdown city capture replay with validation, NVIDIA / Radeon | 7 / 7 | 0 / 0 |
| City replay frames, fixed against main (main against main) | | 21 of 21 identical on both GPUs (21 of 21) |

Cores 0x0F00, `-Lane AB`. The remaining city-replay validation error, VUID-VkClearDepthStencilValue-depth-00022, is
separate: the gpu-fn-writeback session is fixing it. Raw output: `test-before.txt`, `test-after.txt`,
`replay-images.txt`.
