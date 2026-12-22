# D3DDevice_CreateTexture native, Mirror's Edge's binders, Split/Second's sub_888E7338 (2026-12-22)

## D3DDevice_CreateTexture

Not a wrapper of `any360::sys`: CreateTexture asks the title's own allocator (the XMemAlloc of the title's runtime,
not the kernel) for a 52-byte header (attributes 0x64800000), then for the base level's memory and the mips' memory
(attributes from the usage), and on a refusal frees what it had through the title's free (tags 0x24800000 for the
header, 0xB1800000 for the memory; Crackdown through a scoped object at r1 + 144). Between them its header function
(XGSetTextureHeaderEx) counts the levels, sizes each level through the format's block and fills the header. So it is
a native of the XDK layer: `texture::CreateTexture` (xdk_natives.h) calls the same allocator and free with the frame,
registers and return addresses the title's code has at each call (the callees store them in their own frames), fills
the header itself (`D3dTextureHeaderFill` / `D3dTextureHeaderAddresses`, any360/xdk/d3d_texture.h) from
`D3dTextureLayoutOf`, and returns what the title's function returns.

Found by instructions (`tools/d3d_textures.py`, its digests learned over every title module with `--learn`):

| Title | Module | CreateTexture | Root shape |
|---|---|---|---|
| Crackdown | default | 0x826AEC58 | scoped free, 304-byte frame |
| The Simpsons Game | default | 0x82440578 | 9353f163 |
| Test Drive Unlimited | default | 0x82672FF0 | 9353f163, line textures declined |
| Black Ops | default | 0x824A1D10 | b0e51425 |
| Mirror's Edge | default | 0x82812418 | b0e51425 |
| Split/Second | SKIPPER.DLL | 0x9804E5F8 | b0e51425 (module, not bindable yet) |
| Split/Second | SPLITSECOND1.DLL | 0x888D37D8 | b0e51425 (module, not bindable yet) |
| GTA IV | default | 0x829D3400 | 9353f163 |
| Burnout Paradise | default | 0x825BDF18 | 9353f163 |
| Burnout Paradise | update module | 0x8868B700 | 9353f163 (module, not bindable yet) |
| Far Cry 3 | default | 0x836572A0 | b0e51425 |
| Forza Motorsport 2 | default | 0x8236BEA0 | 9353f163 |
| Fable II | default | 0x82B923B8 | b0e51425 |
| Sonic | default | 0x8253A8D8 | 9353f163 |
| SvR 2009 | default | 0x82254EF0 | b0e51425 |
| NFS Most Wanted | default | 0x82589EA8 | 2005 runtime (40-byte header): not read, left to its code |

- Declined (the title's code runs): types other than 2D, volume, cube, array and line; more than 32 levels; a format
  whose block holds less than a byte (one build divides by it and traps); a table or frame not plain memory.
- Test Drive Unlimited's header function (digest 68e090fb6af9c113) keeps CreateTexture's packed argument for a line
  texture (type 20), where the others clear it, and aligns its rows as a 2D texture's: the base asks for 0x4000 where
  the other runtimes ask 0x1000 plus the mips. Carried as `D3dTextureBuild::line_as_2d`; the native declines line
  textures there rather than holding a second layout for a type no title was seen creating.
- Earlier note fixed in db/xdk_seed.json: the allocator is the title's, not an `any360::sys` export.
- Modules: `ANY360_MODULE_XDK_BIND` hands the executable's handler (ctx, base, original) and no value, and this native
  needs the module's build. Binding a module's copy needs a module native that carries a value (module_imports.h /
  module_natives.cpp): an interface change left to its owner.

Bit-exact: `host_d3d_texture_tests` runs every module's recompiled function (`tools/d3d_texture_models.py`) against
the native from the same state, 3,000 random calls a module (about 1,200 made, 370 refused by the allocator, 1,400
declined): every byte of the arena (the table pages, the stack above the dead frames, the header pool), r1, r3, r12,
r13, r14-r31, lr and every allocator and free call with its registers; then the handler's unchecked, checked and
verify modes. 15 modules, 616,974 checks, 0 different. The self-test case (`ANY360_D3D_TEXTURE_CASE`, d3d_cases.h)
compares the header with its memory addresses masked and whether it asked for mips, then gives both sides' memory back.

## Mirror's Edge's binders

Mirror's Edge's SetTexture (0x828127E0), SetStreamSource (0x82802790) and sampler filters (MinFilter 0x82801BF0,
MagFilter 0x82801D98) are the existing natives on its layout. What differed:

- SetTexture's frame is 192 bytes: its release record sits 112 bytes below the caller's stack pointer, not 80.
  `D3dLayout::texture_record` (default 80).
- SetStreamSource binds from the buffer's start: no offset argument is added. `D3dLayout::stream_offset` (default 1)
  and `stream_record` (64, unchanged).
- Its fetch constants (1152), vertex fetch constants (1912) and filters' table (0x821CD2D8), read by hand into
  titles/mirrorsedge/d3d_layout_read.json and merged into d3d_layout.json (only these five fields; a full re-map with
  tools/d3d_layout_map.py adds about 30 more fields, a follow-up to check against the title before taking).

Interface change to report: `D3dLayout` (d3d_state.h) gained `texture_record`, `stream_record` and `stream_offset`,
with defaults that keep every other title's behaviour; the reference models in d3d_reference.h read them.

Bit-exact: `xdk_d3d_binder_variants_tests`, Crackdown's and Mirror's Edge's recompiled SetTexture, SetStreamSource,
MinFilter and MagFilter against the natives on each title's layout, 1,500 calls each: the whole arena but the dead
frame below r1, and the record words. 12,002 checks, 0 different.

## Split/Second's sub_888E7338

The tiling DPC's GPU wait (tile op 0x8A) of SPLITSECOND1.DLL's D3D runtime: the newer XDK's copy of Crackdown's
sub_826CD950 (the same instructions as Black Ops' 0x824B5770 and SKIPPER.DLL's 0x980669B0). It walks six fence slots
from the device (+ 11340, 108 bytes apart) and, for each one set, waits for the GPU's word to reach the fence through
the D3D GPU wait step sub_888E0A70. Cost (2026-12-22-cpu-deck-breakdown, 0.1.871, before the step's binding): 0.90%
self (2.9 ms a frame); the 8.4% was with its wait step (inclusive), GPU-wait spin, already gone since v0.1.1007 where
the step is module-bound on D3dGpuWaitStep and sleeps. Recorded in db/xdk_seed.json as "D3D tiling GPU wait" (with
Crackdown's and Black Ops' addresses); no native: the loop is 6 rounds of loads and compares around the step.

## Measured

`bench_runs.ps1`: 5 runs on lane A (cores 0x0F00) and 5 on lane B (0xF000), alternating, under the machine lock;
each run ends with its process line (exit code, CPU% of one core, private memory peak: 12.9 MB and 8.8 MB). The
original is the title's recompiled function through the ABI; allocations are host allocations a call (0 for both
natives). Medians of the 5 runs a lane:

| Function | Lane | Original avg / median / 10% / 1% (ns) | Any360 avg / median / 10% / 1% (ns) | B / call | allocs / call | Speed (median) | Bound (ns) | Any360 / bound |
|---|---|---|---|---:|---:|---:|---:|---:|
| CreateTexture (burnoutparadise burnoutupdate) | A | 330.7 / 287.5 / 346.1 / 521.5 | 61.9 / 52.7 / 82.4 / 84.0 | 0 | 0 | 5.46x | 29.3 | 1.80x |
| CreateTexture (burnoutparadise burnoutupdate) | B | 299.0 / 287.5 / 303.1 / 462.5 | 53.1 / 52.0 / 53.1 / 67.6 | 0 | 0 | 5.53x | 27.3 | 1.90x |
| CreateTexture (burnoutparadise default) | A | 331.7 / 285.9 / 432.4 / 551.2 | 56.4 / 52.0 / 69.5 / 92.2 | 0 | 0 | 5.50x | 27.7 | 1.88x |
| CreateTexture (burnoutparadise default) | B | 295.4 / 284.8 / 302.7 / 505.1 | 55.5 / 52.0 / 77.0 / 91.0 | 0 | 0 | 5.48x | 27.0 | 1.93x |
| CreateTexture (codbo default) | A | 321.5 / 287.5 / 446.9 / 525.4 | 55.8 / 52.3 / 68.0 / 99.2 | 0 | 0 | 5.50x | 30.5 | 1.71x |
| CreateTexture (codbo default) | B | 325.7 / 285.2 / 441.8 / 518.8 | 61.9 / 52.3 / 89.8 / 102.0 | 0 | 0 | 5.45x | 27.3 | 1.92x |
| CreateTexture (crackdown default) | A | 337.8 / 288.3 / 476.2 / 526.6 | 54.9 / 52.0 / 61.7 / 98.4 | 0 | 0 | 5.54x | 27.0 | 1.93x |
| CreateTexture (crackdown default) | B | 330.8 / 294.1 / 443.0 / 513.3 | 53.4 / 52.0 / 54.7 / 81.2 | 0 | 0 | 5.66x | 27.7 | 1.88x |
| CreateTexture (fable2 default) | A | 339.9 / 289.5 / 438.3 / 535.2 | 56.7 / 52.7 / 63.3 / 94.5 | 0 | 0 | 5.49x | 28.1 | 1.88x |
| CreateTexture (fable2 default) | B | 308.3 / 291.4 / 363.7 / 525.0 | 54.1 / 52.0 / 55.9 / 77.3 | 0 | 0 | 5.60x | 28.1 | 1.85x |
| CreateTexture (farcry3 default) | A | 329.3 / 285.9 / 345.3 / 515.2 | 56.2 / 52.3 / 77.3 / 98.0 | 0 | 0 | 5.47x | 28.1 | 1.86x |
| CreateTexture (farcry3 default) | B | 291.1 / 286.3 / 296.5 / 360.5 | 57.9 / 51.6 / 82.8 / 89.5 | 0 | 0 | 5.55x | 29.3 | 1.76x |
| CreateTexture (forza2 default) | A | 314.7 / 292.6 / 396.9 / 512.1 | 55.9 / 52.0 / 68.4 / 97.3 | 0 | 0 | 5.63x | 28.1 | 1.85x |
| CreateTexture (forza2 default) | B | 327.9 / 291.8 / 450.8 / 504.3 | 56.0 / 52.3 / 55.9 / 89.1 | 0 | 0 | 5.58x | 27.3 | 1.92x |
| CreateTexture (gta4 default) | A | 329.2 / 286.7 / 469.9 / 539.8 | 53.2 / 52.0 / 52.3 / 86.3 | 0 | 0 | 5.51x | 28.5 | 1.82x |
| CreateTexture (gta4 default) | B | 310.8 / 286.7 / 402.0 / 543.0 | 55.9 / 52.0 / 77.0 / 89.5 | 0 | 0 | 5.51x | 27.0 | 1.93x |
| CreateTexture (mirrorsedge default) | A | 336.8 / 298.0 / 341.8 / 531.6 | 54.3 / 51.6 / 64.5 / 77.3 | 0 | 0 | 5.78x | 29.3 | 1.76x |
| CreateTexture (mirrorsedge default) | B | 316.3 / 291.8 / 460.5 / 505.5 | 62.5 / 52.0 / 85.9 / 109.8 | 0 | 0 | 5.61x | 27.3 | 1.90x |
| CreateTexture (simpsons default) | A | 342.1 / 294.9 / 469.9 / 539.1 | 57.2 / 52.3 / 83.2 / 100.8 | 0 | 0 | 5.64x | 27.0 | 1.94x |
| CreateTexture (simpsons default) | B | 315.7 / 293.0 / 396.1 / 527.0 | 53.2 / 52.0 / 52.0 / 90.2 | 0 | 0 | 5.63x | 27.3 | 1.90x |
| CreateTexture (sonic06 default) | A | 303.6 / 284.0 / 387.1 / 493.0 | 52.9 / 52.0 / 54.3 / 73.4 | 0 | 0 | 5.46x | 29.3 | 1.77x |
| CreateTexture (sonic06 default) | B | 317.0 / 285.5 / 466.8 / 518.0 | 55.2 / 53.1 / 69.5 / 94.1 | 0 | 0 | 5.38x | 29.3 | 1.81x |
| CreateTexture (splitsecond skipper) | A | 315.6 / 290.2 / 402.7 / 527.0 | 57.0 / 52.0 / 75.8 / 105.5 | 0 | 0 | 5.58x | 28.9 | 1.80x |
| CreateTexture (splitsecond skipper) | B | 300.5 / 285.5 / 302.7 / 488.7 | 54.6 / 52.0 / 53.1 / 103.9 | 0 | 0 | 5.49x | 27.3 | 1.90x |
| CreateTexture (splitsecond splitsecond1) | A | 346.0 / 291.4 / 465.2 / 527.0 | 65.0 / 52.7 / 93.8 / 103.5 | 0 | 0 | 5.53x | 28.1 | 1.88x |
| CreateTexture (splitsecond splitsecond1) | B | 301.5 / 284.0 / 319.9 / 451.6 | 52.4 / 52.0 / 53.1 / 73.4 | 0 | 0 | 5.46x | 28.1 | 1.85x |
| CreateTexture (svr2009 default) | A | 340.1 / 289.1 / 473.4 / 519.5 | 55.5 / 52.3 / 59.8 / 100.8 | 0 | 0 | 5.53x | 28.5 | 1.84x |
| CreateTexture (svr2009 default) | B | 330.7 / 290.2 / 462.5 / 510.9 | 56.7 / 52.0 / 60.2 / 101.2 | 0 | 0 | 5.58x | 27.3 | 1.90x |
| CreateTexture (tdu default) | A | 304.3 / 278.5 / 393.8 / 514.8 | 52.6 / 52.0 / 52.3 / 72.3 | 0 | 0 | 5.36x | 27.7 | 1.88x |
| CreateTexture (tdu default) | B | 288.2 / 277.0 / 290.2 / 484.8 | 53.1 / 53.1 / 53.1 / 66.0 | 0 | 0 | 5.22x | 28.1 | 1.89x |
| MagFilter (crackdown) | A | 9.05 / 8.59 / 9.38 / 14.84 | 6.74 / 6.64 / 6.64 / 8.59 | 0 | 0 | 1.29x | | |
| MagFilter (crackdown) | B | 8.95 / 8.59 / 8.98 / 16.41 | 7.37 / 6.64 / 9.77 / 14.84 | 0 | 0 | 1.29x | | |
| MagFilter (mirrorsedge) | A | 11.49 / 11.33 / 11.33 / 18.36 | 6.74 / 6.64 / 6.64 / 11.72 | 0 | 0 | 1.71x | | |
| MagFilter (mirrorsedge) | B | 11.73 / 11.33 / 11.72 / 15.62 | 6.68 / 6.64 / 6.64 / 8.59 | 0 | 0 | 1.71x | | |
| MinFilter (crackdown) | A | 9.60 / 8.98 / 11.33 / 17.19 | 6.99 / 6.64 / 6.64 / 13.28 | 0 | 0 | 1.35x | | |
| MinFilter (crackdown) | B | 9.71 / 8.98 / 13.67 / 17.58 | 7.20 / 6.64 / 8.98 / 13.67 | 0 | 0 | 1.35x | | |
| MinFilter (mirrorsedge) | A | 12.07 / 11.33 / 12.11 / 22.66 | 6.71 / 6.64 / 6.64 / 9.38 | 0 | 0 | 1.71x | | |
| MinFilter (mirrorsedge) | B | 11.85 / 11.33 / 11.72 / 23.44 | 8.74 / 6.64 / 13.67 / 14.84 | 0 | 0 | 1.71x | | |
| SetStreamSource (crackdown) | A | 18.94 / 17.58 / 18.36 / 33.20 | 8.70 / 8.20 / 8.59 / 17.97 | 0 | 0 | 2.14x | | |
| SetStreamSource (crackdown) | B | 18.41 / 17.58 / 18.36 / 36.72 | 9.90 / 8.20 / 16.02 / 19.92 | 0 | 0 | 2.14x | | |
| SetStreamSource (mirrorsedge) | A | 18.89 / 17.19 / 19.53 / 37.11 | 8.50 / 8.20 / 8.98 / 12.11 | 0 | 0 | 2.10x | | |
| SetStreamSource (mirrorsedge) | B | 20.03 / 17.19 / 32.03 / 39.45 | 8.83 / 8.20 / 12.50 / 17.19 | 0 | 0 | 2.10x | | |
| SetTexture (crackdown) | A | 26.00 / 25.00 / 26.17 / 48.83 | 11.00 / 10.16 / 14.45 / 18.36 | 0 | 0 | 2.46x | | |
| SetTexture (crackdown) | B | 27.51 / 25.00 / 36.72 / 53.52 | 11.63 / 10.55 / 16.02 / 20.31 | 0 | 0 | 2.37x | | |
| SetTexture (mirrorsedge) | A | 30.51 / 28.91 / 30.47 / 50.39 | 10.70 / 10.16 / 10.55 / 18.36 | 0 | 0 | 2.85x | | |
| SetTexture (mirrorsedge) | B | 35.81 / 28.91 / 54.69 / 66.02 | 11.80 / 10.55 / 18.36 / 22.66 | 0 | 0 | 2.74x | | |

Verdicts: CreateTexture 5.4-5.7x at the median on every module (the slowest single run
2.98x, both sides slower in it), at 1.9x a bound that is itself 10x below the original: 100x cannot be reached (LIMITS.md), the
row stays open on the layout computation. The binders: 1.3-2.8x, every title's original under 100 call floors
(LIMITS.md).

## Files

- host_d3d_texture_run<N>_<lane>.txt, xdk_d3d_binder_variants_run<N>_<lane>.txt: the runs.
- bench_runs.ps1: how they were run.
- LIMITS.md: the bounds.
