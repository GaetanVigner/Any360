# 2026-12-23: C2, k_1_5_5_5 resolves on the GPU

Branch `resolve-1555-c2`, on `copy-cpu-c1` (65d3ee4a). Build only and CPU tests: the GPUs and the timing lanes were
reserved, so nothing here ran on a GPU (see "Not verified").

## Why

C1 found that after G7 (k_8 on the GPU) Fable II still resolves its 8_8_8_8 target to k_1_5_5_5 with the red/blue
swap at 256, 128, 64 and 32 square, four a frame, on the CPU path. Each one does `Flush(); WaitIdle();`, a one-time
submit of the copy that waits again, then the CPU conversion: a full GPU round trip on the renderer's thread, which
G7's log shows bound by resolves (10.4 ms of a 17 ms frame). The format is generic (any title resolving an 8-bit
target to a 16-bit 1:5:5:5 texture), so the path is too.

## What

- `VulkanRenderer::Copy`: a colour resolve from an R8G8B8A8 target to k_1_5_5_5 (format 3) goes to the GPU when the
  device has R16_UINT storage images (`storage_1555_`: STORAGE, SAMPLED, BLIT_SRC/DST and TRANSFER_SRC/DST optimal
  features and `shaderStorageImageExtendedFormats`). Swap on or off, any exponent bias, one sample, both samples of
  a 2x pixel averaged, or the four of a 4x one, or one sample of a 2x pixel. 4x with two of four samples stays on the
  CPU (the GPU paths take all samples or one of a 2x pixel). Without the format feature: the CPU path as before.
- The conversion: a mode of the k_16_16_16_16 compute pass (`fixed16_shader.cpp`, `kRgba8To1555[Swapped]`), same set
  layout, push constants grown by one member (the first sample, 44 -> 48 bytes). It repeats the CPU path's float
  expression in the CPU path's order, each product and sum NoContraction: the byte recovered from the fetched unorm
  (`floor(t * 255 + 0.5)`), times `1.0f / 255.0f`, summed over the samples, times `2^bias / samples` (computed on the
  CPU as `std::ldexp(1.0f, bias) / float(samples)` and pushed, so no GPU division is involved), clamped, red/blue
  swapped, times 31 (alpha 1) plus 0.5, floored. Vulkan makes OpFMul and OpFAdd correctly rounded, so the words
  equal the CPU path's, including the exact halves two averaged samples summing to 255 produce (15.5 in a 5-bit
  field, 0.5 in alpha) which a blit's float-to-unorm conversion would round however its driver does.
- The image is R16_UINT and holds each texel as an A1R5G5B5 word (red in bits 10-14), the word a k_1_5_5_5
  texture's image holds after its upload conversion (`kSwapRedBlue1555`). At a resolution scale above 1 the pass
  reads one host texel of each guest texel (the first of its scale x scale, as the CPU path reads its read-back) and
  writes that value to every host texel of the guest texel; the scaled write-back's blit is NEAREST for it (an
  integer image takes no linear filter).
- Write-back: `WriteBackTiled` and `WriteBackTiledReference` take 2-byte elements (`WriteBackShorts`: 8 at a time
  from an x multiple of 8, one 16-byte shuffle, else pairs, else one). `WriteBack::exchange_5_bit_fields` exchanges
  bits 0-4 and 10-14 back to k_1_5_5_5 order; the byte order is the CPU path's for 16-bit texels: 8-in-16 on each,
  8-in-32 and 16-in-32 on each pair from an even x (a texel without its pair as it is), the others none. No
  allocation (the completion thread runs it). A small resolve (<= 256 KB: all of Fable II's) queues its write-back
  in the batch like the other GPU formats: no wait at the resolve.
- Textures: a k_1_5_5_5 texture now takes a GPU source whose image is R16_UINT (`TextureCache::View`'s source search
  accepted only conversion-free formats before), copied with vkCmdCopyImage into its A1R5G5B5 image (the two formats
  are size-compatible; never sampled in place, the formats differ). Without that, the texture read guest memory and
  the before-read hook would Flush and wait for the write-back's batch: the wait would have moved from the resolve
  to the draw sampling it. The source search's estimate of a source's bytes counts 2 for R16_UINT (it counted 4).
- `ResolveElementBytes(R16_UINT) = 2` (watch ranges, trims, joins, write-back sizes).
- Stats: `resolves_1555_on_gpu`; `VulkanRenderer::Converts1555OnGpu()` for tests.

## Tests

CPU only (run here):

- `gfx_resolve_cpu_tests`, new `GpuPath1555`: the compute pass transcribed in C++ (`Pass1555`, the shader's order of
  operations), its words written back through `WriteBackTiled` (2-byte, fields exchanged, the destination's byte
  order), against `CpuResolveToGuest` byte for byte over guest memory: every pair of bytes in each component through
  two averaged samples (256x256, so every sum of 255 is hit) at biases -1, 0, 1, every byte order, swap on and off;
  then 1,500 random resolves (1, 2, 4 samples, one taken or averaged, scale 1 and 2, biases -6..6, swaps, 8 byte
  orders, widths 1-320 at x multiples of 8, pitches as wide or wider, destinations past the end of memory).
- `gfx_write_back_tests`: 2-byte elements (fields exchanged or not) in the random rectangles and the memory-end
  sweep, `WriteBackTiled` against `WriteBackTiledReference` (one TiledOffset2D an element).

Results: see "Results" below.

GPU (written, not run):

- `gfx_render_tests`, "k_1_5_5_5 resolves on the GPU against the CPU path": like G7's k_8 one, the same draw
  resolved once with `SetCpuResolves(true)` and once on the GPU, the tiled destination compared byte for byte (plus
  the 4 KB a 2-byte tiling reaches past its rows). 48 cases: 1x, 2x averaged, 2x sample 1; 64x64 into pitch 64 and
  48x40 into pitch 160; swap on and off; byte orders 0, 1, 2 (bias -1), 3 (bias 1). The target holds 8x8 blocks
  whose four components all vary (alpha across 127/128), then, scissored to each block, the target's lower-left
  triangle in that block's complement colour, so at 2x the pixels the triangle's edge crosses (blocks on the
  target's diagonal) average two samples summing to 255. Expects every case on the GPU when the device converts
  k_1_5_5_5 there, and 0 bytes different.
- Same block, "a k_1_5_5_5 texture over a GPU k_1_5_5_5 resolve": one 64x64 resolve (8-in-16, swapped) whose
  write-back is not forced, then `TextureCache::View` of a k_1_5_5_5 fetch at its destination: expects one GPU copy
  (from the R16_UINT image), no source miss, no `resolve_read_waits` and no texture upload. This is the check that
  the wait is gone rather than moved to the sampling draw.
- Expectations recounted, not run (derived from the conditions):
  - "resolves to k_8, k_1_5_5_5, k_2_10_10_10 and k_16_16_16_16": it checked `converted == scenarios` (all on the
    CPU). Since G7 its 6 k_8 scenarios without the swap or a bias go to the GPU (G7 left the check), and now its 48
    k_1_5_5_5 ones (2 byte orders x 3 sample choices x 2 biases x 2 swaps x 2 contents) do too. It now checks
    `converted + on_gpu == scenarios` and `on_gpu == 6 + 48` (6 without R16_UINT storage).
  - The suite's resolve total: 405 + G7's 12 (k_8 GPU vs CPU, which G7 did not add) + this test's 96 + the one
    under the texture = 514; texture uploads stay 19 (20 on a device without R16_UINT storage images).

## To run when the GPUs are free

    . F:\Crackdown\tools\machine-lock.ps1
    Invoke-WithMachineLock -Lane AB -Name 'c2 gpu suite' -ScriptBlock {
      powershell -NoProfile -ExecutionPolicy Bypass -File F:\Any360\any360-fn-c2\layer\sys\test.ps1 `
        -Gpus NVIDIA,Radeon -Nasm 'F:\Crackdown\tools\nasm\nasm-2.16.03\nasm.exe' }

Only the renderer test, the way `test.ps1`'s validation pass runs it (the GPU as the first argument, a substring of
the device name; any `Validation Error` line fails it), once a GPU:

    $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'
    $env:VK_LAYER_VALIDATE_SYNC = '1'; $env:VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC = '1'
    F:\Any360\any360-fn-c2\out\sys\gfx\gfx_render_tests.exe NVIDIA 2>&1 | Select-String 'k_1_5_5_5|Validation Error|failing|\.cpp:'
    F:\Any360\any360-fn-c2\out\sys\gfx\gfx_render_tests.exe Radeon 2>&1 | Select-String 'k_1_5_5_5|Validation Error|failing|\.cpp:'

Then, for the waits in game (Ports handler): a Fable II run whose resolve report shows the k_1_5_5_5 resolves on
the GPU and four fewer renderer waits a frame.

## Not verified

- Nothing here ran on a GPU: the compute pass (modes 5 and 6) has never executed, the R16_UINT format features
  (`storage_1555_`) are assumed present on the NVIDIA and Radeon test GPUs and the Deck, the GPU-vs-CPU test and the
  recounted expectations (`on_gpu == 54`, `resolves == 514`, `texture_uploads == 19`) have not run, and the validation layer has not seen
  the new image usage, the 48-byte push range, the integer NEAREST blit or the R16_UINT -> A1R5G5B5 copy.
- The pass's SPIR-V was checked with `spirv-val` (Vulkan SDK 1.4.363) only (see Results), not compiled by a driver.
- The texture side: the texture-over-resolve check (one copy, no miss, no wait, no upload) has not run, and no test
  compares the copied texture's texels (the R16_UINT -> A1R5G5B5 copy is a raw 16-bit copy of the words the upload
  conversion produces, by construction only). Until it runs or a Fable II run shows it, that the wait is gone rather
  than moved to the draw sampling the texture is unproven.
- Byte-exactness rests on the GPU recovering each byte from the fetched unorm value (an error under half a step) and
  on correctly rounded OpFMul/OpFAdd with NoContraction honoured by the driver; the CPU side is built without FMA
  (x86-64 baseline), so its expression is not contracted either.
- Not timed: the CPU cost moves from the conversion (C1's CpuResolveToGuest) to the write-back's 2-byte path on the
  completion thread; the renderer thread's win is the four Flush + WaitIdle + submit-and-wait a frame, to be measured
  in Fable II.

## Results

Build (`test.ps1 -BuildOnly`, lot C, 4 jobs): built, every test program runs in the suite; no warning in the changed lines (the log's `renderer.cpp:1221` and `write_back.cpp:442` warnings are in lines this change did not touch).

    gfx_resolve_cpu_tests:  random resolves: 2500, 0 differ
                            k_1_5_5_5 GPU path model against the CPU path: 1524 resolves, 0 differ
                            40 checks, 0 failures
    gfx_write_back_tests:   3492 checks, 0 failing

Mutation check: `WriteBackShorts` writing its 8-texel groups without the byte-order shuffle made
`gfx_resolve_cpu_tests` report 558 of 1524 resolves different and `gfx_write_back_tests` 287 failing checks
(reverted, rebuilt, both pass as above).

SPIR-V: the pass's seven modes dumped from `BuildFixed16ResolveShader` (scratch program linked against the built
library) all pass `spirv-val --target-env vulkan1.3`; modes 5 and 6 declare the dest image `R16ui`, the push block's
member 7 at offset 44, and every FMul/FAdd of the conversion NoContraction.

Not run (GPUs reserved): `gfx_render_tests` and the rest of the GPU suite, any bench, gfx_replay, any game.
