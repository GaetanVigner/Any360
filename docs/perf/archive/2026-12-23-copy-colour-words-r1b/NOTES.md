# Colour words into depth in one draw (R1b, 2026-12-23)

Task R1b of the fn-handler, from R1's findings (`2026-12-22-depth-resolve-one-sample`): `CopyColourWords` (a colour
surface's EDRAM words converted into a depth surface over the same EDRAM, `SyncColourIntoDepth`) made three passes
over the rows, and the depth surface's 2x layers were loaded again from the rows after it. Radeon iGPU, scale 1,
Mirror's Edge: 1.37 + 0.56 ms a frame at the resolves' clears, 0.78 ms at draws, then 0.47 + 0.20 ms of layer
reloads (NVIDIA: 0.42 + 0.35 ms of reloads). This step fuses the three passes into one draw and writes the layers in
a second draw of the same kind, so they are not reloaded. Generic: every title whose colour words land under a depth
surface (Mirror's Edge's clears, Grand Theft Auto IV's depth restore, Far Cry 3) takes it.

Status: built and checked on the CPU side only (see "What is not verified yet"). No GPU test, timed run, replay or
game was run in this step: the GPUs were reserved. The commands to run are at the end.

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
layers draw (same bytes as the reload's draw, minus its read of the depth rows). To be measured (commands below).

## Files

- `layer/gfx/src/vulkan/depth_stencil_copy_shader.cpp`: `BuildColourWordsFragmentShader(bool layers)`.
- `layer/gfx/src/vulkan/renderer.cpp`: `CopyColourWords` (the one-draw path first, the three passes as the else
  branch, unchanged), `PrepareColourWordsDraw`, `RecordColourWordsDraw`, the switch and its environment variable, the
  pipelines' cleanup; test entry points `WriteRowsForTests`, `MakeViewsForTests`, `CopyColourWordsForTests`,
  `ReadDepthStencilForTests`.
- `layer/gfx/include/any360/gfx/vulkan/renderer.h`: the declarations, the two stats.
- `layer/gfx/tests/gfx_render_tests.cpp`: the test below.

## Test (`gfx_render_tests`, GPU: written, not run in this step)

"colour words into depth, one draw against three passes": a colour surface at pitch 200 (2.5 tiles: the last
tile's halves are not swapped) filled with hashed words plus chosen ones (0, FFFFFFFF, float24 exponents 0 and 15,
depth 0 and FFFFFF, stencil 00/FF/5A/...) in both halves of a tile; converted into D24S8 and D24FS8 depth surfaces,
on the device's host depth format and forced to D32S8, from k_8_8_8_8 and k_2_10_10_10, without and with 2x layers,
at scales 1 and 2, for three row ranges (0-4 to 0-4; 3-8 to 1-6; 254-256 to 250-252, cut by the colour's end). Each
case runs the three passes, then the one draw, on the same renderer with the same inputs, and reads back the whole
depth rows image (depth aspect and stencil aspect) and, for 2x, both layers (after `UseViews` reloads what is stale).
Checks: every depth texel and stencil byte of the rows and layers equal (96 cases); every converted texel against
its source word (stencil exact; unorm24 on D24 exact, on D32 by `lround(f * 16777215)`; float24 on D32 the float's
bits, or 1.0 where the value is above 1 and the attachment clamps; float24 on D24 within 1 of the CPU's
`f * 16777215 + 0.5`); where the device exports stencil, every case took the one draw, the 2x cases also the layers
draw, and no layer load followed any of them.

## What is not verified yet

- Nothing of this ran on a GPU: equality with the three passes, validation (core and synchronization) and the
  time saved are all unmeasured.
- NVIDIA (no stencil export on its Windows driver) gains nothing from this step, the layer reload included: it takes the three passes as before, so the test there compares the
  old path with itself; the one-draw path runs only on the Radeon. The Radeon's host depth is D32S8 (no D24S8
  attachment), so the shader's D24 branch (old modes 4 and 7) runs on neither GPU of this machine; the Deck (RADV)
  does D24S8 with stencil export and would cover it.
- Mode 7's multiply-add (float24 into a D24 host) is undecorated in both shaders: a driver may fuse it in one and not
  the other. The test allows the CPU's value within 1, but old == new must hold exactly; untested for the reason above.
- The replay digests on R1's captures (Mirror's Edge, Crackdown city/interior, Split/Second race/car select, Far Cry 3)
  are not checked yet.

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
- Not run (GPUs reserved): gfx_render_tests and every GPU test, the full suite (CLAUDE.md asks for it before a
  commit: it is the first GPU command below), replays, games.

## GPU commands to run (the owner)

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
