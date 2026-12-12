# A resolve's GPU source drops only the sources in the rows it wrote

0.1.685, the colour clear carried into depth, looked +3.9% slower on NVIDIA in the Crackdown interior replay ([2026-12-12-gfx-colour-clear-into-depth](../2026-12-12-gfx-colour-clear-into-depth/NOTES.md)). The clear passes themselves cost nothing measurable: the time was in texture setup.

- **Where it went:**
  - Texture uploads rose 399 -> 440, all 41 of them one texture: 19AE1000, the half-res depth (k_24_8, 640x242).
  - That texture was read from guest memory, meaning a wait for the depth resolve's write-back plus an upload, instead of from the resolve on the GPU.
  - Its GPU source was dropped every frame (`source-probe.txt`). A 248-row colour resolve to 19A41000, right above it, is kept in an image 720 rows tall from an earlier resolve there. `SetGpuSource` took the image's rows as the memory the resolve wrote and dropped every source starting within them.
  - Before 0.1.685 the half-res depth held the same words every frame, so its hash matched and the uploads stayed rare. Once the clear made it right, it changed every frame.
- **Fix:**
  - `GpuSource::written_rows` carries the rows the resolve wrote: its rectangle's bottom, with any earlier rectangle there still unwritten.
  - `SetGpuSource` drops or overlays only the sources within those rows, in 32-row tiles.
  - Sources set without it keep the image's rows.
  - The leads tried first (clearing inside the open pass, keeping the target memo) were not needed: the clear's own passes were not the cost.
- **Test:** gfx_render_tests "colour source over a depth source": 32 rows written in a 64-row image (kept), at scale 2 (kept), 40 rows written (kept overlaid), rows unknown (dropped), a source 64 rows down (kept). Passes on NVIDIA and Radeon.
- **Same image:** Crackdown interior (70 frames) and Split/Second ss_race (5 frames) at scale 1, 0.1.690 against this change, are pixel-identical on NVIDIA and Radeon (`identity.txt`).
- **A/B:** Crackdown interior at scale 2, uncapped, 6 runs each alternating under the lock; the first run of each is dropped and the median of the other 5 taken (`nvidia-x6.txt`, `radeon-x6.txt`).

| GPU | 0.1.690 | fix | change | draws (median) |
|---|---|---|---|---|
| NVIDIA RTX 5070 Ti | 2226 ms (2221-2283) | 2076 ms (2064-2130) | -6.7% | 981 -> 709 ms |
| Radeon iGPU | 14328 ms (14311-14817) | 14045 ms (14037-14518) | -2.0% | 3115 -> 757 ms |

  - Texture uploads 440 -> 371, fewer than before the clear fix (399).
  - EDRAM alias copies 284 on both sides.
  - Host allocations 1,327,669 -> 1,327,540 (273.3 -> 273.2 MB).
  - Process peak working set 864 -> 871 MB (NVIDIA) and 1792 -> 1829 MB (Radeon); peak private 2436 -> 2439 MB and 2323 -> 2360 MB.
  - Radeon's total falls far less than its draws (-2358 ms against -283 ms). The iGPU is the bound there: the write-back waits that left the draws are mostly waited for later, not saved.
