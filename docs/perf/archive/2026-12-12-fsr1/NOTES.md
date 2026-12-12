# FSR 1 at present (U0 of docs/UPSCALING_RTX.md)

Branch `fsr-impl`, on the study branch `fsr1-study` rebased on origin/main. Not on main: the in-game comparison
against native rendering decides.

## What it is

AMD FidelityFX FSR 1 (EASU upsampling then RCAS sharpening, MIT, `layer/gfx/third_party/fsr1` vendored unchanged) in
place of the linear blit when the window is larger than the frame, for GPU frames (after the gamma pass) and CPU
frames (front buffers read back from guest memory) alike. Linear stays the default.

- Option: `GraphicsOptions::upscale` (`kLinear`, `kFsr1`) and `GraphicsOptions::fsr_sharpness` (stops, 0.2 by
  default), `ANY360_REXGLUE_UPSCALE`; the settings `--any360_upscale=linear|fsr1` and `--any360_fsr_sharpness=<stops>`
  for every title; `ANY360_UPSCALE` and `ANY360_FSR_SHARPNESS` over all of them
  (`VulkanRenderer::UpscaleFromEnvironment`). The binding logs "frames scaled to the window with FSR 1 (sharpness
  ...)" when it is on.
- CPU frames: under FSR, `PresentingRenderer::Swap` presents them through `RecordFrameBlit` like GPU frames: their
  pixels (already through the gamma ramp) are copied into the gamma frame's image, which FSR then reads. Without FSR
  they still go through `Presenter::Present(rgba)`, unchanged. Running FSR inside the presenter instead would have
  needed a second copy of the pipelines and images; the renderer already owns both and keeps four gamma frames in
  flight against the presenter's three.
- Constants: `Fsr1Setup` calls AMD's own `FsrEasuCon` and `FsrRcasCon` (`ffx_a.h` / `ffx_fsr1.h` built for the CPU,
  `src/vulkan/fsr1_setup.cpp`) instead of the study's C++ port of them. The port computed `in / out` where AMD
  computes `in * (1 / out)`, which can differ in the last bit.
- Under FSR the gamma image is exactly the frame's size (recreated, after a device wait, when the frame's size
  changes): EASU's gathers clamp at the image's edge, so a larger image left over from a larger frame would feed the
  stale pixels past the frame into the frame's last rows and columns. The linear path keeps the image when it is
  large enough.

## Shader change found by the reference model: RCAS reads clamped to the image

RCAS reads its 3x3 cross with `texelFetch`. At the image's edges AMD's sample reads outside the image, which Vulkan
leaves undefined; NVIDIA's driver returns 0 there. The output's first and last rows and columns were darkened: the
model (edge pixels repeated) differed by up to 33 of 255 at (0, 0) on noise. `FsrRcasLoadF` now clamps the position
to the image (`fsr1_rcas.comp`), the only difference from AMD's sample; the vendored headers are unchanged.

## The reference model and its tests

`layer/gfx/tests/fsr1_reference.h`: `FsrEasuF` and `FsrRcasF` (32-bit paths) in C++, operation for operation, with the
same approximations (`APrxLoRcpF1`, `APrxLoRsqF1`, `APrxMedRcpF1`), the gathers of a clamp-to-edge image, the clamped
fetches and an RGBA8 store between and after the passes. Two choices make it match the GPUs:

- min / max are `fmin` / `fmax`: RCAS computes `0 * inf` (a black channel: `min(mn4, e) * (1 / (4 * mx4))` with
  `mx4 = 0`), a NaN, and both drivers' min and max return the other operand. With `std::min` / `std::max` the model
  was up to 30 off on edges and noise. GLSL leaves this undefined: RADV or ANV may differ on those pixels.
- The tap position (`pp = ip * con0.xy + con0.zw`) and the gather positions are fused multiply-adds. With a multiply
  then an add, `pp` came out one ulp away (1120.50012 against 1120.5 at 1920 / 1280 scale) and EASU's weights on noise
  amplified it to 28 of 255 on 1 % of the pixels on both GPUs; with `fma`, 1.

Tolerances (`gfx_fsr_tests`): each pass on the same input as its model, 1 of 255 a channel (float rounding across a
rounding boundary). Chained, 7: RCAS weighs its centre by up to `1 / (1 - 4 * 0.1875) = 4` and each of its four
neighbours by up to `0.1875 * 4 = 0.75`, so one EASU pixel off by 1 moves RCAS's output by up to `4 + 4 * 0.75 = 7`.

`gfx_fsr_tests` (registered with the suite, and under the validation layer on every GPU of `-Gpus`): `Fsr1Setup`'s
layout against `FsrEasuCon` / `FsrRcasCon` at 7 sizes; edges, gradients and noise at 64x64 -> 128x128 (2x),
64x64 -> 96x96 (1.5x) and 1280x720 -> 1920x1080, sharpness 0 and 0.2: EASU against the model's EASU, RCAS run on the
model's EASU output against the model's RCAS, and the GPU chain against the model chain. Largest differences:

| GPU | EASU | RCAS | chained |
|---|---|---|---|
| NVIDIA GeForce RTX 5070 Ti | 1 | 1 | 5 |
| AMD Radeon(TM) Graphics (iGPU) | 1 | 1 | 6 |

(`gfx_fsr_tests_nvidia.txt`, `gfx_fsr_tests_radeon.txt`: every case with its pixel counts.)

`gfx_render_tests`, through the renderer (`RecordFrameBlit`): the GPU frame 64x64 -> 128x128 and -> 96x96 within 7
of the model (measured 1 on NVIDIA, 0 on Radeon); the CPU frame (the swizzled front buffer read on the CPU) copied 1:1
into a window its size, every pixel equal, and through FSR 1 into 128x128 within 7 of the model (1 and 0). The
study's property checks stay (quadrant interiors, edges sharper than the linear blit).

`host_rexglue_tests`: `GraphicsOptions::upscale = kFsr1`, `fsr_sharpness = 0.5` reach the renderer (its log line).

## Benchmark: gfx_fsr_bench

A 1280x720 RGBA8 frame (checker, ramp, sine) to each output: the linear `vkCmdBlitImage` against EASU + RCAS + the
1:1 blit the renderer records, each frame a submission of its own with its own timestamps, 300 frames after 5 of
warm-up, medians (means beside them). Cores 8-13. A second run with the committed bench (`*_run2.txt`, timestamps
read without waiting) is within 0.02 ms of this one on every row.

| Output | NVIDIA linear ms | NVIDIA FSR 1 ms | extra | Radeon linear ms | Radeon FSR 1 ms | extra | FSR images MB |
|---|---|---|---|---|---|---|---|
| 1280x800 | 0.009 | 0.047 | +0.038 | 0.131 | 1.841 | +1.710 | 7.8 |
| 1920x1080 | 0.018 | 0.084 | +0.066 | 0.239 | 3.723 | +3.484 | 15.8 |
| 2560x1440 | 0.031 | 0.139 | +0.108 | 0.405 | 6.620 | +6.215 | 28.1 |
| 3840x2160 | 0.057 | 0.290 | +0.233 | 0.858 | 14.869 | +14.011 | 63.3 |

The FSR passes apart (medians, ms): EASU / RCAS / 1:1 blit

| Output | NVIDIA | Radeon |
|---|---|---|
| 1280x800 | 0.026 / 0.010 / 0.010 | 1.379 / 0.327 / 0.134 |
| 1920x1080 | 0.049 / 0.016 / 0.019 | 2.792 / 0.663 / 0.266 |
| 2560x1440 | 0.084 / 0.025 / 0.031 | 4.967 / 1.177 / 0.475 |
| 3840x2160 | 0.184 / 0.047 / 0.056 | 11.167 / 2.652 / 1.046 |

Memory: FSR's two images, device-local, `2 x width x height x 4` bytes at the window's size (made at the first FSR
frame, remade when the window's size changes). CPU frames under FSR add one host-visible upload buffer a gamma frame,
`4 x frame bytes` (14.1 MB at 1280x720), made at the first such frame; the presenter's own staging buffer stays for
frames without FSR. No host allocation a frame: a frame's FSR is two descriptor-set writes, push constants and two
dispatches.

The method changed from the study's (every frame of a case in one command buffer); the numbers did not: FSR 1 within
0.005 ms of the study's NVIDIA table, and within 0.007 ms of the Radeon run with the study's method up to 1440p
(`gfx_fsr_bench_radeon_study_hang.txt`).

### Why the study's bench hung on the Radeon

All 300 frames of a case went into one submission. At 4K that is about 300 x (0.95 + 14.8) ms = 4.7 s of GPU work
on the iGPU, past Windows' GPU watchdog (TDR, 2 s by default): the engine was reset during it (LiveKernelEvent 141,
video engine timeout, with an AMD_WATCHDOG report, in the Application log; nothing in the System log). The
submission's fence signalled after 3.4 s and `Device::Submit` returned true, but the device was lost: the next
submission failed, and the case's last timestamp was never written, so `vkGetQueryPoolResults(..., WAIT_BIT)`
waited forever (`gfx_fsr_bench_radeon_study_hang.txt`: the study's bench rebuilt with a line after each step, run
twice, each run one TDR). The 1440p case, 2.1 s in one submission, passed. The study's report of no output at all
was not reproduced: with its output redirected to a file, the header and the first three rows were written.

The bench now submits one frame at a time (15 ms at most on the iGPU), reads each frame's timestamps without waiting
(`Device::Submit` has waited for the fence), and stops with a message when a submission fails or a timestamp is not
there.

## Not done / follow-ups

- Cost on the iGPU: FSR 1 at 1080p costs 3.5 ms more than the blit, EASU three quarters of it. AMD's packed FP16
  paths (`FSR_EASU_H`, `FSR_RCAS_H`) roughly halve the ALU work on RDNA; RCAS writing the swapchain image directly
  (where the surface allows storage use) would save the 1:1 blit (0.13-1.05 ms). Each needs the model and the
  tolerances extended.
- `fsr1_setup.cpp` and the CPU-compiled `ffx_a.h` are built on Windows (clang) only so far; the Linux build is not
  checked.
- The shaders run under NVIDIA's and AMD's Windows drivers only; RADV (Deck) and ANV (N100) are not checked (NaN
  semantics, above).
- The in-game comparison (quality and cost against native rendering) is another session's.

## Reproduce

    layer\sys\test.ps1 -Gpus NVIDIA,Radeon -Nasm <nasm.exe>          (gfx_fsr_tests, gfx_render_tests, host_rexglue_tests)
    out\sys\gfx\gfx_fsr_tests.exe [GPU]
    out\sys\gfx\gfx_fsr_bench.exe --gpu NVIDIA --frames 300
    out\sys\gfx\gfx_fsr_bench.exe --gpu Radeon --frames 300
