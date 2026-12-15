| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| RingMakeSpace | D3D native against the title | 2459.00 | 2040.00 | its callees KickOff and SegmentClose, which it must call (1810 + 230 ns in game, their own proofs 2026-12-03 / 2026-12-10) |
| BlockOnFence | D3D native against the title | 5.04 | 1.06 | call floor only on a passed fence: two loads and a compare, no output (host_d3d_ring_bench, median of 3); a pending fence waits on the GPU |
| D3DVertexBuffer_Lock | D3D native against the title | 17.26 | 3.28 | call floor + 16 output bytes in 32-byte AVX2 stores (host_d3d_ring_bench, VertexBuffer lock merge, median of 3) |
| LockCpu (direct, not bound) | D3D native against the title | 13.07 | 2.55 | call floor + 8 output bytes in 32-byte AVX2 stores (host_d3d_ring_bench, Resource lock merge; packet path 27.11 against 3.48) |
