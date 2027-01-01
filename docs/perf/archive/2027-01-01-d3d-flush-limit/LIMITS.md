# Limits: FlushShaders, when it copies no shader

`host_d3d_flush_shaders_tests <title> bench 50000 8`, two rounds on each of two sets of cores ([times](times/)). The bound
is the words a call must read and store, found with the title's own code and timed as machine code
(`d3d_least_work.h`). Any360's time is the median of the 8 states, in the fastest of the 4 rounds. The bound
is the shortest least work of any state and round, set against the slowest title call of any state and round.

**What the rows show: the bound leaves less than 100x. They do not show the native near its bound: a call takes 5 to 36 times
its least work.**

**The calls that copy a vertex shader into the command buffer (linked, or its patched copy still read by the GPU) have no
row: their bound leaves up to 252x. No limit is proven for them (NOTES.md).**

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| D3D_FlushShaders (burnoutparadise 825C9F28) | both shaders | 82.2 | 2.69 | the words it must read and store, the least of any state; the slowest title call of any state (124.2 ns) is 46.2x that |
| D3D_FlushShaders (burnoutparadise 825C9F28) | no dirty bit | 37.7 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (55.1 ns) is 35.3x that |
| D3D_FlushShaders (burnoutparadise 825C9F28) | shader control | 29.1 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (65.6 ns) is 42.1x that |
| D3D_FlushShaders (burnoutparadise 88698678) | both shaders | 82.8 | 2.69 | the words it must read and store, the least of any state; the slowest title call of any state (123.0 ns) is 45.7x that |
| D3D_FlushShaders (burnoutparadise 88698678) | no dirty bit | 38.1 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (56.2 ns) is 36.0x that |
| D3D_FlushShaders (burnoutparadise 88698678) | shader control | 28.7 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (67.2 ns) is 43.1x that |
| D3D_FlushShaders (crackdown 826C6C48) | both shaders | 93.0 | 2.44 | the words it must read and store, the least of any state; the slowest title call of any state (145.3 ns) is 59.5x that |
| D3D_FlushShaders (crackdown 826C6C48) | no dirty bit | 25.8 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (76.2 ns) is 48.8x that |
| D3D_FlushShaders (crackdown 826C6C48) | shader control | 20.7 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (55.5 ns) is 35.6x that |
| D3D_FlushShaders (forza2 82383A70) | both shaders | 94.6 | 2.54 | the words it must read and store, the least of any state; the slowest title call of any state (138.7 ns) is 54.6x that |
| D3D_FlushShaders (forza2 82383A70) | no dirty bit | 25.6 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (45.7 ns) is 29.3x that |
| D3D_FlushShaders (forza2 82383A70) | shader control | 21.1 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (56.6 ns) is 36.3x that |
| D3D_FlushShaders (gta4 829DAD70) | both shaders | 83.4 | 2.54 | the words it must read and store, the least of any state; the slowest title call of any state (181.2 ns) is 71.3x that |
| D3D_FlushShaders (gta4 829DAD70) | no dirty bit | 37.7 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (83.2 ns) is 53.3x that |
| D3D_FlushShaders (gta4 829DAD70) | shader control | 29.5 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (105.5 ns) is 67.6x that |
| D3D_FlushShaders (simpsons 8245FA00) | both shaders | 77.2 | 2.64 | the words it must read and store, the least of any state; the slowest title call of any state (131.6 ns) is 49.8x that |
| D3D_FlushShaders (simpsons 8245FA00) | no dirty bit | 33.8 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (88.7 ns) is 56.9x that |
| D3D_FlushShaders (simpsons 8245FA00) | shader control | 34.4 | 1.56 | the words it must read and store, the least of any state; the slowest title call of any state (64.8 ns) is 41.5x that |
