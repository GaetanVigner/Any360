# 2026-12-04: k_16_16_16_16 resolves to half-float and 8-bit textures, 3D mip levels

## Why

Split/Second's main menu (capture `ss_mainmenu.a360cap`, 10 swaps) drew its 3D background magenta, garbled and
repeated 2x2. `gfx_replay --features` gave, by reason (`replay_before.txt`):

- 203 resolves refused: "resolve from host format 92 to format 32 (not yet)" (k_16_16_16_16 target, held as
  R16G16B16A16_SNORM, to k_16_16_16_16_FLOAT: the HDR, bloom and luminance chain, 1280x672 down to 8x8);
- 189 draws refused: "texture 11: 3D texture mip levels (not yet)";
- 10 resolves refused: "resolve from host format 92 to format 6 (not yet)" (k_8_8_8_8 with the red/blue swap,
  1280x672).

## Change

See docs/GFX.md, "k_16_16_16_16 resolves to half-float and 8-bit textures, 3D mip levels, unstacked 2D".
The conversion is the reference's (`resolve_full_64bpp_cs` / `resolve_full_32bpp_cs`, decompiled from its SPIR-V
with spirv-cross): `max(word * 32/32767, -1)` a sample, the samples summed, times `2^bias / samples`, then
`packHalf2x16` or `uint(clamp(v, 0, 1) * 255 + 0.5)`, `.zyxw` when swapped. On the GPU it is the existing
k_16_16_16_16 compute pass in three more modes; the CPU path converts the same way for the cases the GPU path does not
take. 3D levels follow `texture_util::GetGuestTextureLayout` / `GetPackedMipOffset`.

## Results

Replay on the NVIDIA RTX 5070 Ti (`replay_before.txt`, `replay_after.txt`; one run each, the first one of each build,
pipeline creation included):

| | before | after |
|---|---|---|
| draws failed | 402 | 0 |
| draws made | 3364 | 3553 |
| resolves | 577 | 790 |
| "not yet" | 402 | 0 |
| renderer ms: draws / resolves | 2695.8 / 875.0 | 818.3 / 1189.7 |
| whole replay | 4642.8 ms | 4462.6 ms |

The resolve time grows with the 213 resolves now made (each a compute pass on the GPU, no read back but for the small
ones the CPU may read: 160x88 and smaller, written back from the image once the batch has run). The draw time is not
comparable: the before run spent 2374 ms creating pipelines, the after run 408 ms (warm pipeline cache).

The frame: swap 5 (swap 9's chunk is truncated in the capture), before | after, kept outside the repository (title
content): `splitsecond_mainmenu_before_after.png` in the session notes.

Tests (`gfx_render_tests-NVIDIA.log`, `gfx_render_tests-Radeon.log`, under the validation layer, 0 messages):
"k_16_16_16_16 resolves to k_16_16_16_16_FLOAT and k_8_8_8_8": 54 resolves, 0 of 589824 values differ from the
reference's formula, 36 converted on the GPU (of 36 expected there); shader opcodes 274 of 274 right, with
"3D texture mip levels (linear)" x3, "(tiled, packed)" x5 and "2D textures with a stack depth, not stacked".

Left: the 1280x672 stacked depth texture (2 layers) over a 1280x256 GPU depth resolve is still read from guest memory
(x39).
