# Coverage gaps: what could be made native, what cannot yet (2026-12-03)

Charts before: XDK 240/259 native, GPU 283/323 native (origin/main 0756079). After: XDK 242/259, GPU 284/323.
Rule: an item is native only with a source for its behaviour and a test against it.

## Done

- **k_DXT3A_AS_1_1_1_1** (texture format 61): the one non-native texture format the reference loads
  (`kLoadShaderIndexDXT3AAs1111ToARGB4` -> B4G4R4A4 on Vulkan, `...ToBGRA4` -> DXGI B4G4R4A4 on D3D12). Its
  load shaders' source is not in the SDK; the bit mapping was read from the compiled D3D12 shaders' disassembly
  (`texture_load_dxt3aas1111_{argb4,bgra4}_cs.h`): each 4-bit DXT3A value's bit n is expanded to a 4-bit field
  (0 or 15). Both variants agree once their formats are applied: red = bit 3, green = bit 2, blue = bit 1, alpha =
  bit 0. any360::gfx decodes the blocks to RGBA8 texels (0 or 255), beside the DXT3A and CTX1 decoders.
  gfx_render_tests: four scenarios, one bit each (0x8, 0x4, 0x2, 0x1: red, green, blue, alpha alone), exact; 265 of
  265 shader cases right on the RTX 5070 Ti and the Radeon, 0 validation messages on either.
- **Havok strlen / strcmp (loops of bytes)**: xdk::CrtStrlen / CrtStrcmp, models (`reference::Strlen/Strcmp`, read
  from the titles' code) and xdk_crt_tests existed, checked in Crackdown and Test Drive Unlimited before; now
  registered native. Bench (xdk_crt_bench.txt, cores 8-13, model -> native, ns a call; 0 bytes, 0 allocations:
  neither allocates):

  | length | strlen model | strlen native | speed | strcmp model | strcmp native | speed |
  |---|---|---|---|---|---|---|
  | 4 | 3.94 | 3.67 | 1.07x | 5.81 | 4.46 | 1.30x |
  | 16 | 14.66 | 4.52 | 3.24x | 15.25 | 15.15 | 1.01x |
  | 64 | 61.18 | 6.06 | 10.1x | 29.35 | 19.61 | 1.50x |
  | 256 | 183.17 | 15.59 | 11.7x | 26.88 | 16.08 | 1.67x |
  | 2048 | 1692.27 | 138.82 | 12.2x | 2001.82 | 1080.85 | 1.85x |

  Not bound in any title: Havok is middleware kept as it is; binding it is per-title fine-tuning (later).
  Gaps against the rules, disclosed: the table is the model against the native, not the original timed through the
  PowerPC ABI (that runs in game through the host wrappers, `xdk_natives.cpp` kStrlen/kStrcmp with
  `--any360_xdk_bench`, only once bound); no ctest runs them through the ABI end to end; and
  tools/perf_index.py reads no XDK library bench output (no CRT function is in docs/perf/FUNCTIONS.md).

## Open (an oracle exists, the work is not done)

- 17 Simpsons D3D entries (D3DDevice_Swap, D3D_KickOff, D3D_RingAlloc...): docs/D3D.md phase D7 (Simpsons' D3D
  layout and names, each function read against its likely Crackdown counterpart, in-game self-test in a Simpsons
  launch). CreateShaderA/B, CreateTexture, VertexBuffer Lock/Unlock and Begin/EndVizQuery have no native of that
  name in layer/sys/native.json.
- Tessellation: the reference handles it; any360::gfx has no tessellation pipeline yet.

## No source: cannot be made native yet
- 7 PM4 opcodes (MEM_WRITE_CNTR, COND_EXEC, EVENT_WRITE_CFL, DRAW_INDX_2_BIN, SET_STATE, SET_BIN_BASE_OFFSET,
  IM_STORE): no layout anywhere (docs/GFX.md 2026-11-05); the reference handles none.
- 22 texture formats (1-bit, _B, _A, 32-bit integer, _AS_8, MPEG, interlaced, 32_32_32_FLOAT, EDRAM): the
  reference handles none of them either (kLoadShaderIndexUnknown in its Vulkan and D3D12 caches; the EDRAM ones
  "not usable as a texture"); no texel layout source; 96-bit texels have no tiled layout (the untiler takes a
  power-of-two bytes-per-block log2).
- Primitive types kTriangleWithWFlags and the 2D ones (0x10-0x16): the reference refuses them; no source.
- Vertex format kUndefined: not a format.

## Proposal (not applied)

tools/gpu_units.py marks every non-PM4 enum member as handled by the reference. 30 of the purple squares (the 22
texture formats, kTriangleWithWFlags, the 2D primitives, kUndefined) are not handled by it: they should be red,
and kUndefined skipped like kNone.

## Grey on the chart (owner's decision, same day)

The 38 units no source defines are now a state of their own, `nosource` (tools/gpu_units.py `NO_SOURCE`, each with
its reason), drawn grey and left out of the GPU share: the chart reads 285/285 (tessellation landed in 43f9c53).
docs/ROADMAP.md and the title progress reports leave them out too. A unit listed there turns native as soon as
layer/gfx/native.json names it with its test.
