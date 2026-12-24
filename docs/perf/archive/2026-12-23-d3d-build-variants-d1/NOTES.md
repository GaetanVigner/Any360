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
    python tools/d3d_layout_header.py forza2 --out F:/Forza2/Forza2Rewrite/src/d3d_layout.h
    python tools/d3d_layout_header.py splitsecond --out F:/Split-Second/SplitSecondRewrite/src/d3d_layout.h
    python tools/d3d_layout_header.py svr2009 --out "F:/WWE SmackDown vs. Raw 2009/SvR2009Rewrite/src/d3d_layout.h"

The layouts of Forza 2, Split/Second and SvR 2009 came to main without the groups; the three were read again here. Every
group is where Crackdown has it, no value read before changed, and `float_constant_base` is read now in Split/Second and
SvR 2009 (+120 and +376, Crackdown +112 and +368).

Far Cry 3 has the header but no `titles/farcry3/d3d_layout.json` in Any360: it is made first (its generated code must be
on the machine; under 20 s), then the header. It was tried: every group is read.

    python -I tools/d3d_layout_map.py farcry3 --out titles/farcry3/d3d_layout.json
    python tools/d3d_layout_header.py farcry3 --out F:/FarCry3/FarCry3Rewrite/src/d3d_layout.h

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

## The layouts' second-reading rule

`tools/d3d_layout_map.py` keeps a field's value when every pairing with the reference gives it and nothing contradicts
it. Any other value (a minority of pairings, or one inferred from the fields around it) needs a second reading of the
title's code that gives the same: functions of the same instructions, the pairs `db/xdk.json` names, the flushes' own
uploads, or a hand reading in `titles/<title>/d3d_layout_read.json`. Without one the field is unread and its candidate is
kept under `unconfirmed`.

What it corrected: `fetch_constants` (The Simpsons Game 1172 and Split/Second 1024, now 1152) and `shader_flags` (the
byte SetVertexShader clears its bit of, one further in eight titles).

**Landing order: these layouts go to main in the same push as this step's code, never before.** With the old code an
older runtime's setter marks Crackdown's dirty bits, whatever the layout says.

`tools/d3d_setter_check.py` runs a title's setter and Crackdown's on the same random device, the title's offsets mapped
by its layout. It found fields the rule had dropped that bound setters use (GTA IV's and SvR 2009's alpha test, GTA IV's
stencil and clip plane words, Fable II's wrap word): read by hand since. It compares title code with title code, not
with the native.

## The natives against each title's own code

`host_d3d_limit_bench_<title> check` runs for twelve titles. `layer/host/rexglue/tests/d3d_title_rows.json` lists the
setters each port binds or is offered (502 functions in eleven titles); the check fails when one differs from the title's
code, or when the native takes none of its calls.

First run on 5b24a054, 2026-12-24, lot C: 484 of the 540 functions listed (the setters and the 38 below) proven, 0
different. The other 56:

- ApplyScissor, SetViewport and its float form in Burnout Paradise, Forza 2 and The Simpsons Game (9): the bench never set
  the packets function they call, so no title's were reached, Crackdown's included. It runs the title's own now.
- Black Ops' six stencil reference setters: the layout had lost the two words, which main only infers. Read in the setters
  themselves now (`titles/codbo/d3d_layout_read.json`). Mirror's Edge's three (SetTexture and the two filters:
  `texture_bound`, `texture_mip_ceiling`, `stage_lod_limit`) the same way.
- 41 getters (Forza 2 38, Test Drive Unlimited 3) whose bind runs the title's code on purpose: listed under `title_code`,
  where the check fails if one is bound, is not reached or differs.

Run on 1cde8b5b, 2026-12-24, lot C, after those fixes: 499 of the 540 proven, the 41 getters on the title's code, none left
unreached, 0 different, no write outside a native's list. The 27 targeted tests pass (`xdk_d3d_state_tests` run alone:
3,539,178 checks). A row's 60 s limit now counts the process's CPU time, so a suspended run cannot fail on it; a call that
blocks without using any is left to ctest's own limit.

### Functions that call others

`d3d_call_rows.inc` adds rows for functions whose code reaches further into the title's runtime, 38 title functions in
ten titles (`calls` in `d3d_title_rows.json`): AddRef, Release, VertexBuffer_Unlock, FlushCpuRange, SetPixelShader,
FlushFetchConstants, FlushWaitGroup and DrawVerticesUP. First run on 5b24a054, 2026-12-24, lot C: all 38 proven, 0
different.

- The handler run is the one a title binds (`...OrOriginal`, `D3dState<...>`).
- A callee that itself calls another function (the destroy, the kick, the slow upload, the release list's next block,
  BeginVertices) is a stand-in: it notes r1 and r3 (BeginVertices: r4 to r6 too) and leaves garbage in the volatile
  registers. Both sides must make the same calls. A leaf such as memcpy is the title's own code.
- Reference counts: 0, 1, 0x80000000, 0xFFFFFFFF, chains of parents up to ten, a null parent, a null resource. Release
  must reach the destroy. Unlock: every value of the lock field, lines locked or not, cached or not.
- The two flushes run against the title's PM4 as PM4 and as Any360's records (decoded to the same list), with the command
  buffer full now and then.
- AddRef, Release and the unlock also run from four threads on the same resources, two in the title's code, two in the
  native: no count lost, each resource destroyed once. The title's code runs there without the runtime's global lock.

Not covered by the mock:
- What the title's destroy, kick, slow upload, release block and BeginVertices do themselves.
- A resource destroyed while another thread takes a reference. The title's code does not protect against it either: its
  Release lowers the count with one lwarx / stwcx. pair and destroys on 0, its AddRef raises it the same way, and nothing
  holds the two together (mfmsr / mtmsrd covers the one word's update only). The native has the same window. It differs in
  one way: it reads the resource's first word and its parents before it changes the count, the title's code after, so on
  a resource already freed it can decline where the title's code would go on.
- The cache write-back: dcbf and sync are nothing in recompiled code.
- An unread layout field in the two flushes. They refuse one since
  [2026-12-23-d3d-flag-bits](../2026-12-23-d3d-flag-bits/NOTES.md), tested in `host_d3d_layout_tests`.
- DrawVerticesUP's r3. Sonic '06's code leaves the device there on one path, the native the block; the API returns
  nothing, and no caller in five titles reads it right after the call (one in Test Drive Unlimited, where it is not
  bound, ends with the call).

Still not covered, bound or offered:
- Reserve (Burnout Paradise, The Simpsons Game,
  Sonic '06), BeginVizQuery and EndVizQuery (The Simpsons Game), GpuBeginShaderConstantF4 (The Simpsons Game, Sonic '06),
  SetDepthStencilSurface (Burnout Paradise, off);
- the other draw handlers (`ANY360_D3D_BIND`): LinkShaders, the resource and vertex buffer locks, ConstantList, waits,
  segments;
- TDU 826674F8 (SeparateZFilterEnable): no native.

## The cost on the title's path

What depends on the build is worked out once, before the title runs. For each kind of setter a plan (`SetterPlan`,
`d3d_state.h`) holds the device bytes its range check covers, and the dirty word and mask it marks. `SetD3dLayout` makes
every plan; the plans are constant after that. A call checks its device against the plan and marks what the plan says,
so a setter of one group runs the same instructions on every build.

- A plan not made yet, or one for a layout that has not read a field or group the setter needs, covers no device: the
  call goes to the title's own code before any write.
- The plans are first made at the image's static initialization, for Crackdown's layout, because a title that uses it
  never calls `SetD3dLayout`. Limit: from then until its own `SetD3dLayout`, a title of another build is on Crackdown's
  layout, and one that forgets the call stays on it. The ports call it from a static initializer, before the title runs.
- The natives are force-inlined in the bound call: with two bodies each the compiler had stopped doing it, which cost
  1 ns a call.

A first version checked the fields and groups in each call. It left nine bound setters of Fable II, Sonic '06 and Test
Drive Unlimited 0.05 to 0.33 ns slower than the title's code; the plans replace it.

## Bench

`host_d3d_limit_bench[_<title>] <image> all 9`, before (bc5b1bed, main, with this branch's build of the bench for
Sonic '06 and Test Drive Unlimited) and after, one after the other in each round. 2026-12-23, lot C, core mask 0x00F0,
other builds on the machine, no game running. Three rounds; the fourth and fifth were suspended by the memory guard and
are not used. Medians of the three, ns a call; every row 0 B and 0 allocations before and after. The logs are beside
this file. The "after" build is the branch before its rebase onto a053aed5.

Bound setters against the title's own code ("equal": the ranges of the three rounds overlap):

| Title | Bound | Faster | Equal | Slower | Title's time / ours, median |
| --- | --- | --- | --- | --- | --- |
| Crackdown | 86 | 75 | 11 | 0 | 1.30 |
| Fable II | 22 | 17 | 5 | 0 | 1.36 |
| Sonic '06 | 19 | 16 | 3 | 0 | 1.51 |
| Test Drive Unlimited | 26 | 15 | 11 | 0 | 1.29 |

After / before, on the rows both builds have: Crackdown 1.000 (136 rows, largest 1.23), Fable II 1.003 (43, largest
1.14), Sonic '06 0.81 (2), Test Drive Unlimited 0.85 (1).

The nine setters the first version left slower than the title's code:

| Setter | Title's code | Now |
| --- | --- | --- |
| SetIndices (Fable II) | 2.58 | 2.27 |
| CCW_StencilPass (Fable II) | 2.88 | 2.35 |
| PrimitiveResetIndex (Sonic '06) | 2.66 | 2.45 |
| PrimitiveResetIndex (TDU) | 2.93 | 2.52 |
| HiZControlByte1 (TDU) | 2.67 | 2.28 |
| FillMode (TDU) | 3.29 | 2.94 |
| CCW_StencilPass (TDU) | 3.08 | 2.47 |
| StencilPass (TDU) | 3.09 | 2.40 |
| AlphaToMaskOffsets (TDU) | 3.58 | 2.45 |

HiZControlByte1, FillMode and AlphaToMaskOffsets of Test Drive Unlimited overlap the title's range.

Crackdown rows whose median is over 0.1 ns above the time before, all bound ones faster than the title's code, and the
rows the first version had slowed:

| Row | Before | After | Title's code |
| --- | --- | --- | --- |
| pixel int constants | 9.97 | 10.56 | 17.42 |
| StencilPass | 2.51 | 3.08 | 3.71 |
| pixel bool constants | 47.37 | 47.93 | 155.54 |
| vertex bool constants | 48.83 | 49.37 | 171.37 |
| BlendFactor's getter | 11.06 | 11.34 | 14.15 |
| sampler min filter | 7.97 | 8.19 | 8.95 |
| TwoSidedStencilMode | 2.35 | 2.55 | 3.58 |
| StencilZFail | 2.47 | 2.66 | 3.59 |
| sampler mag filter | 8.03 | 8.19 | 9.25 |
| pixel float constants | 11.63 | 11.78 | 52.05 |
| Wrap3 | 2.46 | 2.59 | 3.24 |
| StencilPass's getter (not bound) | 2.14 | 2.29 | 2.13 |
| ClipPlaneEnable | 2.82 | 2.66 | 4.74 |
| ZEnable | 3.00 | 2.81 | 5.04 |
| blend alpha destination | 2.78 | 2.33 | 3.30 |
| HiZControlBit5's getter (not bound) | 2.25 | 2.26 | 2.14 |
| BlendOpAlpha's getter (not bound) | 2.26 | 2.26 | 2.12 |
| Wrap3's getter (not bound) | 2.25 | 2.26 | 2.15 |

The one-field getters stay with the title's code, which is faster.

## Tests

- `xdk_d3d_state_tests`: each setter on every title's layout, and on the layout as the title's header sets it.
- `host_d3d_layout_tests`: an old header, the plans before they are made, with a field unread, with a group's word or bit
  unread, and with a group moved; the verify's written ranges.
- `host_d3d_limit_bench[_<title>] check`: each setter against the title's own recompiled code, every byte written.
- `tools/test_d3d_layout_map.py`, `tools/test_d3d_layout_header.py`, `tools/test_d3d_setter_check.py`,
  `tools/test_native_recognise.py`: pass.

Last run on 2026-12-24 with the flag bits on top (e919d508, on 8a11769f): the 61 targeted tests pass, and of the 547
functions now listed 506 are proven, 41 are getters left to the title's code and none is unreached
([results](../2026-12-23-d3d-flag-bits/NOTES.md)). SetVertexShader is among them for Forza 2 and The Simpsons Game. This
step was not tested alone on 8a11769f.

With the flag bits, every title's rows were timed again with a corrected bench
([Time](../2026-12-23-d3d-flag-bits/NOTES.md)); those times do not compare with the ones above. No measure in a game
exists for this change.
