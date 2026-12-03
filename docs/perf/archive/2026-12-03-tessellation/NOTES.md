# Tessellation in any360::gfx (2026-12-03)

Charts before: GPU 284/323 native (origin/main 06fba60). After: GPU 285/323 (`render features:tessellation`).

## What was followed

The reference's primitive processor (`src/graphics/primitive_processor.cpp`, the tessellation switch) for which
primitive type and tess_mode pairs are drawn and how (domain shader variant, control points a patch), and its Vulkan
pipeline cache (`src/graphics/vulkan/pipeline_cache.cpp`: the helper vertex shaders, the control shader's levels and
edge order, the patch-list topology) and command processor (`VGT_HOS_MIN/MAX_TESS_LEVEL` + 1). The reference compiles
its helper stages from GLSL at run time with glslang; Any360 builds them with the vendored SPIR-V builder like its
other small shaders (`layer/gfx/src/vulkan/tess_shader.cpp`), no compiler at run time.

## Decisions

- Adaptive edge factors are bit-cast, not converted. The reference's adaptive vertex shader does `float(value) + 1.0`
  on the index, a numeric conversion of the float's bits (4.0 = 0x40800000 would be ~1.08e9, then clamped to the
  maximum), while its own primitive processor requires the index buffer to hold 32-bit floating-point edge factors.
  Any360 reinterprets the bits. The cases with a top edge factor 1 would draw the full curve under the conversion.
- The index buffer reaches the helper vertex shader in host order (Any360 swaps DMA indices when it copies them), so
  the helper swaps nothing; the reference swaps in the shader by `vertex_index_endian`.
- The translated evaluation stage reads the view index (the vendored translator called `AddViewIndexInput` only for the
  plain vertex stage): a 2x pass drawn as views puts each view at its own sample offset, checked against the plain draw.
- Draws that cannot be drawn right fail with their reason: no tessellation shaders, a 2x pass as views without
  `multiviewTessellationShader`, adaptive without 32-bit DMA indices or `fullDrawIndexUint32`, line patches and the
  pairs the reference refuses.
- Tessellated pipelines are not recorded as warm-up recipes (a recipe holds a vertex and a pixel shader only); the
  draw's vertices are not run on the CPU for its extent (the guest shader is a domain shader there).

## Not done

- No benchmark: no title in the benches draws tessellation, so there is no original draw to time against. The helper
  stages add a vertex and a control shader invocation per index and per patch; nothing allocates per draw (the helper
  modules are made once).
- Not tested: discrete triangle/quad patches (only continuous and adaptive), immediate indices with tessellation.

## Results

`gfx_render_tests` "tessellation:*", 15 cases, pixels checked, the same counts on the NVIDIA GeForce RTX 5070 Ti and
the AMD Radeon iGPU; `test.ps1 -Gpus NVIDIA,Radeon` green, 0 validation messages on both.
