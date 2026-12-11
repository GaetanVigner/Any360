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
- Bench checks: `stream --check` has 0 wrong, and `gpu --check` has 0 wrong texture-probe and render-target-probe
  cells with a picture difference of 0.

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

`ab.ps1` runs all 15 scenes, base (main 0869e5e) against new (11ab998, the branch rebased on it), alternating, at
`--scale 2` uncapped, 3000 frames a run (exports-stream 600 after 4 warmup frames). `summary.py` takes the median of the runs.

- Both lanes run in one `-Lane AB` lock with no `-Cores`: nothing else runs on either GPU, and builds wait.
- Lane A: NVIDIA RTX 5070 Ti, `--cpu-affinity 0x0F00`, 5 runs each. Data in `A/`.
- Lane B: Radeon iGPU, `--cpu-affinity 0x5000`, 5 runs each. Data in `B/`.
- Before the runs, the new build's `stream --check` and `gpu --check` run on each GPU: `A/check-*.log`, `B/check-*.log`.

### Lane A

LANE_A_TABLE

### Lane B

LANE_B_TABLE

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

ISO_TABLES
