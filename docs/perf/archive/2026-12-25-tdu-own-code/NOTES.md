# Eight natives Test Drive Unlimited could bind, against its own code (2026-12-25)

State: the D3D checks are green in 12 titles (Crackdown, The Simpsons Game, Test Drive Unlimited, GTA IV, Forza 2, Sonic 06,
Burnout Paradise, CoD Black Ops, Far Cry 3, Split/Second, SvR 2009, NFS Most Wanted), every control of the first seven seen.
`checks.txt` holds the first four. The strlen and strcmp rows are green in the five titles that have them: 0 different, 0
declined, every way of their branches taken, controls seen. No timing was run.

## strcmp 82545700, strlen 82545950

Byte loops outside the CRT's range, taken as hand candidates of `titles/tdu/own_code.json`. The same bodies exist in other
titles and are rows there too: Simpsons 823896A8 (strcmp), 82233B00 and 82B676C0 (strlen); Sonic 06 8282AA38, 8282AA68;
Forza 2 82755D28 (strlen); Fable II 82D51980 (strlen). Crackdown's are bench rows already.

- strcmp: the first 2048 calls take each of the 16 x 16 alignments 8 times; then random lengths with either string ending at
  an unmapped page. r3 is compared whole, so its value and sign are the title's.
- strlen: 6000 random calls, about 370 for each alignment, not a sweep.
- Bench: rows of `xdk_crt_limit_bench_tdu`. Crackdown's strlen, the same instructions, is 0.80x at 0 bytes and 1.16x at 1
  (docs/perf/FUNCTIONS.md); strcmp is 1.03x and 1.48x. TDU's strlen may miss "1x or better" at 0 bytes.

## The D3D functions

| Function | TDU | What stopped it | Now |
|---|---|---|---|
| D3DResource_Unlock | 82678F30 | no row | a CALL_ROW, everything it calls is the title's |
| D3DResource_LockCpu | 82678CF8 | `pending_range` unread | read (11552); a ROLE_ROW |
| WindowScissorPackets | 82665460 | `tile_offsets` unread; the in-game verify does not compare it | read (12724); a ROLE_ROW |
| RingMakeSpace | 82680758 | calls the segment, fence and allocation functions | a ROLE_ROW |
| D3DVertexBuffer_Lock | none known | goes through LockCpu | a ROLE_ROW in the five titles that have it |
| BlockUntilIdle | 82680AF8 | the same, and a spin on `pending_segments` | a ROLE_ROW |
| AddCallsToPrimaryBuffer | 8267FAD0 | writes the ring and its write pointer | a ROLE_ROW, "proven but for the ring" |

ROLE_ROW: each function the title's code calls is a stand-in named by its part, and the native reaches the same parts through
`draw::g_runtime`. The part, r1 and the registers it reads must match on both sides, with every byte of memory and r1 (and r3
where the caller reads it). tools/d3d_reference_models.py finds the parts in each title's code and stops when a count differs.
The paths of the title's function are counted, one never taken fails the check, and `control` gives each native one layout
field 8 bytes off, which must be seen.

BlockUntilIdle is also run, both sides, with the fence's stand-in leaving `pending_segments` at 3 and another thread taking the
segments away one at a time: neither side may return before the last. The generated model of the title's wait gets a compiler
barrier in its loop (tools/d3d_reference_models.py `read_again`), without which the compiler reads the word once.

Titles that run them, from d3d_title_rows.json: all six in TDU, Simpsons, Sonic 06 and Forza 2; Crackdown all but
BlockUntilIdle (no known copy); the scissor and LockCpu in GTA IV and Burnout Paradise; Unlock in SvR 2009. The rows under
"calls_unread" are listed there but cannot run until those titles' layout fields are read.

## What these rows do not show

- AddCallsToPrimaryBuffer: the native hands the buffer to the command processor and leaves the ring alone. The buffer, its
  size and its place in the ring are compared. Several segments, a capture interface or a ring callback are declined. The check
  that would show the rest is in game: one recorded route with `any360_direct_submit` on, then off.
- WindowScissorPackets where the packets do not fit: the native declines, the title makes room.
- LockCpu's fence wait is passed the resource in r6; the callee never reads it (the tool checks), so it is not compared.
- Time-outs of the fence wait: it is a stand-in here.

## LockCpu: two faults found, both fixed here

1. With `owner_thread`, `pending_range`, `command_cursor`, `command_end` or `command_limit` unread, the native used
   device + 0xFFFFFFFF. It now declines: `D3dLockExtent` is worked out once when the layout is set and takes the place of
   `device_bytes` in a check the lock made already. Layouts that leave one unread today: Mirror's Edge and Split/Second
   (`pending_range`); Black Ops, Fable II, Far Cry 3, SvR 2009 and NFS Most Wanted (`pending_range`, `command_end`). None has a
   known lock.
2. r3 was the address's low 32 bits. The title returns r8 as it was given, or, for the GPU view (flag 0x10), the address
   sign-extended by `addis r28,r11,-16384` (the same instruction in the seven titles that have the lock).

Crackdown ran the native with both. Before (`red/`): Crackdown 826AC8F0 119 of 256 calls different, 826ACE40 71; TDU 82678CF8 99.
After: 0 on both titles. D3DVertexBuffer_Lock, when the lock declines, now puts back the two stack words it wrote; the
title's code writes the same two next, so nothing wrong could follow from them.

No other native returns a GPU-view address: the shader copies and the query blocks use it as a 32-bit word or to reach memory.
