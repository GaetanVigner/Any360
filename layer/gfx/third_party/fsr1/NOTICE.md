# AMD FidelityFX Super Resolution 1 (vendored)

`ffx_a.h` and `ffx_fsr1.h`, unchanged, from AMD's FidelityFX-FSR repository
(https://github.com/GPUOpen-Effects/FidelityFX-FSR, `ffx-fsr/`, branch master, fetched 2026-12-10), under the MIT
licence in `LICENSE.txt` (copyright 2021 Advanced Micro Devices, Inc.).

They are included by `layer/gfx/src/vulkan/shaders/fsr1_easu.comp` and `fsr1_rcas.comp`, compiled to SPIR-V by
`tools/fsr1_shaders.py` into `layer/gfx/src/vulkan/fsr1_shaders.h` (the build does not compile GLSL).
