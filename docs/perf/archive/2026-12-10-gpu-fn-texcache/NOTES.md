# Texture data path: 100x or the limit (docs/perf/gpu-functions.md, data path rows 2, 5, 6, 7)

Branch gpu-fn-texcache: first pass on main 12b5d6b, second pass (11ab998) rebased on main 0869e5e. What changed in `layer/gfx/src/vulkan/textures.cpp`:

- **Untiling (row 2).** Untiling goes by the tile pattern: the in-tile offsets of a 32x32 tile do not depend on the
  pitch. Every offset splits exactly, T(32m + x, y) = T(32m, y) - T(0, y & 31) + T(x, y & 31), so a row is untiled a
  whole tile at a time. The endian swap is an SSSE3 pshufb on the 16- or 8-byte groups.
  - 565, 655 and 1555 convert in SSE2, and so does unorm24 depth.
- **Hash (row 5).** The content hash is a 64-byte-a-step accumulate over 8 u64 lanes, in the XXH3 style, with an
  AVX2 and an SSE2 form. Both give the same value, and cpuid/xgetbv picks one at run time.
- **Staging (row 7).** A level with no conversion untiles straight into the staging memory and writes each byte
  once. That memory is write-combined, so the code never reads it back, and the copy from a cached buffer is gone.
  - Tiled 3D levels and endian modes above 3 keep the cached load and the copy. They would store one block at a
    time into write-combined memory, which costs more than the copy it saves.
- **Lookup (row 6).** `View` keeps only the per-draw hit path, and the miss path is the separate `ViewMiss`.
  - An open-addressed fetch-key table was 1.4x faster on its own (2.4 vs 3.3 ns). Inside View it was slower (14 vs
    10 ns), so it was dropped and the hit path stays on `std::unordered_map`.

Correctness: `gfx_texture_load_tests` is a ctest and part of `layer/sys/test.ps1`.

- It compares 46,500 levels (2.0 GB) against `texture_load_oracle.h`, a frozen copy of the old LoadLevel. The
  levels cover every format, endian mode, tiled and linear, 1D/2D/3D/cube, 6000 random shapes and 1500 cases
  that run past the end of the mirror. Every level is byte for byte the same.
- It checks the offset split above on 3,686,400 offsets.
- For the hash: SSE2 equals AVX2 on every size from 0 to 1199 and at 65536, 35,120 single-bit flips change it, and
  4,200 zero-filled lengths all hash apart.
- Bench checks on the first pass: `stream --check` has 0 wrong, and `gpu --check` has 0 wrong texture-probe and render-target-probe
  cells with a picture difference of 0.
- Bench checks on the final code: the suite (`layer/sys/test.ps1`) runs every scene with `--frames 240 --check
  bench/expected/<scene>.txt` on NVIDIA and Radeon: exit 0 on the branch rebased on a7aa8445: 13 bench scenes with 0 failing checks, gfx_texture_load_tests 46,500
  levels the same as the oracle, 40 validation-layer runs (20 on the Radeon) with 0 messages.

## Micro-benches (lane A host, i9 cores 8-11, source just written by another thread; best of the runs, us)

`gfx_texture_load_tests --bench`. Full output: `microbench-before.txt` (main), `microbench-after.txt`.

| level | LoadLevel before -> after | gather floor | hash before -> after | read floor | upload into WC staging: load + copy -> direct | WC memcpy floor |
|---|---|---|---|---|---|---|
| city k_8_8_8_8 256² tiled | 45.1 -> 17.9 (2.5x) | 7.2 | 11.6 -> 4.9 (2.4x) | 2.8 | 23.2 -> 16.1 | 7.9 |
| city DXT1 256² tiled | 5.8 -> 2.1 (2.8x) | 1.1 | 1.8 -> 0.8 | 0.5 | 2.3 -> 1.6 | 0.7 |
| city DXT5 256² tiled | 14.2 -> 3.2 (4.4x) | 2.3 | 2.8 -> 1.1 | 0.8 | 4.9 -> 3.1 | 1.7 |
| k_8_8_8_8 1024² tiled | 743 -> 233 (3.2x) | 169 | 172 -> 52 (3.3x) | 38 | 363 -> 245 | 132 |
| k_8_8_8_8 512² linear | 82.8 -> 42.5 (1.9x) | memcpy 16.8 | 44.9 -> 17.6 | 9.7 | 75.9 -> 43.3 | - |
| k_8 256² tiled | 21.8 -> 11.6 (1.9x) | - | 2.9 -> 1.2 | 0.8 | 13.0 -> 11.2 | 1.8 |
| k_5_6_5 256² tiled (converted) | 58.4 -> 19.5 (3.0x) | - | 5.8 -> 2.0 | 1.4 | copy kept | - |
| k_16_16_16_16_FLOAT 256² tiled | 89.9 -> 21.6 (4.2x) | 15.9 | 22.2 -> 7.8 (2.8x) | 3.4 | 37.7 -> 23.2 | 16.2 |
| DXN 512² tiled | 46.7 -> 12.5 (3.7x) | 9.5 | 11.6 -> 4.0 (2.9x) | 2.7 | 20.8 -> 11.6 | 7.9 |

No allocations in any of them (0.00 a call).

`gfx_texture_view_bench` (`viewbench.txt`, 3 runs of each build, alternating):

- **Hit path:** View on a watched texture 13.2-14.6 -> 11.4-13.5 ns a call. Unwatched textures, hashed once a frame:
  16 textures 20.2-21.5 -> 14.8-16.6 ns; 64 textures 45-48 -> 29-31 ns. TextureFetch::Parse is 5.3-6.3 ns in both.
- **256² k_8_8_8_8 rewritten every frame:**
  - hash 16.7-16.8 -> 6.1-6.2 us
  - load 87.8-90.6 -> 20.8-21.3 us (base 971 in one run)
  - staging copy 8.4-8.6 -> 0.1 us

## Limit proofs

100x is out of reach on rows 2, 5 and 6. Each bound below is the larger of bytes over bandwidth, ALU work and the
call floor.

- **Row 2, untile + swap.** The level has to be read and written in the untiled order: one load and one store per
  16- or 8-byte group at addresses computed once per tile.
  - The floor is a gather with the addresses already known: 7.2 us for city's 256 KB level, 169 us at 1024².
  - The new untile runs at 1.3-2.5x that floor; the old one ran at 4.4-6.3x.
  - A plain memcpy of the same bytes, with no reordering, takes 4.9 us, so even zero work on the order caps the gain
    at 45.1 / 4.9 = 9x. 100x would mean 0.45 us for 256 KB, which is 580 GB/s, above this host's memory and L2
    bandwidth (the measured read floor is 83-95 GB/s).
- **Row 5, hash.** The hash must read every byte once.
  - The AVX2 read floor is 2.8 us for 256 KB (83 GB/s from L2, the source just written by another core).
  - The hash takes 4.9 us (1.4-2.3x the floor across the cases); the old one took 11.6 us.
  - 100x would mean 0.12 us for 256 KB (2.2 TB/s).
- **Row 6, the per-draw lookup.**
  - Profile: View is 11-13 ns a call, Parse about 5.5 ns.
  - The 24-byte fetch key is hashed and compared, and a slot is loaded: at least two dependent cache-line loads,
    about 1 ns each from L1 and 4-5 ns from L2.
  - 100x would mean 0.12 ns, less than one cycle. The rest of the call goes on the watch check, which reads a
    page-generation word, and on the view key.
- **Row 7, staging.** On the CPU side the copy is gone for every format with no conversion, which is all of the
  bench's: the counter went from 8-17 us a frame to 0.000 ms, well past 100x.
  - The acquire is a lock and a scan of the free list, 0.1 us.
  - Converted formats (565 / 655 / 1555 / 10:11:11 / 24-bit depth) still go through cached memory and the copy.
  - The GPU's copy into the image is unchanged, and its floor is the PCIe or iGPU bandwidth. It was not part of
    this change.

## Second pass (11ab998): untile at the gather floor; hash at its ALU bound; key hash tried and dropped

These are the rows whose cost was more than 2x the bound after the first pass.

- **Untile (row 2).** For 1-byte and 2-byte blocks, the macro tile index's low bits land in the bank bits below 4
  bytes a block, so the untile used to call `TiledOffset2D` for every 32 blocks. The tile bases repeat with a period:
  T(32 (m + P), y) = T(32 m, y) + P << (bpb_log2 + 10), with P = 4 tiles for 1-byte blocks, 2 for 2-byte and 1
  above. A script checked this on every pitch and every row tried. Now only the row's first P tiles call
  `TiledOffset2D`. The tile row's group count is a template constant, so the loop unrolls.
  - Results (`microbench-after-v3.txt`, two runs, source written by another thread, best us):

| level | first pass | second pass | gather floor (same run) |
|---|---|---|---|
| city k_8_8_8_8 256² | 17.9 | 9.1 / 7.8 | 7.1 / 6.4 |
| city DXT1 256² | 2.1 | 1.1 / 1.0 | 0.8 |
| city DXT5 256² | 3.2 | 1.8 / 1.7 | 1.8 / 1.5 |
| k_8_8_8_8 1024² | 233 | 158 / 126 | 147 / 145 |
| k_8 256² | 11.6 | 6.9 / 5.4 | - (memcpy 0.8) |
| k_5_6_5 256² (with its conversion) | 19.5 | 11.6 / 10.4 | - |
| k_16_16_16_16_FLOAT 256² | 21.6 | 15.9 / 13.3 | 15.8 / 14.9 |
| DXN 512² | 12.5 | 6.5 / 5.7 | 7.8 / 6.8 |

  - Against main the untile is now 2.8-8.2x faster (city 45.1 -> 7.8-9.1 us), at 0.8-1.3x the gather floor on
    every case that has one.
  - The 512² linear case, whose code did not change, ran 42.5 -> 30 us between the two sessions. Read the gap
    between sessions as about 1.4x noise, and the floor ratios from the same run as the measure.
- **Hash (row 5).** It runs at its ALU bound, not its read floor.
  - Each 64 B step is 2 loads, 2 xor, 2 shifts, 2 multiplies, 2 shuffles and 4 adds: 14 uops, about 3.5 cycles at
    4 a cycle, so about 18 B a cycle.
  - It measures 77 GB/s hot (256 KB in 3.4 us), about 15 B a cycle at about 5.2 GHz: within 1.2x of that bound.
  - Getting to the 2-load-a-cycle read floor would mean dropping work from each step, which costs hash quality.
- **Lookup (row 6).** I tried a key hash of four independent 64-bit multiplies plus a final mix in place of FNV's
  eight dependent multiplies. View went from 9.5 to 13.8 ns on all 4 alternating runs (`viewbench-keyhash-tried.txt`),
  so it was reverted.
  - The rest of View is the generation and patch checks: two acquire loads and a compare, then the
    `unordered_map` probe.
  - Parse stays at 4.2 ns.

## Full bench

`ab.ps1` runs all 15 scenes, base (main 0869e5e) against new (11ab998, the branch rebased on it); the branch was then rebased on main a7aa8445 with the texture code unchanged, alternating, at
`--scale 2` uncapped, 3000 frames a run (exports-stream 600 after 4 warmup frames). `summary.py` takes the median of the runs.

- Both lanes run in one `-Lane AB` lock with no `-Cores`: nothing else runs on either GPU, and builds wait.
- Lane A: NVIDIA RTX 5070 Ti, `--cpu-affinity 0x0F00`, 5 runs each. Data in `A/`.
- Lane B: Radeon iGPU, `--cpu-affinity 0x5000`, 5 runs each. Data in `B/`.
- The checks `ab.ps1` ran first were given no expected file and did not run (`A/check-*.log`); the suite runs them
  instead (see the checks above).

### Lane A

Lane A (NVIDIA, cores 8-11), medians of the runs, base -> new
| scene | runs | FPS | median ms | 10% low | 1% low | CPU % | GPU % | MB | textures ms (hash / load / staging) | uploads |
|---|---|---|---|---|---|---|---|---|---|---|
| city | 5/5 | 636.4 -> 666.8 | 1.55 -> 1.48 | 590.9 -> 626.6 | 526.9 -> 553.3 | 330.8 -> 330.7 | 14.7 -> 15.3 | 1065.4 -> 1067.1 | 0.162 (0.035 / 0.078 / 0.008) -> 0.067 (0.013 / 0.013 / 0.000) | 1.02 -> 1.02 |
| exports-stream | 5/5 | 239.9 -> 248.8 | 4.13 -> 4.00 | 227.9 -> 239.2 | 206.4 -> 205.6 | 215.9 -> 225.6 | 37.6 -> 39.0 | 1093.5 -> 1091.9 | 0.277 (0.036 / 0.178 / 0.016) -> 0.090 (0.013 / 0.028 / 0.000) | 1.99 -> 2.00 |
| exports | 5/5 | 167.0 -> 170.9 | 5.97 -> 5.82 | 159.5 -> 163.6 | 151.6 -> 156.5 | 210.7 -> 210.3 | 40.1 -> 41.2 | 1131.7 -> 1128.0 | 0.291 (0.038 / 0.182 / 0.016) -> 0.094 (0.014 / 0.029 / 0.000) | 1.98 -> 2.01 |
| gpu | 5/5 | 432.8 -> 449.5 | 2.31 -> 2.22 | 415.6 -> 433.9 | 400.7 -> 415.0 | 371.4 -> 376.0 | 20.0 -> 20.6 | 1154.0 -> 1155.9 | 0.163 (0.032 / 0.073 / 0.009) -> 0.075 (0.012 / 0.014 / 0.000) | 1.12 -> 1.12 |
| hdr16 | 5/5 | 615.7 -> 650.2 | 1.61 -> 1.53 | 573.7 -> 617.2 | 524.0 -> 585.8 | 321.9 -> 333.6 | 32.0 -> 33.7 | 1304.5 -> 1306.3 | 0.157 (0.033 / 0.063 / 0.008) -> 0.074 (0.012 / 0.011 / 0.000) | 1.02 -> 1.02 |
| hdr | 5/5 | 619.5 -> 588.8 | 1.60 -> 1.66 | 574.6 -> 544.3 | 541.4 -> 520.2 | 326.0 -> 318.8 | 35.5 -> 33.9 | 1366.4 -> 1368.2 | 0.153 (0.032 / 0.061 / 0.008) -> 0.074 (0.012 / 0.011 / 0.000) | 1.02 -> 1.02 |
| jobs | 5/5 | 616.1 -> 591.9 | 1.61 -> 1.66 | 577.6 -> 544.6 | 547.1 -> 519.4 | 305.5 -> 307.1 | 12.5 -> 12.1 | 1067.9 -> 1068.9 | 0.155 (0.033 / 0.073 / 0.008) -> 0.064 (0.012 / 0.012 / 0.000) | 1.02 -> 1.02 |
| kernel | 5/5 | 643.3 -> 679.1 | 1.55 -> 1.46 | 603.8 -> 640.7 | 573.4 -> 612.8 | 326.1 -> 337.5 | 14.8 -> 15.6 | 1065.9 -> 1066.5 | 0.159 (0.035 / 0.078 / 0.008) -> 0.067 (0.013 / 0.013 / 0.000) | 1.02 -> 1.02 |
| memexport | 5/5 | 635.8 -> 640.1 | 1.56 -> 1.55 | 593.6 -> 605.3 | 564.9 -> 547.7 | 326.9 -> 330.4 | 15.8 -> 15.9 | 1076.9 -> 1079.0 | 0.148 (0.033 / 0.069 / 0.008) -> 0.059 (0.012 / 0.012 / 0.000) | 1.02 -> 1.02 |
| msaa2 | 5/5 | 379.1 -> 391.1 | 2.63 -> 2.55 | 349.7 -> 362.8 | 329.9 -> 341.4 | 273.0 -> 271.4 | 28.7 -> 29.6 | 1313.0 -> 1311.5 | 0.946 (0.065 / 0.141 / 0.016) -> 0.776 (0.024 / 0.025 / 0.000) | 2.02 -> 2.02 |
| msaa4 | 5/5 | 430.0 -> 448.2 | 2.31 -> 2.22 | 407.4 -> 428.3 | 382.4 -> 407.8 | 306.0 -> 306.3 | 37.0 -> 38.5 | 1103.7 -> 1102.3 | 0.754 (0.065 / 0.145 / 0.017) -> 0.601 (0.024 / 0.025 / 0.000) | 2.02 -> 2.02 |
| records | 5/5 | 654.9 -> 677.1 | 1.52 -> 1.47 | 616.3 -> 628.1 | 579.9 -> 587.4 | 326.7 -> 333.1 | 15.0 -> 15.6 | 1066.0 -> 1067.7 | 0.165 (0.036 / 0.082 / 0.008) -> 0.068 (0.014 / 0.014 / 0.000) | 1.02 -> 1.02 |
| stream | 5/5 | 600.7 -> 653.8 | 1.62 -> 1.52 | 537.8 -> 624.3 | 512.7 -> 591.4 | 327.5 -> 326.1 | 14.4 -> 15.7 | 1066.6 -> 1066.3 | 0.205 (0.038 / 0.101 / 0.010) -> 0.087 (0.014 / 0.016 / 0.000) | 2.00 -> 2.00 |
| xdk | 5/5 | 642.3 -> 673.1 | 1.55 -> 1.48 | 607.5 -> 639.7 | 576.3 -> 609.6 | 333.1 -> 341.5 | 14.8 -> 15.4 | 1066.2 -> 1067.0 | 0.159 (0.035 / 0.077 / 0.008) -> 0.067 (0.012 / 0.013 / 0.000) | 1.02 -> 1.02 |
| xma | 5/5 | 647.2 -> 615.5 | 1.54 -> 1.60 | 604.4 -> 580.0 | 574.4 -> 541.3 | 324.6 -> 325.5 | 14.8 -> 14.2 | 1070.2 -> 1071.2 | 0.160 (0.035 / 0.078 / 0.008) -> 0.069 (0.013 / 0.013 / 0.000) | 1.02 -> 1.02 |
lows more than 3% lower: hdr p10_fps 574.6 -> 544.3 (-5.3%); hdr p1_fps 541.4 -> 520.2 (-3.9%); jobs p10_fps 577.6 -> 544.6 (-5.7%); jobs p1_fps 547.1 -> 519.4 (-5.1%); memexport p1_fps 564.9 -> 547.7 (-3.0%); xma p10_fps 604.4 -> 580.0 (-4.0%); xma p1_fps 574.4 -> 541.3 (-5.8%)

FPS is up 2-9% in 11 of the 15 scenes, and texture time a frame drops from 0.15-0.29 ms to 0.06-0.09 ms everywhere.
Three scenes came out lower: hdr, jobs and xma (FPS and both lows down 4-6%), and memexport's 1% low is down 3%.
They were rerun alone, 10 alternating runs a variant at 3000 frames under `-Lane AB` with no `-Cores`
(`rerun10-A/`, `summary-rerun10.txt`), and all three came out higher on every measure, checks 0 wrong:

| scene | FPS | 10% low | 1% low |
|---|---|---|---|
| hdr | 602.2 -> 623.8 | 562.7 -> 587.6 | 485.9 -> 496.0 |
| jobs | 575.7 -> 633.6 | 539.3 -> 597.6 | 487.8 -> 520.7 |
| xma | 641.7 -> 667.9 | 595.9 -> 628.1 | 519.0 -> 557.0 |

The first run's dips were run-to-run noise:

- The runs swing widely on both builds. hdr base 558-624 FPS and new 540-652; jobs base 601-624 and new 574-641;
  xma base 594-658 and new 606-683. Each new range overlaps the base range.
- The texture time saved is the same 0.08-0.09 ms a frame in these scenes as in the scenes that gained.
- In the isolation runs below (xma among them), new was at or above both base runs.


### Lane B

Lane B (Radeon, cores 14-15), medians of the runs, base -> new
| scene | runs | FPS | median ms | 10% low | 1% low | CPU % | GPU % | MB | textures ms (hash / load / staging) | uploads |
|---|---|---|---|---|---|---|---|---|---|---|
| city | 5/5 | 172.6 -> 172.5 | 5.75 -> 5.76 | 155.4 -> 155.1 | 138.1 -> 138.2 | 130.1 -> 129.1 | 100.0 -> 100.0 | 1006.9 -> 1008.7 | 0.099 (0.017 / 0.050 / 0.008) -> 0.038 (0.006 / 0.009 / 0.000) | 1.02 -> 1.02 |
| exports-stream | 5/5 | 110.8 -> 112.1 | 8.99 -> 8.95 | 107.9 -> 107.7 | 98.9 -> 101.1 | 130.4 -> 129.0 | 80.8 -> 81.3 | 1048.9 -> 1048.7 | 0.125 (0.031 / 0.053 / 0.008) -> 0.050 (0.010 / 0.010 / 0.000) | 1.03 -> 1.03 |
| exports | 5/5 | 91.2 -> 93.5 | 10.94 -> 10.72 | 82.8 -> 86.0 | 75.7 -> 78.7 | 129.5 -> 128.8 | 76.5 -> 77.2 | 1245.5 -> 1244.0 | 0.129 (0.031 / 0.054 / 0.008) -> 0.054 (0.009 / 0.009 / 0.000) | 1.03 -> 1.03 |
| gpu | 5/5 | 184.7 -> 184.5 | 5.37 -> 5.39 | 170.1 -> 167.8 | 151.4 -> 150.2 | 194.5 -> 194.1 | 99.8 -> 99.8 | 1098.4 -> 1098.8 | 0.129 (0.014 / 0.051 / 0.008) -> 0.066 (0.005 / 0.010 / 0.000) | 1.13 -> 1.12 |
| hdr16 | 5/5 | 67.0 -> 67.1 | 14.92 -> 14.90 | 65.1 -> 65.2 | 63.0 -> 63.1 | 113.6 -> 112.6 | 100.0 -> 100.0 | 1258.3 -> 1258.8 | 0.112 (0.015 / 0.050 / 0.009) -> 0.054 (0.007 / 0.009 / 0.000) | 1.02 -> 1.02 |
| hdr | 5/5 | 58.8 -> 58.8 | 16.97 -> 16.99 | 56.6 -> 56.6 | 54.0 -> 54.0 | 111.2 -> 111.1 | 100.0 -> 100.0 | 1322.2 -> 1323.1 | 0.112 (0.014 / 0.050 / 0.008) -> 0.056 (0.007 / 0.010 / 0.000) | 1.02 -> 1.02 |
| jobs | 5/5 | 172.4 -> 172.4 | 5.76 -> 5.76 | 155.0 -> 155.0 | 137.7 -> 137.6 | 129.5 -> 129.8 | 96.3 -> 96.4 | 1011.1 -> 1010.8 | 0.102 (0.018 / 0.050 / 0.008) -> 0.040 (0.005 / 0.010 / 0.000) | 1.02 -> 1.02 |
| kernel | 5/5 | 172.5 -> 172.4 | 5.75 -> 5.77 | 154.6 -> 155.0 | 136.9 -> 137.6 | 129.7 -> 129.3 | 100.0 -> 100.0 | 1007.5 -> 1008.8 | 0.099 (0.017 / 0.049 / 0.008) -> 0.041 (0.007 / 0.009 / 0.000) | 1.02 -> 1.02 |
| memexport | 5/5 | 171.3 -> 171.5 | 5.80 -> 5.80 | 153.5 -> 154.2 | 135.7 -> 136.5 | 143.2 -> 139.8 | 99.7 -> 99.7 | 1012.5 -> 1013.1 | 0.122 (0.031 / 0.053 / 0.008) -> 0.046 (0.009 / 0.010 / 0.000) | 1.04 -> 1.03 |
| msaa2 | 5/5 | 61.8 -> 61.5 | 16.17 -> 16.26 | 56.9 -> 56.8 | 52.2 -> 51.9 | 115.8 -> 115.8 | 96.4 -> 96.6 | 1245.8 -> 1246.1 | 15.040 (0.051 / 0.100 / 0.016) -> 15.002 (0.018 / 0.018 / 0.000) | 2.02 -> 2.02 |
| msaa4 | 5/5 | 35.3 -> 35.4 | 28.13 -> 28.15 | 32.4 -> 32.4 | 29.3 -> 29.4 | 110.0 -> 109.9 | 96.3 -> 96.2 | 1034.0 -> 1033.8 | 27.250 (0.048 / 0.101 / 0.016) -> 27.108 (0.017 / 0.019 / 0.000) | 2.02 -> 2.02 |
| records | 5/5 | 172.4 -> 172.4 | 5.76 -> 5.76 | 155.0 -> 155.2 | 137.4 -> 137.8 | 128.4 -> 128.8 | 100.0 -> 100.0 | 1006.7 -> 1009.1 | 0.116 (0.029 / 0.053 / 0.008) -> 0.048 (0.010 / 0.010 / 0.000) | 1.02 -> 1.02 |
| stream | 5/5 | 172.2 -> 172.1 | 5.77 -> 5.77 | 154.8 -> 154.9 | 137.0 -> 137.6 | 132.1 -> 132.3 | 100.0 -> 100.0 | 1014.0 -> 1013.4 | 0.128 (0.018 / 0.063 / 0.010) -> 0.056 (0.007 / 0.011 / 0.000) | 2.00 -> 2.00 |
| xdk | 5/5 | 172.6 -> 172.4 | 5.76 -> 5.76 | 155.1 -> 155.0 | 138.4 -> 137.4 | 130.5 -> 128.9 | 100.0 -> 100.0 | 1006.7 -> 1007.1 | 0.099 (0.017 / 0.049 / 0.008) -> 0.041 (0.007 / 0.009 / 0.000) | 1.02 -> 1.02 |
| xma | 5/5 | 172.4 -> 172.5 | 5.76 -> 5.76 | 155.1 -> 155.2 | 137.0 -> 137.9 | 132.0 -> 128.5 | 100.0 -> 100.0 | 1014.4 -> 1013.8 | 0.098 (0.017 / 0.049 / 0.008) -> 0.039 (0.007 / 0.009 / 0.000) | 1.02 -> 1.02 |
lows more than 3% lower: none

No low is more than 3% lower. Lane B is GPU-bound at 100% in most scenes, so FPS stays flat while texture time a
frame drops from 0.10-0.13 ms to 0.04-0.07 ms (msaa2/msaa4 carry their MSAA resolve copies in the same counter).


### The lows: 600 frames was too few

The first A/B used 600 frames a run (lane A cores 0-7, lane B cores 12/14). Its tables are in `A-0xFF-600f/` and
`B-0x5000-600f/`. Several 1% lows came out lower:

- lane A: gpu 292 -> 180, hdr16, memexport, xma and stream
- lane B: hdr, memexport and stream

A 1% low over 600 frames is the mean of 6 frames, and runs of the same binary ranged 52-170 FPS on lane B.

`iso.ps1` reran the suspect scenes for 6 rotated runs of 3000 frames with four variants: base, base again (an A/A
control), new, and new with the direct-to-staging upload off. Data in `iso-A/` and `iso-B/`; `iso_sum.py` makes the
tables.

- **Lane A:** new is at or above both base runs on FPS, 10% low and 1% low in every scene (gpu, hdr16, memexport,
  xma, stream). The two base runs differ by up to 7% on the 1% low.
- **Lane B:** all four variants are within 1% of each other on hdr, memexport and stream. Lane B is GPU-bound there.
- **Turning the direct upload off** changes nothing beyond the A/A band.

The drops were noise. The final tables above use 3000 frames.

Lane A (`iso_sum.py iso-A`):

```
gpu
  base      n=6 fps   391.4  p10   373.3  p1   354.8  p1 runs [307, 327, 354, 355, 362, 358]  tex 0.159
  base2     n=6 fps   390.7  p10   373.4  p1   339.7  p1 runs [291, 329, 350, 362, 302, 359]  tex 0.162
  new       n=6 fps   399.0  p10   379.5  p1   355.5  p1 runs [303, 340, 369, 378, 342, 376]  tex 0.079
  nodirect  n=6 fps   400.6  p10   383.3  p1   359.9  p1 runs [297, 318, 351, 377, 369, 375]  tex 0.092
hdr16
  base      n=6 fps   540.6  p10   503.3  p1   469.8  p1 runs [402, 417, 473, 467, 473, 476]  tex 0.171
  base2     n=6 fps   539.1  p10   503.2  p1   456.6  p1 runs [418, 365, 456, 475, 457, 479]  tex 0.170
  new       n=6 fps   562.6  p10   525.1  p1   492.0  p1 runs [405, 462, 495, 499, 490, 505]  tex 0.078
  nodirect  n=6 fps   558.8  p10   519.9  p1   486.0  p1 runs [362, 429, 494, 495, 482, 490]  tex 0.091
memexport
  base      n=6 fps   570.3  p10   533.6  p1   505.2  p1 runs [415, 438, 501, 509, 511, 514]  tex 0.146
  base2     n=6 fps   571.7  p10   533.4  p1   501.5  p1 runs [423, 460, 493, 511, 511, 510]  tex 0.147
  new       n=6 fps   590.3  p10   559.0  p1   525.7  p1 runs [389, 471, 525, 531, 527, 532]  tex 0.065
  nodirect  n=6 fps   571.9  p10   533.1  p1   509.5  p1 runs [428, 477, 516, 533, 507, 512]  tex 0.079
stream
  base      n=6 fps   553.1  p10   518.0  p1   480.2  p1 runs [338, 422, 478, 482, 486, 500]  tex 0.207
  base2     n=6 fps   547.3  p10   513.0  p1   449.3  p1 runs [342, 394, 482, 416, 494, 486]  tex 0.207
  new       n=6 fps   577.4  p10   543.7  p1   502.5  p1 runs [377, 500, 505, 442, 521, 519]  tex 0.086
  nodirect  n=6 fps   576.0  p10   542.9  p1   478.9  p1 runs [352, 457, 501, 445, 517, 509]  tex 0.101
xma
  base      n=6 fps   565.7  p10   529.0  p1   503.3  p1 runs [357, 435, 507, 505, 513, 501]  tex 0.166
  base2     n=6 fps   566.5  p10   531.3  p1   483.1  p1 runs [399, 416, 461, 511, 505, 506]  tex 0.166
  new       n=6 fps   589.3  p10   552.9  p1   519.0  p1 runs [413, 481, 512, 528, 526, 529]  tex 0.068
  nodirect  n=6 fps   589.5  p10   549.8  p1   517.3  p1 runs [363, 425, 520, 514, 528, 533]  tex 0.079
```

Lane B (`iso_sum.py iso-B`):

```
hdr
  base      n=6 fps    58.5  p10    56.3  p1    53.7  p1 runs [53, 54, 54, 54, 54, 54]  tex 0.123
  base2     n=6 fps    58.5  p10    56.3  p1    53.7  p1 runs [54, 54, 54, 54, 54, 54]  tex 0.145
  new       n=6 fps    58.5  p10    56.3  p1    53.6  p1 runs [54, 54, 54, 54, 54, 51]  tex 0.074
  nodirect  n=6 fps    58.5  p10    56.3  p1    53.7  p1 runs [54, 54, 54, 54, 53, 54]  tex 0.089
memexport
  base      n=6 fps   170.8  p10   153.9  p1   134.8  p1 runs [136, 134, 135, 138, 135, 132]  tex 0.119
  base2     n=6 fps   171.2  p10   153.4  p1   135.8  p1 runs [134, 135, 138, 137, 137, 135]  tex 0.121
  new       n=6 fps   171.0  p10   153.5  p1   134.0  p1 runs [132, 137, 135, 137, 133, 130]  tex 0.049
  nodirect  n=6 fps   170.7  p10   152.8  p1   135.2  p1 runs [134, 137, 136, 136, 135, 115]  tex 0.058
stream
  base      n=6 fps   172.0  p10   154.3  p1   136.3  p1 runs [135, 136, 136, 138, 137, 135]  tex 0.138
  base2     n=6 fps   172.0  p10   154.2  p1   136.3  p1 runs [136, 137, 137, 137, 135, 135]  tex 0.141
  new       n=6 fps   171.9  p10   154.1  p1   136.8  p1 runs [138, 137, 137, 138, 136, 126]  tex 0.063
  nodirect  n=6 fps   171.9  p10   154.4  p1   136.7  p1 runs [137, 137, 136, 138, 137, 134]  tex 0.078
```

The two lanes' isolation runs overlapped in time, so these tables are supporting evidence only.

