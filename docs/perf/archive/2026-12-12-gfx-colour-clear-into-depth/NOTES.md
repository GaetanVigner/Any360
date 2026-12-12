# A colour clear sets the depth under it (Any360 0.1.684 -> 0.1.685)

A resolve that clears colour also clears every depth surface sharing its EDRAM tiles, whatever its pitch, as on hardware. Crackdown's interior half-res downsample (GEQUAL depth pass) was rejected over depth left from earlier passes, so the smoke smeared above the beacon.

- **Replay:** Crackdown interior capture (`interior.a360cap`), scale 2, uncapped. Each `gfx_replay` was built from a clean dir at 1abc33a1 (before) or d7e949c7 (after), with the same print of host allocations and process memory on both. Before and after alternate, 3 runs each, under the machine lock. `replay.txt` holds each run's lines. The first run of each set includes cold start.

| GPU | | ms (runs) | EDRAM alias copies | host allocations | peak WS / private |
|---|---|---|---|---|---|
| NVIDIA RTX 5070 Ti | before | 9728 / 2204 / 2181 | 423 | 1,316,395 (269.8 MB) | 862 / 2430 MB |
| | after | 2245 / 2297 / 2219 | 284 (1469 colour clears into depth, 3429 rectangles) | 1,327,663 (273.3 MB) | 862 / 2431 MB |
| Radeon iGPU | before | 20878 / 14288 / 14275 | 423 | 1,317,424 (269.8 MB) | 1822 / 2352 MB |
| | after | 18362 / 14204 / 14333 | 284 | 1,328,716 (273.3 MB) | 1822 / 2354 MB |

- **Time:** not counting the first runs, NVIDIA is ~2190 -> ~2230 ms (+2%) and Radeon is at par. Alias copies fall by 139, because the clear takes the place of copying aliased rows. The fix adds ~11k allocations (+3.5 MB requested) over the run, and process memory is unchanged.
- **NVIDIA, 6 runs each:** before and after alternate under the lock; the first run of each is dropped and the median of the other 5 taken (`nvidia-x6.txt`).
  - Total: 2310 ms (2193-2436) -> 2399 ms (2273-2424), +3.9%. The two spreads overlap.
  - Renderer medians: draws 978 -> 1047 ms, submit 323 -> 316, resolves 285 -> 276.
  - **Follow-up to optimize:** the extra time is not in the clear passes themselves, which run inside the resolve block. It is in the draws that follow. ClearColourOverDepth ends the current render pass and drops the target memo, so the next draw begins rendering again. The depth rows it marks written are also new versions that idle aliases may later copy. Leads: clear inside the open pass when the depth surface is already bound, keep the memo when the targets are unchanged, and skip marking rows whose depth already holds the clear value.
- **Smear check:** scale 1, the four downsample resolves 2783/2784 (640x242) and 2791/2792 (640x120). The last swap is compared in `NVIDIA-before-vs-after.png` and `Radeon-before-vs-after.png`.
  - Before: fill 46% / 0% / 93% / 25% (Radeon 23%), FAIL on both GPUs.
  - After: 100% on all four, PASS on both GPUs. The streak above the beacon is gone.
- **Test:** the gfx_render_tests "colour clear over D24FS8 of pitch 80", "... D24S8 of pitch 240" and "narrow colour clear" cases.
