# Index conversion (gfx-index-timing)

`ConvertGuestIndices` (layer/gfx/src/vulkan/guest_indices.cpp): DMA indices byte-swapped with SSSE3 `pshufb`, the
primitive reset index folded in with a compare and an OR, 64 bytes a loop then 16-byte groups. Timed in recording
(`ns_draw_indices`) only while diagnosing; guest memory uploads timed as pages and staging.

- `gfx_index_tests-16byte.txt`, `gfx_index_tests-unrolled.txt`: ctest correctness against the scalar model and the
  micro-bench on a 4 MB buffer (lane A). Unrolled: every mode at 0.51-1.00x memcpy's time; 16-bit swap 1.1x the
  16-byte version (1.4x in cache), swap with reset and 32-bit halves 13-16.5x the scalar code.
- `bench-*.bench.txt`: bench v2, 3000 frames a scene, lane A. Indices 0.048-0.054 ms a frame (148-179 KB, ~2482
  draws, about 20 ns a draw, mostly the per-draw call and timer). Uploads: pages 0.007-0.024 ms; staging 0 bytes
  except exports-stream (91997 bytes, 0.008 ms).
- `suite-both-gpus.txt`: test.ps1 on NVIDIA and Radeon, 0 failing checks, 0 validation messages.
- In game: TDU batch 1 (merge dc0779c7 with this branch, 0x5000 + Radeon, ABBAAB, Lane AB) equal or better than
  a7aa8445: FPS 26.8 -> 27.2, 10% low 20.0 -> 20.4, 1% low 16.5 -> 16.2 (noise), 2975 -> 2913 MB.
- Simpsons (batch dc0779c7, 0.1.701, Radeon 0x5000, 1440p uncapped, 240 s, one launch a side) against a7aa8445: PASS, 10% low 19.2 vs 19.6, 1% low 13.8 vs 14.4 (z 1.15, one launch's noise), FPS 19.6 vs 19.7, CPU 28% vs 29%, 0 errors, images match (at most 0.68% of pixels off by more than 16).

Limit: the conversion runs at memcpy's speed on the same bytes (memory bound), so 100x is out of reach; what remains
a draw is the call and its bookkeeping.
