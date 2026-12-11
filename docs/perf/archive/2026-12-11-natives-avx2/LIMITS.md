# Bounds of the natives widened to 256 bits (NOTES.md for the method)

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| XAudioMixRamp | 256 samples, 256-bit kernel | 32.5 | 6.5 | stores: 1 KB at one 32-byte store a cycle (32 cycles at 5 GHz); 100x of the 128-bit kernel (0.41 ns) is below it |
