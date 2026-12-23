# Limits: one-sample depth resolve of a 2x surface

Bound = the bytes the dispatch must read and write / the copy rate measured in the same runs (a transfer copy of
1280x720 words out of an image, `CopyColourWords`' "colour out" step: 7.37 MB read and written in 0.238 ms on the
Radeon iGPU = 31.0 GB/s; NVIDIA RTX 5070 Ti: its 896 GB/s peak). Mirror's Edge `elev_s1_multi.cap`, ms a resolve
from `gfx_replay --resolve-times`, 10 passes (NOTES.md).

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| ResolveDepthOnGpu dispatch | Radeon, scale 1, 1280x512 from the layer, fused (9.17 MB) | 340000 | 296000 | 14 B a pixel at 31.0 GB/s; 1.15x |
| ResolveDepthOnGpu dispatch | Radeon, scale 1, 1280x208 from the layer, fused (3.73 MB) | 129000 | 120000 | 14 B a pixel at 31.0 GB/s; 1.07x |
| ResolveDepthOnGpu dispatch | Radeon, scale 2, 1280x512 (2560x1024 host, 22.3 MB) | 969000 | 719000 | 8 B a host pixel + 2 B stencil a guest pixel at 31.0 GB/s; 1.35x |
| ResolveDepthOnGpu dispatch | NVIDIA, scale 1, 1280x512 (9.17 MB) | 15000 | 10200 | 14 B a pixel at 896 GB/s; 1.47x (12 us in the A runs: 1.18x) |
