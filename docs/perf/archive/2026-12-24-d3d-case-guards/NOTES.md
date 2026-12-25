# Self-test: cases refused on a layout that lacks their fields, differences run again

## What went wrong

- Split/Second's `D3DDevice_DrawVerticesUP` self-test wrote through `shader_stream_stride` and `segment`, which its
  layout lacks (0xFFFFFFFF): `device + 0xFFFFFFFF` is the byte before the copy of the device. The stride the title
  then compared was the title's own, so BeginVertices marked the shaders and the title's shader helper stopped with
  KeBugCheck 245 on the copy.
- GTA IV's self-test gave one different call in 3000, never the same one, always in the physical block every case was
  given, though only the query case uses it. Who writes there is not known.

## What changed

- `d3d_case_layout.h`: the cases read the title's layout through a proxy that has every word of `D3dLayout` (a word
  missing from its list does not build). A word the layout lacks is noted when it is used, and reads as 0, so an
  address made from it stays in the copy. No list a case has to keep; a gate in `host_d3d_layout_tests` finds a case
  that reads `g_d3d_layout` directly.
- The inputs follow a pointer the device holds (the GPU's frame word, the vertex shader, the command buffer's page) only
  when the layout has every field used so far. Before, a title without `gpu_done_frame` had the device's first word, its
  dirty bits, read as the pointer during the rehearsal: a fault in `host_d3d_selftest_tests`, and one in a game.
- The rehearsal draws its random scratch again every 16 calls. Drawn once, a word the inputs only read (the shader's at
  +872) kept a whole path of the shader helper's case out of the rehearsal, and three fields it uses unseen.
- A case is rehearsed before its first call (256 inputs drawn, nothing called, memory and generator put back). With a
  word noted it is not run: "not run: the title's D3D layout lacks ...", counted apart in the last line. A case whose
  calls were all declined says "nothing compared".
- The render state and sampler inputs, shared by some 40 functions, vary a field only when the layout has it: the other
  functions' cases still run, and the native of the function whose field is unread declines.
- Flag bits written as numbers (0x02, 0x20, 0x80, 0x40 ...) in the inputs come from the layout's masks.
- Dirty groups kept elsewhere (Sonic, TDU, NFS Most Wanted) are marked where the title has them. The shader and state
  helpers' own cases take dirty bits as an argument at the reference's places: not run on those titles.
- DrawPrimitiveUP's inputs: stream 0's shader stride is the call's, and no group whose flush calls a helper is dirty. The
  case is about the function's own body.
- The draws with helpers and the Begin draws leave the shader helper out when the copy's vertex shader has 0x10 in its
  word at +872. Split/Second's helper stops on such a shader when the device's word at 13712 is 0; which field of the
  reference that word is was not found, so the condition is on the shader alone.
- Physical memory: given, compared and put back only for a case that declares `kPhysical`.
- A different call is run again 3 times from the same memory and registers. Different again (or declined) once: counted
  different. Never: counted "different once, the same when run again", with its address, in the case's line. Declines,
  bytes and allocations are the first run's.
- `host_d3d_limit_bench` reports a row whose inputs lack a field as not run, never as proven.
- Cases for toupper, tolower and wcschr (`xdk_cases.h`). The bound toupper and tolower natives hold no build data on
  this branch: they are the "C" locale's, on the whole register, and never decline.
- Cases for wcslen, strrchr and mbtowc, in the same form. mbtowc's calls the native itself: any360_xdk_unchecked, which
  keeps the bound one off in play, is not looked at.
- Rows for TDU's BlendFactor, BlendEnable and the six blend fields.

## How the self-test starts

It starts from a bound native that is given the device. Only D3dSetShaderConstants and D3dEndVertices made that call, so
in a title that binds neither (Burnout Paradise) it never started and nothing said so.
- D3dDirtyConstants and D3dDirtyWords make it too, and the D3dState setters, from their slow path, which every one of
  their calls takes when the self-test is asked.
- With `any360_d3d_selftest` set, one error line 60 s after the first bound native ran when the self-test has not started:
  how many cases wait, the title's and its modules' together, and either that none of these natives was called (with
  their names) or that fewer than `any360_d3d_selftest_after` calls came. It goes by calls, not by what is bound: a
  native bound and never called gives the same line. In a title where none of the C runtime, XAudio, D3D state or
  upload natives ever runs, nothing resolves the settings and no line comes.
- Several threads: the turn was a mutex tried again by the same thread when a case's original called one of these
  natives, which is undefined. A thread-local mark is now read first (`SelfTestTurn`); a module's natives come back
  through the executable's function, so the one mark covers them.
- During a case, such a call inside the title's original costs it a function call more than in play (two from a
  module): its time in the report is that much too high.
- Started from an upload, the copy of the device is made in the middle of a draw's flush: some dirty bits are already
  cleared in it.

## DrawVerticesUP's two forms

Sonic '06 (826FE5C0), Test Drive Unlimited (82676C48) and The Simpsons Game (8244C910) end it with more code than
Crackdown, Mirror's Edge, Fable II and Split/Second: when it gave a block, the byte at 10808, 10800 and 10940 of the
device (tiling_flags) is tested, and with bit 0x80 clear the title's end-of-vertices function is called with the device
in r3. In the three titles that function (821E0968, 82687898, 824605C0) is a lone `blr`, so only r3 differs: the
device, where the native left the block. With no block, or the bit set, r3 is as in the other form.

Nothing is written by hand in a port. The build that makes a title's `d3d_layout.h` (`any360_d3d_layout`) reads the end
from its generated code (`tools/d3d_draw_up.py` finds the function and matches every instruction) and writes it there
(`D3dTitleLayout::draw_up`); `SetD3dLayout` passes it to the native. A title with no header, which is Crackdown, has the
reference's: plain. In a header that does not hold it, it is unread: the native declines every call and one error line
says so.

`any360_check_binds` runs with `any360_d3d_layout` and every `any360_bind_...` function. It stops the build of a target
that binds DrawVerticesUP when:
- the function's end cannot be read;
- the `d3d_layout.h` in use does not hold that end, a header made by hand for instance;
- the end calls a function that is not a lone `blr` and that no source of the target binds. Bound, the native calls the
  title's entry, so the binding runs. No title read so far has one.

Crackdown's build calls none of these functions, so nothing checks it there; `tools/test_d3d_draw_up.py` reads its own
function, and the limit bench's generator stops if it does not end plain.

`any360_check_binds` runs four checks: the XAudio forms, the level bytes' form, this one, and the unread fields below.

## Layout fields read

- `command_cursor` and `command_limit`: the title's own RingAlloc decides, over the pairings' votes (`read_reserve` in
  `tools/d3d_layout_map.py`; every vote that says otherwise is printed). The function is found by what it does: the room
  for the second argument's dwords tested, made, tested again at the same two offsets, the cursor handed back.

  | RingAlloc | cursor, limit |
  |---|---|
  | Sonic '06 8253E260, Test Drive Unlimited 826809C8 | 40, 44 |
  | NFS Most Wanted 82595D88 | 0, 4 |
  | Burnout Paradise 8868FDE0, Black Ops 824A7418, Fable II 82213C10, Far Cry 3 8365CED0, Forza 2 82373280, GTA IV 829D8780, Mirror's Edge 82812960, The Simpsons Game 82457F50, Split/Second 888E6C10, SvR 2009 82256B68 | 48, 52 |

- Why the pairings disagreed: the +52 of those functions is not the device's. Sonic '06's 82553978 and 82553EF8 and Test
  Drive Unlimited's 8268F690 store it beside a counter at +48 of a lock's owner record; Sonic '06's 82554BB0 stores a
  vertex's float there (`stfs f11,52(r3)`), and takes its cursor from +40 of the device.
- Fable II had 128 from two pairings (82B97418, 82B97478). Those index an array of 9,936-byte objects and read +128 of
  one: not the device.
- By hand, in `d3d_layout_read.json`: Split/Second's `shader_stream_stride` 12008 and `segment` 13724. DrawVerticesUP
  stays refused there for `query_flags` and `no_segment_mask`, which are not read.
- Sonic '06 and Test Drive Unlimited still lack the busy bits' place and the last dirty group's: DrawVerticesUP's inputs
  leave every other group clean there, so the case does not cover the flushes.

## Natives bound on an unread field

A native whose field the layout does not have declines the calls that need it, and nothing said so. `any360_check_binds`
now warns at build time with the source line, the function, the native and the fields (`tools/d3d_unread_binds.py`). A
warning, not an error: the title's code runs right. What each native needs is read from Any360's sources. The dirty
groups are the ones of the masks a native names; a getter marks none.

The 13 titles' ports, their sources against the layouts of this branch: no binding on an unread field. One was reported
at first, Burnout Paradise's SetDepthStencilSurface (886893E8) on `tiling_pending[0]`: the tool did not read that the
native asks for that byte only when `query_pending` is 2 or more. Burnout Paradise's is 1, and its code tests one pending
byte (12187). The binding is also under `BURNOUT_UNPROVEN`, never compiled in. Before the limit was read, Sonic '06's
Reserve (8253E260) and GpuBeginShaderConstantF4 (825466E8) declined every call for `command_limit`.

GetData does not read the cursor or the limit. Visibility queries need the cursor and `command_end`, not the limit. No
port binds GetData; only The Simpsons Game binds the visibility queries, and its layout has all their fields.

## Past results in doubt

Passes archived in `docs/perf/archive` against what the cases use, on each title's layout of today:
- Mirror's Edge, DrawVerticesUP (2026-11-28): `command_limit`, `gpu_done_frame`, `query_flags` and `no_segment_mask`
  were written at unproven places. In doubt.
- Test Drive Unlimited, RingAlloc and GpuBeginShaderConstantF4 (reported by the port, no archive here): `command_limit`
  was at an unproven 44, since read at that place. To be run again.
- Sonic '06, DrawVerticesUP: failed on r3 (the form above); its other calls used `command_limit` in the same way. RingAlloc
  and GpuBeginShaderConstantF4, if the port reports them as passing: the same doubt.
- Not in doubt for a missing field: Mirror's Edge's and Black Ops' ViewportEnable, Black Ops' blend enable, separate alpha
  blend and shader link, The Simpsons Game's RingAlloc, EndVertices, visibility queries, F4 and segment end; Test Drive
  Unlimited's SetVertexDeclaration; every resource, format, texture size, C runtime and XAudio case (no field). Test
  Drive Unlimited's render states now leave out the fields its layout lacks, so their earlier inputs varied more than
  is proven.
- Split/Second: AddRef and Release only, no field. Not in doubt. Its DrawVerticesUP never passed.
- SvR 2009, GTA IV, Forza 2, Burnout Paradise, Fable II, Far Cry 3, NFS Most Wanted: no self-test pass archived here. What
  their ports hold was not checked. Today's layouts lack fields of these cases, so a port's pass of one is in doubt:
  - SvR 2009: DrawVerticesUP, RingAlloc, F4, visibility queries (`command_end`), EndVertices (`begin_end`), segment end,
    SetStreamSource, SetTexture, sampler filters, viewport and scissor.
  - GTA IV: DrawVerticesUP, EndVertices (`begin_end`), segment end, visibility queries, viewport and scissor.
  - Forza 2: visibility queries, viewport and scissor.
  - Burnout Paradise: DrawVerticesUP, EndVertices (`begin_end`), segment end, visibility queries, sampler filters, shader
    and resource releases (`release_cursor`), viewport and scissor.
  - Fable II, Far Cry 3, NFS Most Wanted: every case that writes commands, SetStreamSource, sampler filters,
    SetVertexDeclaration, viewport and scissor; Fable II's and NFS Most Wanted's shaders too, and NFS Most Wanted's
    ViewportEnable and blend setters.

Begin's cases ran on Crackdown only. They passed there because its shader helper has no bug check 245.

## Rows added

- Rows without a Crackdown function: RingAlloc and GpuBeginShaderConstantF4 (`d3d_call_rows.inc`, addresses 00000001 and
  00000002), for Sonic '06 and Test Drive Unlimited. The level bytes of Test Drive Unlimited (826710D0) take the native
  of the form read in its code.
- Far Cry 3 and NFS Most Wanted, by `tools/d3d_title_rows.py` from what their ports bind: a function gets its row when it
  and Crackdown's did the same on the same devices, or when it has the same instructions.
- Far Cry 3: 51 rows of setters and 3 of calls. The tool could not follow D3D_TextureDimensions (83655630), AddRef
  (83653FF8) and Release (83654E48); their rows were added by hand and the bench proves them.
- NFS Most Wanted: 2 rows, D3D_GpuFormatBlock (82587C80) and D3D_TextureLevelBytes (82588068, its row by hand, proven).
- NFS Most Wanted's D3D_TextureDimensions (82588790) is another form, found by the bench (253 of 256 calls different): its
  textures have their fetch constant at +16, not +28, so it reads +24, +28 and +36 where Any360's native reads +36, +40
  and +48. `d3d_names.json` had it as Crackdown's, the numbers being masked there; the entry is now read by hand under
  another name and gets no row. No port binds it. A native of that form is to be written before one does.

## To time in a quiet slot

- `host_xdk_bind_bench`, its last case: D3dDirtyConstants and D3dDirtyWords as bound, with and without the self-test's
  call, on 1, 4, 16 and 8 separate constants, the self-test off as in play. The two uploads run 21 million times in one
  run: a difference that can be measured keeps the call out of them.
- The D3dState setters' call to the self-test (`SawDevice`), in their slow path only.
- DrawVerticesUP's added test of the form.

## What a port does when it takes this version

Read from the ports' sources on 2026-12-25, nothing built or run there.

- Every port whose build calls `any360_d3d_layout` (Black Ops, Burnout Paradise, Fable II, Far Cry 3, Forza 2, GTA IV,
  Mirror's Edge, Sonic '06, Split/Second, SvR 2009): nothing to write, the build makes the new header.
- The Simpsons Game: its build stops until it is changed. It binds DrawVerticesUP (8244C910) with a copied
  `src/d3d_layout.h` that does not say how the function ends. Remove the copy and call `any360_d3d_layout`.
- Test Drive Unlimited: `src/d3d_layout.h` is a copy too. Its cursor (40) and limit (44) are right and the build goes on;
  the copy is to be replaced by `any360_d3d_layout`, which also turns on the checks of the bindings.
- NFS Most Wanted: binds no D3D native on the device's layout, nothing to do.
- Sonic '06: Reserve (8253E260) and GpuBeginShaderConstantF4 (825466E8) take calls they declined before: their self-test
  cases and DrawVerticesUP's (826FE5C0) are to be run in the game.
- Any port: the self-test cases of "Past results in doubt" are to be run again. "not run" and "nothing compared" are not
  passes.

## Checked

Python, on this branch: `tools/test_d3d_unread_binds.py` (14 tests), `tools/test_d3d_reference_models.py` (5),
`tools/test_d3d_layout_header.py` (8), `tools/test_d3d_draw_up.py` (7, with the own code of seven titles),
`tools/test_d3d_title_rows.py` (4), all passing. All 13 layouts were made again by the tool.

C++ tests and the limit bench's checks: from landing 3's full suite, run on the tree that joins this branch with the
others. Results (2026-12-25, commit 65497b36,
NVIDIA and Radeon): 211 of 212 passed, 0 validation messages on both cards. The one failure, `tools_module_host_tests`, was
the test's own list lacking `VerifyByAddressLines`; the list was completed and the test passes. No C++ changed after the run.

Not timed: the three points of "To time in a quiet slot". No game was run with this version.
