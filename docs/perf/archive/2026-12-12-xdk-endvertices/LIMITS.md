# EndVertices at its limit

Bench: `xdk_limit_bench` (layer/xdk/tests/xdk_limit_bench.cpp), output in xdk_limit_bench.txt; method in NOTES.md.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| EndVertices | D3D native against the title | 1.752 | 1.004 | call floor 1.004 ns measured; work 2 loads, 1 store, 11 ops = 0.369 ns at 4.97 GHz |
