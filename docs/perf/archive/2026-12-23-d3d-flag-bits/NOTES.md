# The bits of the D3D device's flag bytes, read from each title's code

**Written, not compiled or run: only the Python tests have run.** Follows
[2026-12-23-d3d-build-variants-d1](../2026-12-23-d3d-build-variants-d1/NOTES.md), which placed the fields and the dirty
bits. The natives still tested and changed Crackdown's bits inside the flag bytes.

## The bits

`tools/d3d_flag_bits.py` reads each bit from the shape of the code that tests or sets it, never by pairing two titles'
functions. A bit needs two functions that agree (one for the shader flag, which only SetVertexShader clears); functions
that disagree leave it unread. The values go to `d3d_layout.json` with their functions, then to `D3dLayout`.

| Runtime | `shader_flag_mask` | `target_format_mask` | `tiling_options_mask` | `depth_word_mask` | `direct_scratch_mask` | `no_segment_mask` | `query_mask` | `no_query_mask` | `query_options_mask` | `query_pending` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Crackdown (reference) | 0x1 | 0x0 | 0x40 | 0x40 | 0x4 | 0x40 | 0x2 | 0x8 | 0x40 | 2 |
| Burnout Paradise | 0x80 | 0x8 | 0x20 | 0x20 | 0x2 | - | 0x1 | 0xc | 0x0 | 1 |
| Black Ops | 0x80 | - | 0x20 | 0x20 | 0x2 | - | - | - | - | - |
| Fable II | - | - | - | - | - | - | - | - | - | - |
| Forza 2 | 0x1 | 0x0 | 0x40 | 0x40 | 0x4 | 0x40 | 0x2 | 0x8 | 0x40 | 2 |
| GTA IV | 0x80 | 0x4 | 0x20 | 0x20 | 0x2 | - | 0x1 | 0xc | 0x0 | 1 |
| Mirror's Edge | 0x80 | 0x8 | 0x20 | 0x20 | 0x2 | - | 0x1 | 0xc | 0x0 | 1 |
| NFS Most Wanted | - | - | - | - | 0x4 | - | - | - | - | - |
| The Simpsons Game | 0x80 | 0x4 | 0x20 | 0x20 | 0x2 | 0x20 | 0x1 | 0xc | 0x0 | 1 |
| Sonic '06 | 0x80 | 0x0 | 0x20 | 0x20 | 0x2 | 0x40 | 0x2 | 0x8 | 0x20 | 2 |
| Split/Second | 0x80 | 0x8 | 0x20 | 0x20 | 0x2 | - | 0x1 | 0xc | 0x0 | 1 |
| SvR 2009 | 0x80 | - | 0x20 | 0x20 | 0x2 | - | - | - | - | - |
| Test Drive Unlimited | - | 0x0 | 0x40 | 0x40 | 0x2 | 0x40 | 0x2 | 0x8 | 0x0 | 0 |

`-`: not read. The bits `tiled_mask` 0x10, `tiled_match_mask` 0x20, `recording_mask` 0x80 and `tiling_whole_mask` 0x40 are
the same in every build they were read in. The predicated query has three forms: Crackdown's (an options bit, two pending
bytes), Test Drive Unlimited's (neither), and the later builds' (two bits against it, one pending byte).

## What it changes

- **SetVertexShader cleared the wrong bit** (0x01) on the builds that clear 0x80. Only Forza 2 binds it outside a switch,
  and its bit is 0x01. The Simpsons Game had it behind `simpsons_ready_natives`, off by default.
- SetRenderTarget sets an options bit for some formats on later builds (`target_format_mask`): the native declines
  there. No port binds it.
- QueryGetData, the window scissor, the viewports, SetDepthStencilSurface, EndVertices and the segments use the layout's
  bits.
- A native that needs a bit the layout has not read declines and writes nothing. The draw handlers written for
  Crackdown's bits decline when any bit is unread or moved (`D3dReferenceBits`).
- FlushFetchConstants, FlushWaitGroup and ConstantList decline when a layout field they read is unread.
- A title built with a `d3d_layout.h` made before these bits keeps its fields; the bits are unread, those natives run the
  title's code, and the log says once how to make the header again.

## Tests

- `xdk_d3d_state_tests`: the natives against their models with the bits of the three forms; each native with each bit
  unread, declined when it reads the bit and taken when it does not.
- `host_d3d_layout_tests`: the three flushes with each field they read unread; the draw handlers with moved bits; a
  layout without bits.
- `host_d3d_limit_bench_<title> check`: SetVertexShader against the title's own code in seven titles besides Crackdown.
  Not Burnout Paradise (the release list's cursor is unread, so the native always declines), Split/Second (the function
  read is in another module than the one its port binds) or Test Drive Unlimited (bit not read).
- `tools/test_d3d_flag_bits.py`: the shapes on functions written for the test, and four titles (`--all`: every one).

## Written ranges for the in-game verify

For the seven draw handlers `any360_xdk_verify` could cover later (offsets from the title's layout):

- FlushFetchConstants, FlushWaitGroup, WindowScissorPackets: the command buffer from the cursor to the new cursor, and the
  cursor's word.
- ConstantList: the same.

- LinkShaders: the program word (4 bytes at its address) and, for each instruction an output's export list names, 12 bytes
  at the copy + 12 * the word's low 12 bits. At most 0xC000 bytes from the copy's start.
- SegmentEnd: 40 bytes at r4; in the device `segment_saved` (8 bytes) and `segment_counter` (4); 8 bytes at the scratch
  (the address in `gpu_done_frame`) when the device writes it itself. r3 back: r4 + 40. The GPU can read the scratch and
  its owner write it meanwhile: a second run is not on the same memory.
- ResourceUnlock: the resource's first word, and on the last unlock +20, and +24 with a mip tail. Other threads change the
  first word at the same time (it is lowered atomically), so a difference in it alone does not show a wrong native. The
  title's code also calls its flush; recompiled, that writes nothing.

## A title's old d3d_layout.h warns at build

A native that goes quiet because of an old header is easy to miss: until now only the title's log said so. The tool now
writes `kLayout` as `D3dTitleLayout<version>`, and `SetD3dLayout` of anything else is `[[deprecated]]`: the title's build
prints, at its own `SetD3dLayout` line, that the header is old, what it costs and the command that makes it again. The
log line stays.

A warning and not an error: all twelve ports that have the header have one from before the dirty groups, so an error
would break every one of them. None of their top CMakeLists.txt has `-Werror`, `-w` or `-Wno-deprecated`.

`kD3dLayoutVersion` (d3d_state.h) and `LAYOUT_VERSION` (the tool) go up together when `D3dLayout` gets a field;
`test_layout_version` fails when a field is added and they do not. A header made again needs an Any360 that has
`D3dTitleLayout`: update the checkout first, then the header.

Tests: every title's header is written with the command and compiled alone (`host_d3d_layout_header_<title>_write`,
`_compiles`). `host_d3d_layout_header_old_builds`, `_old_warns` and `_new_silent` compile a title's call with an old header (it
builds, with the command in the warning) and with one the tool writes in the test (no such warning). Not run yet.

## The title's build makes its d3d_layout.h

`any360_d3d_layout(<target> <title> <generated folder>)` (layer/host/rexglue/cmake/any360_d3d_layout.cmake), beside
`any360_bind_xdk_crt`, writes the header into the build folder and puts it first in the target's include folders.

- What is checked at each build that remakes it: the functions the layout's fields were read from (36 to 125 a title,
  four a field at most) have the same instructions, operands and branch targets as when it was read ("code" in
  d3d_layout.json: a digest a function, tools/d3d_layout_code.py). Not checked: a function no field names.
- Why not the whole layout read again: it takes about 15 s a title (13 titles in 3 min 18 s) against 0.6 to 3.3 s for the
  check, and it needs the reference's generated code, which a title's machine need not have.
- An `#include "d3d_layout.h"` takes the file beside the source first, whatever the include folders say. A file left in
  the title's src/ would win, so the configuration stops and names it.
- No layout: every field unread, a warning at configuration and at compilation. The two uploads bound with the layout's
  cursor offset (`D3dDirtyWords`, `D3dDirtyConstants`) took an unread offset as a place (0xFFFFFFFF, the word before the
  device): they decline an offset that is not on 4 bytes now. Fable II and Need for Speed: Most Wanted have that offset
  unread; neither binds them.
- Burnout Paradise's and Split/Second's layouts were read from two D3D runtimes at once, the launcher's and the game's
  (15 of 91 functions and 35 of 67 were not the game module's). They are read from the game's module alone now
  ("folder"): the same fields with the same values, so nothing was wrong, but the check needs one module's functions.
- Far Cry 3's layout is new here. Crackdown is the reference and has none.

Tests: `tools_d3d_layout_build_tests` runs CMake on a small title with an executable's objects and a module's (fresh,
nothing to do, stale, a changed function, another module's folder, no layout, a header left in src/);
`tools_d3d_layout_header_tests` checks each title's layout against its generated code where it is on the machine, and
that the title's other modules are refused; `host_module_bindings_*` compile Burnout's and Split/Second's module with
theirs. The two CMake ones have not run yet.
