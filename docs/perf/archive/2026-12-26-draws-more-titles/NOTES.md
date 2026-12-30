# The draws in Black Ops, SvR 2009, Far Cry 3 and Fable II; the flush's second form in the self-test (F134)

## The fields that kept each title from the draws

Each was unread because the tools had only a candidate for it (a pairing or a segment, nothing that reads it). They are
now read in the title's own draws and SetPredication by `tools/d3d_draw_fields.py`: the source of each of the flush's
uploads by its first register and the dirty bits it takes, the word the command cursor is compared with before the call
for room, the pointer whose words 0 and 24 an indexed draw reads, the five pairs SetPredication compares. A value is
given when every function with the shape gives the same. Where a field was already known, the draws give the same value,
in every title.

| title | fields read | read in |
|---|---|---|
| Need for Speed | command_end 8 | 825930E0 and five more |
| Call of Duty: Black Ops | mirror_2100 10444, mirror_2180 10528, mirror_2280 10596, mirror_2300 10680, command_end 56 | 824A3720, 824A3CD8, 824A40C8 |
| SvR 2009 | the same five, bool_constants[0] 10112 | 825A3E98, 825A4340 |
| Far Cry 3 | the same five, poly_offset 10832, vertex_declaration 12812 | 8366A3B8, 8366A878, 8366AC90 |
| Fable II | the same five, poly_offset 10832, surface_info 10368, bool_constants[0] 10112, vertex_declaration 12436, surfaces 12440, tiled_surfaces 12728, bin_mask_set 12716, tile_bins 12708, tiling_bins_set 10932, tiled_mask 16, tiled_match_mask 32, depth_word_mask 32, target_format_mask 8, no_query_mask 12, query_options_mask 0, query_pending 1 | its draws 822060A0 82207C30 82217EE8 8221C518 8221C9C8 8221E0F0, SetPredication 822655B0, 82264550, 82286508 |
| Sonic, Test Drive Unlimited | mirror_2300 10552 | their draws, which stay with the title's code |

Fable II's linker placed the functions that bind a surface outside the range of its other D3D code:
`tools/d3d_flag_bits.py` looks for every shape in all of a title's functions when the range has none of them.

## The functions

| title | DrawIndexedVertices | DrawVertices | SetPredication |
|---|---|---|---|
| Call of Duty: Black Ops | 824A40C8 | 824A3CD8 | 824BDB70 |
| SvR 2009 | 825A4340 | none found | 8225E518 |
| Far Cry 3 | 8366AC90 `DrawIndexedWith<11072>` | 8366A878 `DrawVerticesWith<11072>` | 836697E0 |
| Fable II | 8221E0F0 | 8221C518 | 822655B0 |

Fable II's 8221C9C8 and 82207C30 are draws of another shape (they read +10612) and are refused.

**Far Cry 3's form.** Its draws have one group more after the misc ones: when the top two misc bits are dirty and the
device's byte +11072 has 0x80 or 0x40, they call 83657B30. They also upload 0x2300's group after the bool constants
instead of before. The bind's parameter is the byte's offset; `rt.flush_late` is the helper, and the native leaves the
call to the title without it.

**Need for Speed stays out.** Its draws are another build: one helper (825A3EC8) flushes every group, the index offset
is kept at +11540, the packets differ. No field opens them; they need a native of their own (docs/NATIVES_TRACKING.md).

## What a landing changes in the ports

Nothing. No port binds a draw or SetPredication of these titles (read in the 13 ports' sources, 2026-12-30), and no bind
of theirs waits on a field that was unread: `tools/d3d_unread_binds.py --port` lists 0, with the layouts before this
change and with the new ones. (The message of the commit that adds the fields says SetPredication is bound in Black Ops
and Far Cry 3: it is not.)

SetPredication needs `tiling_options` only in a title whose test has options; in these it has none
(query_options_mask 0). The fields also open D3D_LoadShaderLiterals (all five titles), BeginVertices and
BeginIndexedVertices (all but Need for Speed): not bound there, and not proven there by this change.

## The in-port self-test of the flush's second form

`state::ShaderHelperWith<kRecords, kHold, kHoldState>` is the case of `FlushShadersWith<kHold, kHoldState>`. A port adds,
beside its bind and with the same two numbers:

    ANY360_D3D_CASE(D3D_FlushShaders, "D3D_FlushShaders", sub_8245FA00, state::ShaderHelperWith<false, 13488, 0>)

(Simpsons; GTA IV 829DAD70 `<13488, 13496>`; Burnout Paradise 88698678 and the launcher's 825C9F28 `<13504, 13512>`.)
Its inputs never have a shader with flag 0x10 while the hold word is 0: the title stops there.

Unit tests: `host_d3d_selftest_tests` (every field it uses refused when unread, moved dirty bits refused) and
`host_d3d_flush_shaders_tests`, which runs the case's own inputs through each title's own flush, for both forms, with a
wrong hold word as the control. It is not in `host_d3d_layout_tests`' moved layouts: that test moves every byte of the
device with its field, and the hold words are the build's parameters, not fields, so they stay where another field now
lies (tried: 15 of 150 calls differed for that reason). The second form's layout fields are each made wrong in turn by the
flush test's control.

## The draws' bench that ended in an access violation (28de27f8, `bench-fault.txt`)

The bench's set-up, not a native or a layout. Before each call of any function it reset the draws' four dirty words.
Sonic's layout has only what SetPredication uses, so those words' offsets are the unread value 0xFFFFFFFF, and the write
went to the device + 0xFFFFFFFF. The old bench with a fault handler, 2,560 calls a function:

    FAULT sonic06 default sub_82558E00 SetPredication, the check: write of guest 4000FFFF in the title's memory

The device is at 40010000. The phase it prints is wrong: the compiler had dropped the store of the right one, as nothing
it could see read it (the variable is volatile now). The fixed bench differs from the old one in that reset only, and
runs to its end in the eight titles: test `host_d3d_own_draw_bench_runs`, in the suite. 9 of 9 own-draw tests pass.
`--bench <title> [calls]` runs one title.

## Times (30 December, lane A, `times/`)

Built from 3371941e; `host_d3d_layout_tests` passes there (`layout_test.txt`). Two rounds; freeze.exe, 6 s before, between
and after them, saw no stop. Round 1 is slower than round 2 on both sides, by about 1.4 times in the flushes, cause not
looked for: compare the two sides of a round, not the rounds.

- Draws and SetPredication, 58 rows a round (a function, clean or dirty): the averages are 1.06x to 2.97x the title's
  speed, 1.78x in the middle, none under 1x in either round. The 1% low is under 1x in one round of two for
  SetPredication in Far Cry 3 (0.69x) and Forza Motorsport 2 (0.90x), calls of 10 to 13 ns in that round. Medians move by whole
  steps of the clock and are not used.
- The flush, average less the clock's own time, both rounds:

| What is dirty | six builds, round 1 | six builds, round 2 |
|---|---:|---:|
| nothing | 1.16x to 1.43x | 1.16x to 1.36x |
| the shader control | 1.18x to 1.77x | 1.21x to 1.50x |
| both shaders | 1.05x to 1.28x | 1.07x to 1.22x |
| both shaders, linked | 1.33x to 2.06x | 1.48x to 2.08x |

- The title's flush was timed with its copy and link reached through the test's dispatch, which costs the title's side
  something: the rows with shaders flatter the native by an amount not measured. The next version of the bench
  calls them directly.
- 100x is not reached anywhere, and no limit has been proven for these functions.
