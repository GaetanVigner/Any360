| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| Chain segment | D3D native against the title | 3.75 | 2.99 | call floor 1.37 ns + 28 output bytes in 32-byte AVX2 stores (host_d3d_ring_bench, median of 3) |
| Fence (PM4) | D3D native against the title | 6.30 | 2.18 | call floor 1.00 ns + 28 output bytes in 32-byte AVX2 stores |
| Fence (records) | D3D native against the title | 6.87 | 2.44 | call floor 1.02 ns + 36 output bytes in 32-byte AVX2 stores |
| Segment end (PM4) | D3D native against the title | 10.04 | 3.30 | call floor 1.09 ns + 52 output bytes in 32-byte AVX2 stores |
| Segment end (records) | D3D native against the title | 10.04 | 3.30 | segment end is written as PM4 in both modes: same code path and bound as Segment end (PM4) |
| Swap packet (PM4) | D3D native against the title | 26.60 | 5.48 | call floor 1.62 ns + 156 output bytes in 32-byte AVX2 stores |
| Swap packet (records) | D3D native against the title | 30.92 | 5.86 | call floor 1.68 ns + 168 output bytes in 32-byte AVX2 stores |
| RingAlloc | D3D native against the title | 2.55 | 1.95 | call floor only: no output bytes, cursor/limit update in registers and device words |
