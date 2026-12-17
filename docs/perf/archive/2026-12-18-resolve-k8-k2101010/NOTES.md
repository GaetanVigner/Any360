# Resolves to k_8 and k_2_10_10_10 from 8-bit and half-float targets (2026-12-18)

## The bug

The renderer refused (left undrawn) a resolve of a k_8_8_8_8 target to a k_8 texture, and of a half-float target
(k_16_16_16_16_FLOAT, k_2_10_10_10_FLOAT and its AS_16_16_16_16 form, held as R16G16B16A16_SFLOAT) to a
k_2_10_10_10 texture, with or without an exponent bias. Forza Motorsport 2's race uses both every frame: its
luminance chain (256x256 and 32x32 to k_8) and its HDR scene (1280x512 and 1280x208, the two screen tiles, to
k_2_10_10_10, read back as k_2_10_10_10_AS_16_16_16_16). The race drew its HUD over a black screen.

## The fix

On the renderer's CPU resolve path, as the reference's resolve shaders do it (`resolve_full_8bpp_cs`,
`resolve_full_32bpp_cs`, decompiled from their SPIR-V with spirv-cross): the selected samples decoded to floats and
summed, times 2^bias / samples, red and blue swapped when the destination asks; then clamped to 0...1 and rounded
(`x * 255 + 0.5`, `x * (1023, 1023, 1023, 3) + 0.5`): k_8 the first component (the reference takes bits 16-23, the
blue, with the swap), k_2_10_10_10 red in bits 0-9, alpha in 30-31, then the destination's endian swap.

## Test

`gfx_render_tests` (ctest-fix.txt): an 8_8_8_8 target to k_8, k_16_16_16_16_FLOAT and k_2_10_10_10_FLOAT_AS_16_16_16_16
targets to k_2_10_10_10; 1x, 2x MSAA averaged and one sample; biases -6 and 0; with and without the swap; pixel
positions and a constant colour over 1, under 0 and between: 72 resolves, 589824 values against the reference's
formula from the target's own samples. Before: all 72 refused, every value wrong.

## Cost

These resolves are read back on the CPU (a flush and a wait each). Forza Motorsport 2's race runs at about 16 frames a
second with them (60 in its menus): the HDR scene's two tiles go through this path every frame. Keeping them on the
GPU (a conversion pass as Fixed16OnGpu does for k_16_16_16_16) is the next step for the title.
