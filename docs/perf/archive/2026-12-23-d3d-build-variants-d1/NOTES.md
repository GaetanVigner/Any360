# D3D natives on other builds of the runtime (D1, items 1 to 3)

What differs between two builds of the XDK's D3D runtime (a field's offset, a dirty bit's word and place) is read from
the title's own code by `tools/d3d_layout_map.py` into its `D3dLayout`. A native that needs a value the code does not
prove declines before its first write; none uses Crackdown's in its place.

## The dirty groups

The runtime's flush uploads one run of registers for each contiguous group of dirty bits. Between builds a group moves
whole, to another 64-bit word or other bits, so the layout holds the word and top bit of 11 groups
(`dirty_word`, `dirty_top`) and a native names what it marks once, with the reference's bits.

Burnout Paradise, Black Ops, Fable II, Far Cry 3, Forza 2, GTA IV, Mirror's Edge, The Simpsons Game, Split/Second and
SvR 2009 have every group where Crackdown has it. Sonic '06 and Test Drive Unlimited share an older runtime, and NFS
Most Wanted has one of its own.

## Every setter whose dirty bits differ

What each setter ORs into the device (word offset and mask). "not read": the title's code does not prove a group the
setter needs, and the native declines.

| Setter | Crackdown and the newer builds | sonic06, tdu | nfsmw |
| --- | --- | --- | --- |
| Blend fields, AlphaBlendEnable, SeparateAlphaBlendEnable | +16 0x407 | the same | **+40 0x101C000000** |
| ViewportEnable | +16 0xA0 | the same | **+40 0x280000000** |
| DepthBias | +16 0x40, +32 0x140000000000 | the same | **+40 0x100000000, +48 0x1400000** |
| SlopeScaleDepthBias | +16 0x40, +32 0x280000000000 | the same | **+40 0x100000000, +48 0x2800000** |
| CullMode, FillMode, MultiSampleAntiAlias, PrimitiveResetEnable | +16 0x40 | the same | **+40 0x100000000** |
| AlphaFunc, AlphaToMaskEnable, AlphaToMaskOffsets | +16 0x200 | the same | **+40 0x800000000** |
| ZWriteEnable, StencilFunc, StencilPass, CCW_StencilFunc, CCW_StencilPass | +16 0x800 | the same | **+40 0x2000000000** |
| HiZ control bits | +16 0x100 | the same | **+40 0x400000000** |
| AlphaTestEnable | +16 0x40200 | **+16 0x4000000000200** | not read: declined |
| ZEnable, ZFunc, TwoSidedStencilMode, StencilFail, StencilZFail and the CCW ones | +16 0x20800 | **+16 0x2000000000800** | not read: declined |
| BlendFactor | +16 0x1E00000000 | **+24 0x3C000** | **+40 0x780000000000000** |
| ClipPlaneEnable | +16 0x100000000080 | **+16 0x80, +24 0x2000000** | **+32 0x10000, +40 0x200000000** |
| StencilRef, StencilMask, StencilWriteMask | +16 0x10000000 | **+24 0x200** | **+40 0x4000000000000** |
| CCW_StencilRef, Mask, WriteMask | +16 0x20000000 | **+24 0x400** | **+40 0x8000000000000** |
| Wrap0-15 | +16 0x2000 | **+16 0x200000000000** | **+40 0x8000000000** |
| PrimitiveResetIndex | +16 0x4000000000 | **+24 0x80000** | **+40 0x1000000000000000** |
| SetIndices, SetVertexShader | +16 0x80000 | **+16 0x8000000000000** | not read: declined |
| SetPixelShader | +16 0x120000 | **+16 0x12000000000000** | not read: declined |
| SetClipPlane (plane 0) | +32 0x40000000000000 | the same | not read: declined |
| sampler states, border color, SetTexture (stage 0) | +24 0x80000000 | **+16 0x80000000000** | **+32 0x8000000000000000** |
| SetStreamSource (stream 0: its own fetch bit) | +16 0x80000, +24 0x80000000 | **+16 0x8080000000000** | not read: declined |
| bool and integer constants | +32 0x100000000000000 | not read: declined | not read: declined |
| SetViewport | +16 0x7E00000 | **+24 0xFC** | **+40 0x1F80000000000** |
| SetRenderTarget (target 0) | +16 0x100002000000000 | **+24 0x2000040000** | **+32 0x10000000, +40 0x800000000000000** |
| SetDepthStencilSurface | +16 0x80000000020900 | **+16 0x2000000000900, +24 0x1000000000** | not read: declined |
| surface info (pitch, MSAA) | +16 0x200000000000000, +32 0x1000000000 | **+24 0x4000000000, +32 0x1000000000** | **+32 0x20000000, +48 0x4000000000000000** |
| BeginVizQuery, EndVizQuery | +24 0x800000000 | **+24 0x10000000000** | **+40 0x40** |

PrimitiveResetIndex in NFS Most Wanted is 8258C910, first taken for a form of SetIndices: it stores +11544 and marks
bit 60 of +40, the bit its flush uploads register 0x2103 for.

Bound in a port with the wrong bits before this step: Sonic '06's BlendFactor (82541960) and BorderColor (82543308),
unbound since by the port. Every setter Test Drive Unlimited binds is in a row marked "the same". NFS Most Wanted binds
no setter. No port of a newer build is concerned.

## A title's old d3d_layout.h

A header made before this step has no dirty groups, and lacks the fields added since, which silently kept Crackdown's
value. Built with this version and not made again, the title runs its own code in place of every native on the D3D
device, and its log has this line once:

    Any360 D3D: this title was built with an old src/d3d_layout.h, without its runtime's dirty bits: ...

From the Any360 checkout, for each port that has the header:

    python tools/d3d_layout_header.py codbo --out "F:/COD BO/CoDBoRewrite/src/d3d_layout.h"
    python tools/d3d_layout_header.py fable2 --out F:/Fable2/Fable2Rewrite/src/d3d_layout.h
    python tools/d3d_layout_header.py gta4 --out F:/GTA4/GTA4Rewrite/src/d3d_layout.h
    python tools/d3d_layout_header.py mirrorsedge --out F:/Mirrorsedge/MirrorsEdgeRewrite/src/d3d_layout.h
    python tools/d3d_layout_header.py sonic06 --out F:/Sonic/SonicTheHedgehogRewrite/src/d3d_layout.h
    python tools/d3d_layout_header.py tdu --out F:/TDU/TDURewrite/src/d3d_layout.h
    python tools/d3d_layout_header.py burnoutparadise --out F:/BurnoutParadise/BurnoutParadiseRewrite/src/d3d_layout.h

Far Cry 3 and Forza 2 have no `titles/<title>/d3d_layout.json` in Any360: it is made first (their generated code must
be on the machine; under 20 s each), then the header:

    python -I tools/d3d_layout_map.py farcry3 --out titles/farcry3/d3d_layout.json
    python tools/d3d_layout_header.py farcry3 --out F:/FarCry3/FarCry3Rewrite/src/d3d_layout.h
    python -I tools/d3d_layout_map.py forza2 --out titles/forza2/d3d_layout.json
    python tools/d3d_layout_header.py forza2 --out F:/Forza2/Forza2Rewrite/src/d3d_layout.h

Sonic '06's `state_busy` was Crackdown's 40 in its old header, which its code does not prove: it is unread now.

## Recognition with the dirty groups compared

`tools/native_recognise.py` compares what a setter marks, by group, with its reference. Rerun over the 14 titles against
the tool before it, with the names now on main: no title function gets another name, and none loses its match. Five
functions go from "differs" to "layout" (the same code with moved fields), their fields being in the layouts now:

- D3D_AddCallsToPrimaryBuffer: GTA IV 829D7828 and The Simpsons Game 82456E68, each other's reference;
- D3D_GpuTimestamp: The Simpsons Game 824618F8 and Crackdown 826C8488, each other's reference;
- D3D_BlockUntilIdle: Test Drive Unlimited 82680AF8.

Sonic '06's reset index setter (825429F0) had been called an exact SetIndices because Test Drive Unlimited's 82666F70
was misnamed SetIndices; both names were corrected on main before this rerun. With the old names the tool now reports
the conflict: `D3DDevice_SetIndices: tdu 0x82666F70 marks vgt:0x20000; the others shader:0x4`.

Same function, other marks in some titles (printed as `variant`, no name changed): SetRenderTarget in The Simpsons Game
(8243D230, also 0x100000 of +16 for some formats), the occlusion query's begin and end there (82464268, not 0x2000 of the
filter group), and BeginVertices in Crackdown and Forza 2 (also the first stage's bit).

## What stays hard-coded

- `d3d_draw.h` (the flush, SetBeginStride, ClearRects, Clear, Resolve, BeginTiling, FlushOverlayState and the draws)
  tests and marks the reference's dirty bits in its own code. Each declines when a group is elsewhere
  (`D3dReferenceDirty`), so on Sonic '06, Test Drive Unlimited and NFS Most Wanted the title's code runs. A *field* one
  of these reads that the layout leaves unread is not declined one by one: open.
- The shader object's own offsets (+872, +896, +904 of a vertex shader and the like) and the stack places the natives
  write as the runtime does (r1 + 28, r1 + 48, r1 - 48; frames of 112, 128 and 176 bytes): not in the layout.
- `d3d_reference.h`: the reference's literals, used by the tests only.

## The cost on the title's path

`OnDevice` (`d3d_state.h`) runs a setter. `variant` follows `device_bytes` in the layout and the range check on the
device reads both as one 64-bit value: the reference's layout (variant 0) costs the check the setters had before, any
other layout falls past the range to the path that checks its fields and groups. The natives are force-inlined in the
bound call: with two bodies each the compiler had stopped doing it, which cost 1 ns a call.

## Bench

`host_d3d_limit_bench[_<title>] <image> all 9`, before (bc5b1bed, main, with this branch's build of the bench for Sonic '06 and Test Drive Unlimited) and after, one
after the other in the same run on lot R, 2026-12-23, no game running, other builds on the machine; the lower of two
runs. A third run stopped at the bench's 60 s wall-clock limit on a row (the machine was short of memory) and is not
used. ns a call; every row 0 B and 0 allocations before and after. The logs are beside this file.

| Title | Rows in both | After / before, median | Largest | Bound rows slower than the title's code |
| --- | --- | --- | --- | --- |
| Crackdown | 136 | 0.998 | 1.12 | 0 (before: 1) |
| Fable II | 43 | 1.018 | 1.22 | 2 (before: 0) |
| Sonic '06 | 2 (21 after) | 1.10 | 1.11 | 1 |
| Test Drive Unlimited | 1 (58 after) | 1.09 | 1.09 | 6 |

- Crackdown, slower than before by more than 0.1 ns: ClipPlaneEnable 2.59 -> 2.89 (title 4.77), blend alpha destination
  2.73 -> 3.00 (3.06), ZEnable 2.77 -> 2.91 (5.09), HiZControlBit5's getter 2.09 -> 2.27, BlendOpAlpha's getter 2.11 ->
  2.28, Wrap3's getter 2.15 -> 2.27, pixel int constants 9.92 -> 10.63 (17.52), pixel bool constants 46.86 -> 48.86
  (159).
- Fable II's one-field setters pay the check of their field: 2.3-2.5 -> 2.7-2.9. Slower than the title's code:
  SetIndices 2.71 against 2.61, CCW_StencilPass 2.92 against 2.86.
- Sonic '06: PrimitiveResetIndex 2.85 against 2.62. The other bound setters whose bits moved are faster than the title's:
  SetIndices 2.86 against 2.98, BlendFactor 5.39 against 9.32, BorderColor 3.54 against 3.61, anisotropy 4.28 against
  5.05.
- Test Drive Unlimited: PrimitiveResetIndex 3.03 against 2.70, HiZControlByte1 2.98 against 2.70, FillMode 3.13 against
  2.93, CCW_StencilPass 2.91 against 2.81, StencilPass 3.12 against 3.06, AlphaToMaskOffsets 3.11 against 3.06.

Open: these nine are under 1x. A port can leave them unbound. What is left is the check of the field and of its group,
which a plan made once in `SetD3dLayout` (as EndVertices has) would take out of the call.
