| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| VulkanRenderer::Draw | gfx_draw_bench flat draw, timers on, lane B, median of 5 alternated | 386 | 55 | call floor: the same draw's Vulkan calls and constant bytes replayed bare (gfx_draw_bench floor, 55 ns); open: 7.0x above it, gap itemised in NOTES (setup 36, targets 37, constants 69, record 240 ns) |
| VulkanRenderer::MarkWritten | gfx_draw_path_tests --bench, 10 surfaces, a target written again (the skip: 99.4-99.7% of marks in city, gpu, exports) | 2.96 | 2.2 | dependency chain: the call, the rows from the scissor (2 multiplies, 2 clamps) and 4 compares on the surface's own line, ~10 cycles at 4.5 GHz |
| system constants (memmove row) | gfx_draw_path_tests --bench, memo hit (inputs gathered and compared) | 12.4 | 9.5 | bytes: 67 register words gathered (67 loads, 67 stores at 3 + 2 a cycle, ~34 cycles) and 268 bytes compared (~9 cycles) |
| DRAW_INDX DMA, asynchronous renderer | gfx_cp_packet_tests --bench --timers off, lane B, median of 5 alternated | 47.6 | 35 | sync chain: the queue slot, its index and the register runs taken back from the renderer's core, 3 cache-to-cache lines at ~50-70 cycles: 30-40 ns, its middle here (gpu-fn-packets; not measured bare) |
| SET_CONSTANT, 4 dwords | same | 9.34 | 2.6 | parse floor + offset word + 16 payload bytes + one dirty-block OR (gpu-fn-packets); open (3.6x) |
| SET_CONSTANT, 64 dwords | same | 13.64 | 6.5 | parse floor + 256 payload bytes swapped at 32 B a cycle + one dirty-block OR (gpu-fn-packets); open (2.1x) |
