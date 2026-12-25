# Colour words into depth in one draw (R1b, 2026-12-23)

Task R1b of the fn-handler, from R1's findings (`2026-12-22-depth-resolve-one-sample`): `CopyColourWords` (a colour
surface's EDRAM words converted into a depth surface over the same EDRAM, `SyncColourIntoDepth`) made three passes
over the rows, and the depth surface's 2x layers were loaded again from the rows after it. Radeon iGPU, scale 1,
Mirror's Edge: 1.37 + 0.56 ms a frame at the resolves' clears, 0.78 ms at draws, then 0.47 + 0.20 ms of layer
reloads (NVIDIA: 0.42 + 0.35 ms of reloads). This step fuses the three passes into one draw and writes the layers in
a second draw of the same kind, so they are not reloaded. Generic: every title whose colour words land under a depth
surface (Mirror's Edge's clears, Grand Theft Auto IV's depth restore, Far Cry 3) takes it.

Status: run on both GPUs on 2026-12-23 (0.1.1152 plus this branch), results below. `gfx_render_tests` still had one
failing check in that run, in the test's own tolerance. The corrected test passes on both GPUs (2026-12-25, on 0.1.1324, below).
The full suite is still to run. The D24 branch still needs the Steam Deck.

## Results (Radeon iGPU, `gfx_replay --bench --repeat 3 --resolve-times`, `elev_s1_multi.cap`)

Medians of 10 values (5 runs a variant, alternating, passes 1 and 2 of each; pass 0 makes the pipelines). Same binary:
before is `ANY360_COLOUR_WORDS_PASSES=3`, after is the default. The NVIDIA card was running other replays meanwhile.

| GPU ms a frame | scale 1 before | after | scale 2 before | after |
|---|---|---|---|---|
| total | 34.257 | 32.833 | 123.446 | 114.563 |
| kind "other" (holds the conversions) | 2.785 | 1.131 | 12.705 | 4.133 |
| conversions, rows 45-90 | 0.675 | 0.197 | 3.314 | 0.780 |
| conversions, rows 47-90 | 0.142 | 0.043 | 0.629 | 0.170 |
| conversions, rows 64-128 (a resolve's clear) | 1.127 | 0.372 | 5.621 | 1.443 |
| conversions, rows 64-90 (a resolve's clear) | 0.468 | 0.157 | 1.974 | 0.601 |
| 2x layer copies | 1.853 | 1.816 | 7.625 | 7.752 |

- The four conversions: 2.41 -> 0.77 ms at scale 1, 11.54 -> 2.99 ms at scale 2.
- The layers draw never ran in this capture (no `one pass into layers` line), so the reload saving expected above
  (0.47 + 0.20 ms) did not come: "2x layer copies" is unchanged. Only the render test exercises that draw. Which of its
  conditions fails here was not traced.
- These are replay medians over whole frames: no 1% low and no game run was measured.

Images (`--digest`, every swap), scales 1 and 2, on Mirror's Edge, Fable II (Bowerstone), Crackdown (city, interior),
Split/Second (race, car select):

- NVIDIA, against main's binary: 12 of 12 the same (it keeps the three passes, so this shows the old path unmoved).
- Radeon, one draw against three passes: 11 of 12 the same. Bowerstone at scale 1 is not comparable: the three passes
  differ from themselves between two runs. Only the Mirror's Edge runs are known to have taken the one draw; the other
  captures were not run with `--resolve-times`, so they may hold no such conversion.

Render test, core and synchronization validation, 0 validation errors on both GPUs:

- Radeon (D32S8, by choice and forced): 96 cases, 0 texels differ in the rows, 0 in the layers, 0 stencil bytes wrong,
  96 fused draws, 48 into the layers, 0 layer loads after them. NVIDIA: 0 fused draws, 0 differences.
- The failing check compared each depth texel with its source word (see the next section).

| per run mean of passes 1 and 2, median (min-max) of 5 runs | before | after |
|---|---|---|
| Radeon scale 1, GPU ms a frame | 34.04 (33.92-37.26) | 32.93 (32.56-34.75) |
| Radeon scale 1, conversions' kind "other" | 2.76 (2.68-3.36) | 1.14 (1.12-1.19) |
| Radeon scale 1, CPU ms a frame running the kicks | 39.46 (38.69-48.12) | 38.17 (37.38-41.93) |
| Radeon scale 2, GPU ms a frame | 124.18 (119.77-126.44) | 114.83 (113.25-115.60) |
| Radeon scale 2, conversions' kind "other" | 12.71 (10.67-14.04) | 4.13 (4.09-4.20) |
| Radeon scale 2, CPU ms a frame running the kicks | 132.38 (127.10-134.26) | 122.80 (119.66-124.06) |

At scale 2 every "after" run is below every "before" run. At scale 1 that holds for the conversions, but the whole
frame's ranges overlap. The CPU time contains the wait for the GPU. NVIDIA was not timed: it runs the same three passes.

Raw output: `raw/radeon-bench.txt` (pass lines of the 20 timed runs), `raw/checks.txt` (digests, exit codes, render tests).

### The corrected test (2026-12-25, c119ef3b on 0.1.1324)

`gfx_render_tests`, core and synchronization validation, host depth as the device chooses and forced to D32S8: 0 failing
checks and 0 validation errors in the four runs.

| 96 cases | texels differ, rows / layers | stencil / depth unlike their words | fused draws | into the layers | layer loads after |
|---|---:|---:|---:|---:|---:|
| NVIDIA, both formats | 0 / 0 | 0 / 0 | 0 | 0 | 48 |
| Radeon, both formats | 0 / 0 | 0 / 0 | 96 | 48 | 0 |

NVIDIA has no stencil export: it keeps the three passes and their 48 reloads. With the device's own format the 64 validation
warnings are, one for one, those of 0.1.1298, before this branch: instance functions asked of the device, fragment outputs nothing reads.

**Verdict: to land**, once the full suite is green.

## The test's tolerance

New draw against three passes: no tolerance, 0 texels differ on both GPUs. Only the check against the source word has
one, and only where the shader divides: unorm24 into a D32 host, `float(word) / 16777215`.

| | NVIDIA | Radeon |
|---|---:|---:|
| texels off, measured | 263,744 | 527,488 (each of the two D32S8 halves: 263,744) |
| texels off, computed with the rounded reciprocal | 263,744 | 527,488 |
| texels off, computed with a true division | 0 | 0 |

The runs printed counts, not values. Computed over all 2^24 words: the true division is never off; the product with
the rounded reciprocal is off for 6,291,455 words, always by +1, the first being 0x600000 (3EC00002 instead of
3EC00001). So one unit is the largest error this arithmetic can give. It predates this change. The D24 path's
`u * 2^-24 + u * 2^-48` would be exact.

float24 into a D24 host had one unit too: its CPU value was computed in doubles. It is now computed in floats, as the
shader does, and compared exactly; the product and sum fused or not give the same result for all 2^24 words. This
stricter check passes (2026-12-25) on NVIDIA's D24S8, through the three passes: no card here takes the one draw there.

It relies on the GPU rounding to nearest: rounding toward zero, which Vulkan also allows, gives another result for
1,048,576 words. The test now prints its first texel unlike its word (word, value, formats, place).

The error itself remains in the renderer, before and after this change: on a D32 host (every Radeon surface) a D24
word from 0x600000 up can come back one unit too high. `u * 2^-24 + u * 2^-48`, computed over all 2^24 words, brings
every word back (24 of them one float unit away from the true division).

## Design

Before (kept as the reference, `ANY360_COLOUR_WORDS_PASSES=3` or `SetColourWordsPasses(false, false)`):

1. colour out: the colour surface's samples resolved into its rows, then its rows copied into the depth word buffer
   (`vkCmdCopyImageToBuffer`, 4 bytes a texel);
2. compute: `depth_word_shader` mode 4-7 turns each word into the host depth (D24 in the low bits, or a float) and
   packs the stencil bytes (8 more bytes a texel read and written);
3. into depth: `BuildDepthWordsFragmentShader` draws the buffer into the depth rows, each 80-sample tile's halves
   swapped (a depth tile's layout), stencil exported; without stencil export, `vkCmdCopyBufferToImage` per half run.

Then `DropSamples` has marked those rows stale in the depth surface's layers, and the next 2x pass (`UseViews`)
loads them again (a second draw over the same rows, `ViewsCopyDraw`).

After (default, where the device exports stencil and the colour image is sampled):

- One draw (`BuildColourWordsFragmentShader(false)`, `RecordColourWordsDraw`) over the depth rows. Each fragment
  fetches the colour texel at its swapped column and row (`shift` = colour top - depth top), rebuilds the EDRAM word
  from the unorm channels (k_8_8_8_8: `round(c * 255)`, R in the low byte; k_2_10_10_10: 10/10/10/2 bits, R in the
  low bits), and converts `word >> 8` and `word & 0xFF` with the same SPIR-V operations as the compute modes 4-7 and
  the old draw, in the same order and with the same `NoContraction` decorations (on the unorm sum only) and the same
  absences (mode 5's `FDiv`, mode 7's multiply-add), so a driver compiles the same arithmetic. No buffer, no
  compute, no barriers between passes: the rows are read once (4 B a texel) and written once (depth + stencil).
- The word is rebuilt from the unorm view because the integer (R32_UINT) alias exists only under host MSAA
  (`bits_alias`); making every colour surface MUTABLE_FORMAT to get it would change every title's images. The
  round trip is exact: unorm8 to float is c / 255, within far less than 0.5 / 255 of c on every driver.
- Layers: when the depth surface has 2x layers that held what its rows hold before the call (`!StaleViews()`,
  checked before `DropSamples` marks the rows), a second draw of the same shader in multiview
  (`BuildColourWordsFragmentShader(true)`, view mask `ViewMask()` as the reload uses) writes the same pixels into the
  layers: a layer row `yl` of view `v` reads the rows image's row `yl / s * 2s + v * s + yl % s` (the reload's map), so
  each layer texel gets exactly what the reload would have loaded from the rows. Then `FreshViews()`: the only stale
  rows were these. With `ANY360_VIEWS_LOAD_COPY=1` (reload by buffer copy, both layers) the layers are not written
  (the reload stays the reference there).
- One descriptor set (the colour view, both bindings of the depth copy layout) for both draws, taken from the batch's
  depth pool; a full memory barrier before and after the draws (passes in one layout have none between them).
  The pool holds `kDepthSets` = 64 descriptors a batch (2 a set): 32 such calls a batch share it with the other
  draw copies (DepthStencilCopy, RowsCopyDraw, ViewsCopyDraw); when it is spent the call takes the three passes and
  the others their copies, as before. Mirror's Edge makes about 4 conversions a frame.
- Fallbacks, nothing recorded first: no stencil export (NVIDIA's Windows driver), the colour image not sampled, a
  format other than k_8_8_8_8 / k_2_10_10_10, the pipeline not made, or the batch's depth sets spent: the three passes,
  as before (the word buffer is only grown on that path now).
- `--resolve-times` names: the three-pass path keeps R1's parts (`colour out`, `compute`, `into depth`); the fused
  path is `one pass` (the colour's sample resolve, the barrier and the rows draw) and `one pass into layers`.
- Switches: `SetColourWordsPasses(fused, layers)`; `ANY360_COLOUR_WORDS_PASSES=3` (three passes, layers reloaded),
  `=2` (one pass, layers reloaded), unset (one pass and the layers). Stats: `colour_words_fused`,
  `colour_words_layers` (and `depth_word_draws` as before, one a rows draw).

Bytes (rows of 1280 x 64 texels, scale 1): before, copy out 4 B read + 4 B written, compute 4 + 5 read and 5 written
(depth and stencil copies), draw 5 read + depth/stencil written: ~27 B a texel plus three barriers; after, 4 B read
and the depth/stencil write: ~9 B. Expected on the Radeon (bandwidth bound at ~30 GB/s, R1's LIMITS): the clear's
1.37 + 0.56 ms near 0.45 + 0.19 ms, the draws' 0.78 ms near 0.26 ms, and the 0.47 + 0.20 ms reloads replaced by the
layers draw (same bytes as the reload's draw, minus its read of the depth rows). Measured above.

## Files

- `layer/gfx/src/vulkan/depth_stencil_copy_shader.cpp`: `BuildColourWordsFragmentShader(bool layers)`.
- `layer/gfx/src/vulkan/renderer.cpp`: `CopyColourWords` (the one-draw path first, the three passes as the else
  branch, unchanged), `PrepareColourWordsDraw`, `RecordColourWordsDraw`, the switch and its environment variable, the
  pipelines' cleanup; test entry points `WriteRowsForTests`, `MakeViewsForTests`, `CopyColourWordsForTests`,
  `ReadDepthStencilForTests`.
- `layer/gfx/include/any360/gfx/vulkan/renderer.h`: the declarations, the two stats.
- `layer/gfx/tests/gfx_render_tests.cpp`: the test below.

## Test (`gfx_render_tests`)

"colour words into depth, one draw against three passes": a colour surface at pitch 200 (2.5 tiles: the last
tile's halves are not swapped) filled with hashed words plus chosen ones (0, FFFFFFFF, float24 exponents 0 and 15,
depth 0 and FFFFFF, stencil 00/FF/5A/...) in both halves of a tile; converted into D24S8 and D24FS8 depth surfaces,
on the device's host depth format and forced to D32S8, from k_8_8_8_8 and k_2_10_10_10, without and with 2x layers,
at scales 1 and 2, for three row ranges (0-4 to 0-4; 3-8 to 1-6; 254-256 to 250-252, cut by the colour's end). Each
case runs the three passes, then the one draw, on the same renderer with the same inputs, and reads back the whole
depth rows image (depth aspect and stencil aspect) and, for 2x, both layers (after `UseViews` reloads what is stale).
Checks: every depth texel and stencil byte of the rows and layers equal (96 cases); every converted texel against
its source word (stencil exact; unorm24 on D24 exact, on D32 `lround(f * 16777215)` within 1; float24 on D32 the float's
bits, or 1.0 where the value is above 1 and the attachment clamps; float24 on D24 the CPU's
`f * 16777215 + 0.5`); where the device exports stencil, every case took the one draw, the 2x cases also the layers
draw, and no layer load followed any of them.

## What is not verified yet

- NVIDIA (no stencil export on its Windows driver) gains nothing from this step, the layer reload included: it takes the three passes as before, so the test there compares the
  old path with itself; the one-draw path runs only on the Radeon. The Radeon's host depth is D32S8 (no D24S8
  attachment), so the shader's D24 branch (old modes 4 and 7) runs on neither GPU of this machine; the Deck (RADV)
  does D24S8 with stencil export and would cover it.
- Mode 7's multiply-add (float24 into a D24 host) is undecorated in both shaders: a driver may fuse it in one and not
  the other. The result is the same either way (computed for all 2^24 words).
- Far Cry 3's capture was not replayed.

## CPU-side checks (this step)

- Build: `layer\sys\test.ps1 -BuildOnly` (RelWithDebInfo, clang), 761 steps, no error; "every test program runs in
  the suite".
- SPIR-V: `BuildColourWordsFragmentShader(false)` (799 words) and `(true)` (885 words) dumped by a scratch program
  (the shader sources and the vendored SPIR-V builder compiled with clang-cl) pass `spirv-val --target-env
  vulkan1.3` (Vulkan SDK 1.4.363), as do the old draw (`BuildDepthWordsFragmentShader`) and compute
  (`BuildDepthWordShader`) rebuilt the same way. The disassembly shows `NoContraction` on the unorm sum's two
  multiplies and its add only, mode 5's `OpFDiv`, mode 7's undecorated `OpFMul`/`OpFAdd`, as in the old shaders.
- CPU-only test programs of `any360_gfx` (no Vulkan device), all pass: gfx_shader_tests, gfx_resolve_cpu_tests (40
  checks), gfx_cp_packet_tests, gfx_cp_tests, gfx_flat_key_map_tests, gfx_index_tests, gfx_patch_tests,
  gfx_recipe_store_tests, gfx_write_back_tests (3492 checks). None of them reaches the changed code: the change is
  GPU work only, so its checks are the GPU commands below.
- The new render test uploads and reads back whole surfaces (up to 400 x 8192 texels) about 200 times: expect it to
  add seconds to gfx_render_tests, more under synchronization validation.
- Not run: the full suite, games.

## GPU commands

From `F:\Any360\any360-fn-r1b` after the build (`out\sys`), each under the machine lock of the GPU it uses.

1. The render test under validation (core and synchronization, as `test.ps1` runs it), on each GPU, host depth as
   the device chooses and forced to D32S8:

   ```powershell
   $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'; $env:VK_LAYER_VALIDATE_SYNC = '1'; $env:VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC = '1'
   foreach ($gpu in 'NVIDIA', 'Radeon') {
     .\out\sys\gfx\gfx_render_tests.exe $gpu *> "F:\Crackdown\scratch\fn-handler\r1b\render_$gpu.txt"; "exit $LASTEXITCODE"
     $env:ANY360_DEPTH_D32S8 = '1'; .\out\sys\gfx\gfx_render_tests.exe $gpu *> "F:\Crackdown\scratch\fn-handler\r1b\render_${gpu}_d32.txt"; "exit $LASTEXITCODE"; Remove-Item Env:ANY360_DEPTH_D32S8
   }
   Remove-Item Env:VK_INSTANCE_LAYERS, Env:VK_LAYER_VALIDATE_SYNC, Env:VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC  # none of this under validation below
   Select-String -Path F:\Crackdown\scratch\fn-handler\r1b\render_*.txt -Pattern 'colour words into depth|failing checks|Validation Error'
   ```

   Expect "0 texels differ in the rows, 0 in the layers; 0 stencil bytes and 0 depth texels unlike their words",
   on the Radeon "96 fused draws, 48 into the layers, 0 layer loads after them", on NVIDIA 0 fused draws (no
   stencil export), 0 failing checks and 0 validation messages. Then the whole suite: `.\layer\sys\test.ps1 -Gpus
   NVIDIA,Radeon -Nasm F:\Crackdown\tools\nasm\nasm-2.16.03\nasm.exe`.

2. Digests unchanged against the three passes, on R1's captures, scales 1 and 2, both GPUs (the binary is the same;
   `ANY360_COLOUR_WORDS_PASSES=3` is the before):

   ```powershell
   $caps = 'F:\Mirrorsedge\captures\elev_s1_multi.cap', 'F:\Crackdown\captures\city.a360cap', 'F:\Crackdown\captures\interior.a360cap',
           'F:\Split-Second\captures\ss_race.a360cap', 'F:\Split-Second\captures\ss_carselect_0.1.761.a360cap',
           'F:\FarCry3\captures\fc3-0.1.968\fc3_ingame_0.1.968.a360cap', 'D:\fable2-capture\bowerstone.a360cap'
   foreach ($gpu in 'NVIDIA', 'Radeon') { foreach ($s in 1, 2) { foreach ($c in $caps) { foreach ($v in '3', '') {
     $env:ANY360_COLOUR_WORDS_PASSES = $v
     .\out\sys\gfx\gfx_replay.exe $c --gpu $gpu --scale $s --digest *> "F:\Crackdown\scratch\fn-handler\r1b\digest_$([IO.Path]::GetFileNameWithoutExtension($c))_${gpu}_s${s}_p$(if ($v) { $v } else { 1 }).txt"
   } } } }
   Remove-Item Env:ANY360_COLOUR_WORDS_PASSES
   ```

   Every swap's digest equal between `_p3` and `_p1` (Radeon: the one-draw path; NVIDIA: the same path both times).

3. GPU time before/after, Radeon (the small machine's GPU), uncapped, 5 runs a variant alternating, scales 1 and 2:

   ```powershell
   foreach ($c in 'F:\Mirrorsedge\captures\elev_s1_multi.cap', 'D:\fable2-capture\bowerstone.a360cap') { foreach ($s in 1, 2) { foreach ($run in 1..5) { foreach ($v in '3', '2', '') {
     $env:ANY360_COLOUR_WORDS_PASSES = $v
     .\out\sys\gfx\gfx_replay.exe $c --gpu Radeon --scale $s --bench --repeat 3 --resolve-times *> "F:\Crackdown\scratch\fn-handler\r1b\bench_$([IO.Path]::GetFileNameWithoutExtension($c))_s${s}_p$(if ($v) { $v } else { 1 })_run$run.txt"
   } } } }
   Remove-Item Env:ANY360_COLOUR_WORDS_PASSES
   ```

   Compare per variant: the pass lines' "GPU ... ms a frame" median, the kind "other" (the conversions) and "2x layer
   copies" (the reloads), and the `colour words into depth ... |colour out / |compute / |into depth` lines (p3)
   against `|one pass` and `|one pass into layers` (p1; p2 = one pass with the layers still reloaded). Also on
   NVIDIA for Mirror's Edge (it keeps the three passes: no change expected). R1's figures to beat (Radeon, scale 1,
   Mirror's Edge): 1.37 + 0.56 ms (clears' conversions), 0.78 ms (draws' conversions), 0.47 + 0.20 ms (reloads).

## Pictures at MSAA 4x (2026-12-25, 0.1.1439's gfx_replay, Radeon)

An in-game pair of Mirror's Edge screenshots (x2, MSAA 4x, one method each) showed different colours. Three captures were
replayed with one draw and with three passes (`ANY360_COLOUR_WORDS_PASSES=3`), twice each: `elev_s1_multi.cap`, and two of
the rooftops' level the screenshots show.

| Capture | Pictures | scale 2, MSAA 4x | scale 2, no MSAA | scale 1, MSAA 4x |
|---|---|---|---|---|
| elevator | 12 | 0 differ | 0 differ | 0 differ |
| rooftops, stall 1 | 13 | 0 differ | 0 differ | 0 differ |
| rooftops, stall 2 | 18 | 0 differ | 0 differ | 0 differ |

`--resolve-times` shows the one draw in all three captures at scale 2 with MSAA 4x (`one pass`), and the three passes in
the other run. The digests of the repeated runs are the same. In these captures the method does not change a pixel. The
two screenshots were taken at different moments of the replayed route; what changes the colours between them is not
established. The draw into the layers did not run in these captures.
