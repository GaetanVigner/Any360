# Bounds of the natives widened to 256 bits (NOTES.md for the method)

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| XAudioMixRamp | 256 samples, 256-bit kernel | 33.0 | 6.5 | stores: 1 KB at one 32-byte store a cycle (32 cycles at 5 GHz); 100x of the 128-bit kernel (0.44 ns) is below it |
| WriteBackTiled | 1280x720 unorm24 depth, warm, AVX2 | 261000 | 116000 | bytes: a memcpy of its 3600 KB on the same core (writeback/micro); was 334000 on SSSE3; 100x (3340) is under the byte bound |
