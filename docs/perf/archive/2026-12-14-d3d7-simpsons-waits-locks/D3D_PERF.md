# Native D3D runtime against the title's

simpsons, 2026-12-15, Any360 0.1.773: in game (`--simpsons_ring_bench`, `ingame/ring_bench.txt`), each outermost call runs Any360's native or the title's code, the side drawn at random, the calls inside it on the same side, timed with the TSC less the bench's bookkeeping; medians in the menus, 10-ns ticks, each time including the calls it makes. The natives allocate nothing on the host heap.

| Case | Calls | Declined | Different | Title (ns) | Any360 (ns) | Speed-up | Title allocated | Any360 allocated |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| RingMakeSpace | 66798 | 0 | 0 | 2690 | 2459 | 1.09x | 0.0 B / 0.000 | 0.0 B / 0.000 |
| BlockOnFence | 4472 | 0 | 0 | 130 | 40 | 3.25x | 0.0 B / 0.000 | 0.0 B / 0.000 |
| D3DVertexBuffer_Lock | 524288 | 0 | 0 | 80 | 50 | 1.60x | 0.0 B / 0.000 | 0.0 B / 0.000 |
| Resource unlock | 6397 | 0 | 0 | 130 | 40 | 3.25x | 0.0 B / 0.000 | 0.0 B / 0.000 |
| D3DVertexBuffer_Unlock | 524288 | 0 | 0 | 50 | 10 | 5.02x | 0.0 B / 0.000 | 0.0 B / 0.000 |
| LockCpu (direct, not bound) | 6397 | 0 | 0 | 400 | 420 | 0.95x | 0.0 B / 0.000 | 0.0 B / 0.000 |
