# D3D_LinkShaders on every build of the runtime, and the device's query byte

**Built and tested out of game. No game has run it and nothing is timed.** Each form gives the title's own results on the
title's own function: 16 modules of 14 titles, 20,000 calls each, 0 different, the 23 other forms caught on every one.

## The forms

`D3D_LinkShaders` gives a vertex shader's export instructions the registers the pixel shader reads. The native
(`any360/host/d3d_draw.h`) knew one build. The titles' builds differ in four places, which are parameters of the same
native now, `LinkShadersWith<first register, no-link byte, counts, outputs>`:

| Form | Titles |
|---|---|
| `<3, kNoLinkByteUnread, 20, 9>` | Crackdown 826C67A0, Fable II 82B9D618, Mirror's Edge 82816A00 |
| `<3, 8, 20, 9>` | Black Ops 824B2D88, Far Cry 3 836686D0, Split/Second 888EFE28 and its skipper 980637E8 |
| `<4, 8, 20, 9>` | Burnout Paradise 886981D8 and its launcher 825C9A88, Forza 2 823835C8, GTA IV 829DA8D0, The Simpsons Game 8245F560, Sonic '06 8253FEB8, SvR 2009 8225D750 |
| `<3, 0, 16, 10>` | Need for Speed: Most Wanted 825A34B0 |
| `<4, 0, 16, 10>` | Test Drive Unlimited 8268E7C0 |

- first register: r3, or r4 behind the device in r3;
- no-link byte: the byte whose low 3 bits at 7 say there is nothing to link; unread where the function has no such test;
- counts: the word with the number of outputs or inputs; outputs: the first word of the outputs past the fetch list.

`tools/d3d_link_shaders.py --generated <folder>` reads the four from the title's own instructions and prints the bind line
and the self-test's. It refuses a function, or one of the two it calls, whose other instructions are not those of a shape
this test runs.

`LinkShadersOrOriginal` stays `<3, 8, 20, 9>`: Black Ops and Far Cry 3 bind it, and it is their form.

## Mirror's Edge's 329

The self-test gave 329 of 3000 calls different on 82816A00 (0.1.1391). One cause explains them all: the native returns at
once when the low 3 bits of the vertex part's byte 8 are 7, and 82816A00 has no such test. Its first test is
`rlwinm. r11,r10,0,13,13` on the word at 20, as in Crackdown's 826C67A0; the rest of the two functions is the same
instruction for instruction.

`mirrorsedge_329.py` draws the case's 3000 inputs again from the self-test's own generator and runs the title's algorithm
on them: 360 calls have the byte at 7, and in 329 of those the title's code changes memory. The 17 calls the run listed
are the first 17 predicted, at the same address, and the median outputs are the run's (46 B, 38 B).

The branch d1-link held the parameter, but nothing used it on Mirror's Edge: the port's bind and its self-test case both
took the default form. The case takes the form now (`state::ShaderLinkWith`). The port needs both lines changed (its own
macro MIRRORSEDGE_BIND_D3D takes no handler with commas):

    ANY360_D3D_BIND(82816A00, LinkShadersWith<3, ::any360::host::rexglue::d3d_draw::kNoLinkByteUnread, 20, 9>)
    ANY360_D3D_CASE(shader_link, "shader link", __imp__sub_82816A00,
                    state::ShaderLinkWith<3, ::any360::host::rexglue::d3d_draw::kNoLinkByteUnread, 20, 9>);

Crackdown's self-test case "Shader link" (826C67A0) uses the default form too, on a function without the test: it must have
differed since 9c885894. Only the case is wrong. Crackdown binds no LinkShaders of its own, and its flush reaches the link
from sub_826C68E0, which tests the byte itself. Its
case in the port becomes:

    ANY360_D3D_CASE(shader_link, "Shader link", CRACKDOWN_GUEST_FUNC(826C67A0),
                    state::ShaderLinkWith<3, ::any360::host::rexglue::d3d_draw::kNoLinkByteUnread, 20, 9>);

## Tests

- `host_d3d_link_shaders_<title>_tests`, one a title: each of its modules' own recompiled function
  (`tools/d3d_link_shaders_models.py`) against the bound handler, 20,000 calls: every byte of guest memory but the dead
  stack, r1, r13-r31 and lr. Then the control: the 23 other combinations of the four parameters on the title's inputs,
  each of which must give another result than the title's code (`<3, 8, 20, 9>` on Mirror's Edge is the fault above). Then
  what is left to the title's code with nothing written (helpers off, an address in the GPU's register window, an export
  list with no end). Skipped when the title's generated code is not on the machine; a failure when it is there and no
  function of it is read, or one is refused.
- `host_d3d_layout_tests`: the self-test's case in the five forms.
- `tools_d3d_link_shaders_tests`: the parameters read, a changed function refused. 10 s for the 17 generated trees (192 s
  before it read each tree once and parsed only the files that hold a candidate or a function it calls: the same function,
  parameters and bodies as a full parse on all 17).
- `host_d3d_link_shaders_tests --bench [calls]`: a call of the title's code and of the handler, 8 outputs and 6 inputs.

Not covered: the volatile registers after the call (r3-r12, the condition fields), which the title's function leaves as
its last instructions did; the title's own shaders (the parts here are made up); export lists over 4096 words.

## The query byte

Six layouts left `query_flags` unread, because the pairings with Crackdown's functions disagreed; nine left
`no_segment_mask` unread, because the tool looked for the load of the segment's start right after the byte's. The later
builds load the command cursor between the two.

`tools/d3d_flag_bits.py` reads both in the title's code now. The segment's close is one function: before any branch it
loads the byte, the cursor and the open segment's start, tests one bit and adds 4 to the cursor; at its end it writes both
words again. The kick tests a bit of the byte, loads the segments' counter where the bit is off, and sets the bit.
`query_flags` is read when both name the same byte. Neither the pairings nor the byte's place beside `tiling_flags` is
used. Each of the 13 titles has exactly one function of each shape.

| Title | `query_flags` | `no_segment_mask` | Close | Kick |
|---|---:|---:|---|---|
| Burnout Paradise | **10941** | **0x20** | 8868FA40 | 8868FBC8 |
| Black Ops | **10941** | **0x20** | 824A7058 | 824A71E0 |
| Far Cry 3 | **11069** | **0x20** | 8365C908 | 8365CC90 |
| Mirror's Edge | **10941** | **0x20** | 828138E0 | 82813B40 |
| Split/Second | **10941** | **0x20** | 888E6858 | 888E69E0 |
| SvR 2009 | **10941** | **0x20** | 822567B0 | 82256938 |
| Fable II | 10941 | **0x20** | 821E8B98 | 821E8D20 |
| GTA IV | 10941 | **0x20** | 829D83E0 | 829D8568 |
| NFS Most Wanted | 10433 | **0x80** | 82596E70 | 82597070 |
| The Simpsons Game | 10941 | 0x20 | 82457B40 | 82457CC8 |
| Sonic '06 | 10809 | 0x40 | 8253DEC0 | 8253E060 |
| Test Drive Unlimited | 10801 | 0x40 | 826805B8 | 82680758 |
| Forza 2 | 10813 | 0x40 | 82372ED0 | 82373078 |

Bold: read here. The others were read before and come out the same (the bit had been read by hand in The Simpsons Game
and Test Drive Unlimited). In the nine titles the bit is never the default (0x40). Fable II's two functions lie outside its D3D range, so all
its functions are searched. The kick gives `direct_scratch_mask` too, now without the byte's assumed place: 2 in Far Cry 3
and Fable II, unread before. No other field of a layout changed.

Fable II's close also names `segment_start` (14928) and NFS Most Wanted's too (14012). They stay unread: one reading.

## What it opens

- The self-test case of DrawVerticesUP on Mirror's Edge (82804DD0), whose log named exactly these two fields, and on
  Split/Second (888E4418), whose layout has every field the case's inputs name.
- Nothing else yet. The segment and ring natives and QueryGetData still lack other fields in all nine titles. The inputs
  of ClearCase, ClearTargetCase, ReplayCase and ResolveCase are complete on Burnout Paradise and GTA IV, and ResolveCase's
  on Mirror's Edge and Split/Second, but their natives decline any build whose bits are not the reference's.

## The wrong default

No bound native used it. A title's header writes an unread field as 0xFFFFFFFF, and every native that reads one of the two
declines then: the segment and ring natives through `D3dRingExtent`, QueryGetData through `LayoutHas`, the tiling, the
swap and the draws through `D3dReferenceBits`. SwapPacket and EndTiledRecording hold a bit of the byte as a number (0x20,
bit 6), behind `D3dReferenceBits`. Of the ports read, only Crackdown, the reference, binds natives that read the byte.
