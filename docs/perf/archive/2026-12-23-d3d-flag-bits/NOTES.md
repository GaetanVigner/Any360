# The bits of the D3D device's flag bytes, read from each title's code

Built and tested on 2026-12-24 and timed (Results and Time below); never run in a game. Follows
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

`-`: not read then (`no_segment_mask` since: ../2026-12-25-link-shaders-forms). The bits `tiled_mask` 0x10, `tiled_match_mask` 0x20, `recording_mask` 0x80 and `tiling_whole_mask` 0x40 are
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

## Results

On e919d508, the branch on 8a11769f before its commits were joined, 2026-12-24, lot C.

- `test_bits.log`: the 61 targeted tests pass; its result lines are in [tests_bits.txt](tests_bits.txt). The full suite has
  not run on this commit.
- `table_bits.txt` ([here](table_bits.txt)), made from that log: what `host_d3d_limit_bench[_<title>] check` found for each
  title function. Of the 547 listed in `d3d_title_rows.json` (502 setters and 45 functions that call others), 506 proven,
  41 not bound, 0 not reached, 0 calls different. Proven: every compared call, up to 256 generated ones a row, left the
  same bytes as the title's code.
- `control.log`: with two rows of `host_d3d_layout_tests` swapped on purpose the test fails 256 of its 50,794 checks, the
  number expected; the file was put back and the test built again.

| Title | Proven | Not bound | Not listed: proven / not bound / not reached |
| --- | ---: | ---: | --- |
| Burnout Paradise | 17 | 0 | 2 / 1 / 3 |
| Black Ops | 47 | 0 | 0 / 0 / 1 |
| Crackdown (reference) | - | - | 102 / 50 / 0 |
| Fable II | 22 | 0 | 0 / 21 / 0 |
| Forza 2 | 95 | 38 | 0 / 0 / 1 |
| GTA IV | 88 | 0 | 4 / 1 / 0 |
| Mirror's Edge | 36 | 0 | 4 / 0 / 0 |
| The Simpsons Game | 75 | 0 | 3 / 1 / 3 |
| Sonic '06 | 38 | 0 | 9 / 2 / 1 |
| Split/Second | 13 | 0 | 2 / 0 / 0 |
| SvR 2009 | 37 | 0 | 0 / 1 / 0 |
| Test Drive Unlimited | 38 | 3 | 10 / 29 / 0 |

## Time

`time_fair.ps1`, 2026-12-24, lot G, cores 0x0F00: `host_d3d_limit_bench[_<title>]` as this commit has it, 5 alternating
runs of 2^20 calls a row, the doubtful rows twice more with 9 runs; the median of the repeats. Every row, bound or not:
[timing_rows.txt](timing_rows.txt). Speed is the title's own recompiled code over the native; over 1.00x the native is
faster.

| Title | Bound rows timed | Lowest speed | Median speed |
|---|---:|---:|---:|
| Crackdown | 104 | 1.07x | 1.34x |
| Fable II | 22 | 1.09x | 1.28x |
| Sonic '06 | 47 | 1.08x | 1.33x |
| Test Drive Unlimited | 48 | 0.99x | 1.27x |
| The Simpsons Game | 78 | 1.06x | 1.32x |
| GTA IV | 94 | 1.04x | 1.32x |
| Forza 2 | 95 | 1.02x | 1.30x |
| Burnout Paradise | 19 | 1.10x | 1.49x |
| Mirror's Edge | 40 | 1.09x | 1.25x |
| Black Ops | 47 | 1.10x | 1.26x |
| SvR 2009 | 37 | 1.08x | 1.30x |
| Split/Second | 15 | 1.09x | 1.35x |

646 bound rows have a time. One is under 1.00x, the median of its three runs: Test Drive Unlimited's minification filter
(0.97, 1.01 and 0.99x). Run in five more processes of 25 runs each, it gives 1.01 1.02 1.01 1.02 1.01 and the
magnification filter 1.00 1.01 1.01 1.09 1.02: the same speed as the title's code. The nine rows without a time are the
nine functions under "What stays unproven": the native declines every call.

**The bench was wrong, twice, and an earlier run of it (10:35, the same natives) is not archived.**

- It put the argument registers back before each call, never the memory. SetTexture, SetStreamSource and
  SetVertexDeclaration release the resource they replace into a list with room for 32 records: in Crackdown the list was
  full, and the native declined, at calls 39, 41 and 40. The shader setters and the reference counts declined within 43
  calls too (Crackdown, GTA IV, The Simpsons Game), on a full list or on memory earlier calls had changed. Five of the
  twelve programs stopped in the title's code before their last rows; with the rounds below all twelve reach the end.
  The viewport and scissor packets passed the command buffer's end after 605 to 4,095 calls. Now the calls come in
  rounds of up to 64, on four sets of inputs, and what a round changed is put back off the clock; the self-test's
  release list has room for 128 records.
- The viewport and scissor call the title's packets function. For the native's side the bench copied 64 registers into
  the model's context at each call, which the title's side does not pay. Timed now with one stand-in on both sides, so
  those rows leave the packets' own work out. `ANY360_BENCH_PACKETS=title` times the title's packets function, with the
  copy.

| ApplyScissor | Before | Rounds, the copy on the native's side only | Rounds, one stand-in | What the change gives the native | The copy alone |
|---|---:|---:|---:|---:|---:|
| Crackdown | 37.7 / 52.3 (0.72x) | 46.2 / 58.7 (0.79x) | 20.6 / 12.0 (1.71x) | 21.0 | 19.5 |
| The Simpsons Game | 38.4 / 51.3 (0.75x) | 56.6 / 69.5 (0.81x) | 20.5 / 12.2 (1.69x) | 21.2 | 26.0 |
| GTA IV | 38.5 / 51.6 (0.75x) | 52.6 / 64.1 (0.82x) | 20.4 / 12.5 (1.64x) | 19.5 | 19.6 |
| Forza 2 | 87.3 / 101.6 (0.86x) | 39.2 / 51.2 (0.76x) | 20.6 / 12.3 (1.68x) | 20.4 | 19.5 |
| Burnout Paradise | 93.4 / 107.2 (0.87x) | 89.8 / 102.3 (0.88x) | 20.8 / 12.3 (1.69x) | 21.0 | 19.5 |

Times are title / native in ns, medians of 9 runs. The fifth column is how much the native's lead changes from the third
to the fourth, to compare with the copy timed alone (19.3 to 19.6 ns in nine of the ten runs; the 26.0 is one run, the
same program gave 19.6 in the other). The checks still run the title's own packets function on both sides: with this
bench the thirteen `check` tests pass and give the same table_bits.txt (`test_fair.log`).

The times are not to be compared with those of [the build variants](../2026-12-23-d3d-build-variants-d1/NOTES.md): the
new loop adds a few tenths of a ns to both sides, so what the bits alone cost was not isolated.

## What stays unproven

- The 41 not bound (38 in Forza 2, 3 in Test Drive Unlimited) are getters whose bind runs the title's own code, which is
  faster. Their native gave the same results; it is not what runs.
- Nine functions the bench knows and the list does not have were reached by no compared call, so they prove nothing:
  SetStreamSource, SetVertexDeclaration and the viewport of a surface (Burnout Paradise), SetIndices (Black Ops), the
  viewport of a surface (Forza 2, Sonic '06), and the sampler anisotropy, SetStreamSource and the viewport of a surface
  (The Simpsons Game).
- SetVertexShader in Burnout Paradise, Split/Second and Test Drive Unlimited, for the reasons under Tests.
- A `-` in the table of bits: the native that needs the bit declines and the title's code runs.
- NFS Most Wanted and Far Cry 3 have no bench against their own code: only their layout and header are tested.
- DrawVerticesUP's r3 is not compared. Sonic '06, Test Drive Unlimited and The Simpsons Game can leave the device there
  where the native leaves the block.
- What the bits alone add to a native was not isolated (Time above).
- No measure in a game exists for this change: no frame rate, no memory, no `any360_xdk_verify` run.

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
builds, with the command in the warning) and with one the tool writes in the test (no such warning). All pass (`test_bits.log`).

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
theirs. The two tools' tests pass (`test_bits.log`: 6 and 8 tests) and the modules' bindings compile (`build_bits.log`).
`any360_d3d_layout` also wrote GTA IV's header and that of Burnout Paradise's module in a project of its own, and had
nothing to do the second time (`try.log`).

## After the landing (24 December 2026)

The bench proves the scissor and the viewports with a stand-in for the packets function; it does not cover the packets.
The self-test and any360_xdk_verify compare them through `D3dWindowScissorFits`, which needs `tile_rects`: unread in the
eleven layouts of 0.1.1298, so every call was declined there (GTA IV, "not reached"). In play the natives ran and called
the title's packets function. `tile_rects` is read in each title's own code now (d3d_layout_read.json): two functions a
title walk the tiles' rects with a pointer 4 bytes past the first.
