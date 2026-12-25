# Every bound C runtime, XAPI and XAudio fill address against the title's own code

A port keeps a native on its main only with a proof: 0 different against that title's own recompiled function. The
in-game verify gives it one launch at a time; `xdk_crt_limit_bench_<title> <image> 1 check` gives it for a hand-made
list. `xdk_own_code_tests_<title>` gives it for every address the title binds, in a test, without a game.

## Where the rows come from (`tools/own_code_checks.py`)

- automatic: `tools/xdk_crt.py`'s recognition of the title's generated code, what `any360_bind_xdk_crt` binds;
- bind: the bind lines of the port's own sources (`port_src`), with the bind's own parameter. It is read from the
  port and never derived again from the title's code: a wrong table or step in a bind has to show as a difference;
- candidate: `titles/<title>/own_code.json`, the lines a port asks a proof for before it binds them. NFS Most Wanted's
  are the ones of its request plus the two XAudio fills nobody binds yet (128 and 16384 floats);
- bench: the functions `tools/crt_reference_models.py` lists, so that nothing the older check covers is lost.

One row an address, handler and parameter. An address that gets no row is printed as `not proven: <address> <name>
<reason>` by the program and in `own_code.txt`: a parameter that cannot be read, a table that is in no image, a step
global that does not hold the native's value in the image, a function ppc_model.py cannot translate, a handler that
another test covers (named), or an address of another image than the one recompiled.

## One program a title, one header a code module

The models of a module are one run of `ppc_model.py` with every root, so a function that two rows call is there once.
4,343 to 8,574 lines of generated headers a title, the program 0.6 to 0.7 MB (`any360/xdk/xaudio_i3dl2_reference.h`, already compiled by the suite, has
6,837), so a program a title was kept, its rows inside it:

| title | lines of models |
|---|---:|
| NFS Most Wanted | 5,363 |
| Crackdown | 8,407 |
| Mirror's Edge | 5,069 |
| The Simpsons Game | 7,518 |
| Call of Duty: Black Ops | 4,343 |
| Fable II | 5,252 |
| Forza Motorsport 2 | 8,574 |
| SmackDown vs. Raw 2009 | 5,526 |
| GTA IV | 5,672 |
| Far Cry 3 | 5,746 |
| Split/Second (3 modules) | 7,804 |
| Burnout Paradise (2 modules) | 7,878 |
| Sonic the Hedgehog | 7,693 |
| Test Drive Unlimited | 7,127 |

A callee is left out of a model (`own_code::External`) when it cannot be translated or brings more than 40 functions.
`_errno` and `_invalid_parameter` answer as stubs and mark the call: the native has to have declined it. They come from
`titles/<title>/crt_names.json`, and in every module from their instructions (`find_stubs`): strtol's out-of-range
branches run after `_errno` returns, so a module whose `_errno` was not known never reached them.

## Paths

Every two-way branch of the models goes through `own_code::Took`, which counts both ways apart for calls the native
takes and calls it declines. The branches of a row are those of its function and of the functions it calls that are no
row of their own (strtol's entries have none: their core's row has them). A branch form the counters do not know, a
jump table, or a label that is not where the instruction count puts it makes the function not proven instead of
counted wrong.

A way that is never taken fails the row, unless `tools/own_code_unreached.json` gives its reason. The file is keyed by
the function's instructions (`xdk_crt.py`'s digest, addresses left out), so one reason serves every title with the same
build and stops applying when the code differs. A way taken only in calls the native declines is printed: the native
is not proven on it, and does not need to be, since the title's code runs there.

## What a call compares

r3 whole, what the handler says it leaves (f1, f0, r5, r12, the flush mode), r1, r2, r13-r31, f14-f31, and every byte of
the call's memory from r1 up and in its data (unmapped memory around it). Below r1: compared where the handler writes the function's frame (memcpy, memmove,
their checked forms, _wcsicmp, strtol's, png_read_filter_row, the 64-bit to double helper, exp, sin, cos); elsewhere the
calls that leave other bytes there are counted and printed, no more. The handlers' own part
(`any360/host/xdk_natives.h`) needs the runtime's context and is written again in the test.

Inputs start from registers random in all 64 bits and a random flush mode. Two address ranges are used, below and
above 0x80000000. A quarter of the buffers and strings end at the end of their range: the
last mapped byte for the upper of two, the middle of the data for the lower. All 49,152 bytes are compared (212,992 for the
large rows), so what lies beside a destination too, except a byte written back with the value it had.

Not covered by the inputs:

- a null string to the functions that do not test for it, and memory at 0xE0000000 and above;
- png_read_filter_row with a pixel wider than the row for the Average and Paeth filters: its loop does not end;
- a locale with characters of more than one byte: the image's is the C locale's. The native declines the others.

### r3 after pow, and the bytes below r1

pow's result is in f1. The r3 it leaves is a by-product (the kind of the exponent, a stub's return), which the native does
not reproduce. It is left out of the comparison only where `tools/r3_reading.py` finds no reader in that title: every
direct call is followed from the instruction after it, through every branch and jump table, into the functions r3 would be
an argument of, and up through the functions that return with it still in place. An instruction that reads r3, a call or
a jump through a register, or a read below r1 before the caller moves r1, and r3 is compared again. A function that
returns after the call and is only called through a pointer counts as no reader when it sets no result in r3 on any
path. The row prints the three counts. Not followed: calls to pow itself through a pointer, and what a function called
later reads in its own frame before writing it.

One such function was read by hand (`r3_left` in `titles/farcry3/own_code.json`): Far Cry 3's 833657D8, an event
handler whose exits leave unrelated values in r3.

png_read_filter_row returns nothing; its r3 is left out where every caller overwrites it before anything else.

### asin of a NaN

The title's code gives the quiet negative NaN for every NaN. `crt_math.h` got there through |x| * |x|, which the
compiler folds into x * x, so a negative NaN came back positive (Sonic 826E02A8, 23 calls of run 2). CrtAsin now sets
the bits itself, and `xdk_crt_math_tests` checks positive and negative, quiet and signalling NaNs by their bits. The merged
asin / acos declines a NaN.

### The in-game verify and memmove's r3

The verify of `xdk_natives.cpp` runs a copy that differed again on a frozen source, in case another thread wrote meanwhile.
It did so when r3 alone differed too, compared the low half only there, and left the call out of the "different" count
when it had no scratch memory: `host_xdk_crt_tests`, which gives memmove a wrong upper half, failed 999 checks. A
copy's r3 comes from its registers, so no other thread can explain it: it is now counted as different at once, and the
second run compares all of it.

## Results (2026-12-25, RelWithDebInfo, clang)

0 calls different and 0 failing rows in every title; every control run missed nothing. "Declined only": branch ways seen
only in calls the native hands back to the title's code. "By reading": ways no input reaches, each with its reason in
`tools/own_code_unreached.json`.

| title | addresses proven | in another program | not proven | calls compared | ways declined only | ways by reading |
|---|---:|---:|---:|---:|---:|---:|
| NFS Most Wanted | 65 | 0 | 0 | 741,198 | 38 | 21 |
| Crackdown | 58 | 0 | 3 | 739,030 | 99 | 47 |
| Mirror's Edge | 42 | 2 | 0 | 489,919 | 74 | 38 |
| The Simpsons Game | 65 | 0 | 0 | 821,284 | 100 | 44 |
| Call of Duty: Black Ops | 29 | 1 | 0 | 350,308 | 72 | 34 |
| Fable II | 47 | 5 | 0 | 535,892 | 74 | 38 |
| Forza Motorsport 2 | 60 | 3 | 0 | 686,636 | 103 | 46 |
| SmackDown vs. Raw 2009 | 43 | 5 | 0 | 549,800 | 72 | 40 |
| GTA IV | 39 | 7 | 0 | 500,334 | 71 | 38 |
| Far Cry 3 | 43 | 0 | 0 | 466,409 | 58 | 29 |
| Split/Second (3 modules) | 52 | 0 | 0 | 632,742 | 89 | 50 |
| Burnout Paradise (2 modules) | 61 | 2 | 0 | 735,138 | 121 | 55 |
| Sonic the Hedgehog | 53 | 5 | 0 | 602,856 (5 XAudio fills run twice) | 100 | 45 |
| Test Drive Unlimited | 67 | 1 | 0 | 816,285 | 96 | 46 |

## The control

`xdk_own_code_tests_<title> control` runs every row with the native's result changed in one call, then with one byte of
its memory changed, and natives on other addresses (tolower on toupper's, strchr on strrchr's, a character class on
another's, memset on memmove's, floor on ceil's, _finite on _isnan's, where the title has both). Each has to be
reported different.

## libpng's row filter and D3D's CPU flush

Both fit this harness. png_read_filter_row (NFS 8267BB08) is a row: r4 to r7 and three buffers; its one call,
png_warning for a filter above 4, leaves the model and the native declines it. FlushCpuRange (NFS 825A23A8) is a row
too: its code writes nothing (dcbf and sync), so what is compared is that nothing changed.

## The GPU wait step (D3dGpuWaitStep)

One row an address: both of Burnout's and both of Split/Second's are rows. The binding runs the title's own step and
adds a sleep when the step says to go on, so there is no second implementation to compare. The row runs the title's
step with and without the binding from the same state and compares every byte, r3 and the registers; r3 is also checked
against what the inputs ask for (a stopped device, the pointer moved, not moved, a hang with the handler answering 0
and 1), and the number of sleeps against the number of steps that answered "go on". A step that returns 0 never sleeps;
the control binds a handler that does and has to be caught.

**This proves the step, not the wait's timing.** How long a sleep lasts, when the GPU's progress ends it, and the frame
rate are not measured here. The handler needs the runtime, so its three lines are written again in the test. The step's
callees (the idle function, the hang handler) are stand-ins that answer by script and spoil the volatile registers.

The device's words come from each title's instructions (`wait_form`). NFS's step has a debug trap in its hang path and
writes the image word 0x82A2D8E0, which the test saves, compares and restores. Far Cry 3 reads its time-out from the
image word 0x83E2F178.

## XAPI's fibers (`layer/host/rexglue/tests/host_xapi_fiber_switch_tests.cpp`)

SwitchToFiber, DeleteFiber and ConvertFiberToThread of Forza 2 (82756590, 82754E90, 82754D60) and Far Cry 3 (8363CE50,
8362B2A0, 8362B170). The recompiled SwitchToFiber cannot switch (its blr returns to the host caller), but its statements
describe a whole switch. The title's side runs them on one register file: what they leave is what the resumed fiber gets.
The native side runs the same script on host fibers. After each step the test compares every register, every byte of
the guest arena (structures, KTHREAD, stacks) and the calls to the kernel and the allocator.

KeSetCurrentStackPointers, MmDeleteKernelStack, the allocator's free and the thread's exit are stand-ins, the same on
both sides.

**DeleteFiber and ConvertFiberToThread run the title's own code; the binding adds nothing visible.** That is what the test
shows for them, with the case of a fiber deleted, made again at the same address and switched to, which starts afresh.
They are not natives proven by comparison and are not to be recorded as such. A thread's exit is followed up to the
call; what the thread's end does after it is not compared.

Differences on purpose. Each is checked against the value it has to have, counted and printed, not skipped:

| What differs | Title | Native | Why |
|---|---|---|---|
| r0, r3-r12, ctr, xer after a switch | its own scratch values, the other side's xer | the resumed fiber's own | volatile in the ABI; the native restores the whole register file |
| f0-f13 after a switch | the other side's, f0 its fpscr | the resumed fiber's own | same |
| VMX the build does not save (all but v14-v31 in Forza 2, all but v64-v127 in Far Cry 3) | the other side's | the resumed fiber's own | same; Far Cry 3's build leaves v14-v31 to the caller |
| the host's flush to zero in a resumed fiber | off (its stfd turns it off) | the resumed fiber's own | no guest register; recompiled code sets it before each use |
| save area: +152 to +299, +424 to +567, the VMX set | the registers | what CreateFiber left | the native keeps them with the host fiber |
| lr word (+28) of a structure a switch left | lr | an odd token | it finds the host fiber |
| a switch to the running fiber | saves and loads the same registers, calls KeSetCurrentStackPointers | returns | same registers, same stack pointers |

For a fiber's first run the native's volatile registers are the switching side's, and r3-r7 are those of the kernel
call on both sides.

The ABI lets no caller read r0, r3-r12, ctr, xer, f0-f13 or v0-v13 after a call before writing them, so no caller of
SwitchToFiber can depend on what either side leaves in them.

CreateFiber writes r1, r31, the parameter, the stack and the start address. It asks the title's allocator for a
zero-filled block (attributes 0x64830000, bit 0x40000000; the allocators' paths read, 8240DAC0 and 82364A10 in Forza 2,
82342460 and 823428D8 in Far Cry 3, test that bit and clear the block or hand the flag to the heap, whose own code was not
read). A new fiber's other non-volatile registers are then 0 on both sides.

### The rounding mode of a fiber's first run

The title ends its switch with `lfd f0,304(r3)`, `mtfsf 255,f0`: a fiber's FPSCR comes from its structure, and the mask 255
selects all eight fields. The doubleword is 0 in a new structure, so a title's new fiber starts rounding to nearest,
whatever the mode of the side that switches to it. The native started it in the switching side's mode. It now does what
the title's instructions do:

- every switch stores the leaving side's mode at +304 (`mffs f0`, `stfd f0,304(r5)`), a switch to the running fiber too;
- a first run loads its mode from +304, whatever is there.

Known gap: of the FPSCR's low word only the rounding mode (RN) is held, by the host's control register. The non-IEEE bit
(NI), the exception enables and the status bits are not modelled anywhere in a recompiled title, so they are neither
stored nor loaded. The host's flush to zero is not guest-visible: recompiled code sets it before each float or vector
instruction that needs it. A first run starts with it off; a resumed fiber has its own back.

Beyond the 0 a title has, the test starts fibers with +304 at another rounding mode, random, and left by the last fiber at that address; it
fails if one of the four, or a start in a mode other than the switching side's, never happens.
`host_guest_fibers_tests` checks the same on fixed values.

The cost of a switch is under Timings.

### VMX registers a build does not save

Forza 2's build saves v14-v31, Far Cry 3's v64-v127. Each has one caller of SwitchToFiber, a jump (82754EF0; 8362B300).
Every function that calls the jump, and three levels of callers above in Forza 2, two in Far Cry 3, names no VMX register
at all in its recompiled code, so none reads one after a switch:

- Forza 2: 824530F0, 82453130; 82451358, 82452338, 82452398, 8244EEE0, 82451640, 824516A8, 82451AC8, 82452780, 82452CA8,
  82452F28; 824515A0, 8243C140, 8243C8D0, 8242B188, 8244F5C8, 824505F8, 824510E8, 82451250, 82451BF0, 82451F38, 82452418,
  82452A38, 82452E98, 82451770, 824517F8, 824518C8, 824519B0, 82453038.
- Far Cry 3: 823522A0, 82352390, 823523F0, 82357198, 8235E6B8, 8237D390, 8237E408; 8235E878, 8237F620, 8235E840, 8237B9B8,
  8237E168; 8237BCE0, 829DB320, 829DB3E8, 832E4B38, 8332BFE8.

Calls through a pointer are not followed (some of these functions have no direct caller). A function further up that
kept a value in a non-volatile VMX register across a switch would lose it in the title and keep it with the native.

## XMem's decompression context (`layer/host/rexglue/tests/host_xmem_context_tests.cpp`)

GTA IV 829A4490 (create) and 829A4440 (destroy). They call the title's allocator, so they have a program of their own, with
the allocator and its free as recording stand-ins. The bindings run the title's own code and keep the host stream
XMemDecompressStream decodes with: the test shows that they add nothing visible, and that a stream is made only for a
stream context of codec 1 and forgotten on destroy. Codec 2 and above is called with a failed allocation only: with
memory the title's code writes to address 8.

## Crackdown 82B3F930, 82B47460, 82B475B0

They are the memmove, memset and memcpy of Title Update 6, another build of the program: the port binds them in
`src/guest_bindings_tu6.cpp`, for the code of `generated/tu6`. In the base game the same addresses are inside other
functions (82B3F630, 82B47448, 82B47598), so they are not addresses of the code checked here. `generated/tu6` is not on
this machine: they stay not proven until it is generated again and checked as a program of its own.

## Timings (2026-12-25, 17:24 to 17:31, both lanes held, cores 8-11)

`timings.ps1`'s window: old and new programs in turn, nothing compiled, 359 s. "Old" is the tree before the fixes of
memmove, asin and the fibers. Medians of the passes; the range is over the passes. Every figure is a call without the
title's binding.

**memmove** (three passes, fastest of three runs in each; 1 byte to 1 MiB, both directions, against each title's own code):

| title | against the title's code, lowest median | lowest single pass | new less old, 1 to 64 bytes |
|---|---:|---:|---:|
| Crackdown | 1.50x (8 bytes, destination above) | 1.06x (1 byte) | -2.1 to +4.4 ns, ranges up to 7.7 ns |
| Sonic the Hedgehog | 1.91x (1 byte) | 1.73x | +0.2 to +1.7 ns, ranges 0.1 to 4.0 ns |
| Call of Duty: Black Ops | 1.84x (1 byte) | 1.72x | -0.3 to +0.8 ns, ranges 0.2 to 2.1 ns |
| SmackDown vs. Raw 2009 | 1.72x (1 byte) | 1.55x | -0.5 to +1.5 ns, ranges 0.1 to 2.6 ns |
| Burnout Paradise | 1.82x (8 bytes above, 1 byte below) | 1.18x | +0.3 to +3.2 ns, ranges 0.5 to 7.7 ns |

The new one costs 1 to 1.7 ns more on Sonic's copies of 1 to 64 bytes with the destination above, past the noise there;
Crackdown's and Burnout's ranges are wider than their differences. r3 is worked out after the backward copy only. From
1 KiB on, the median differences go both ways, -8% to +15%, with ranges as large.

**SwitchToFiber** (five passes each): old 79.5 ns a switch (75.8 to 82.7), new 82.1 ns (80.1 to 85.1), +3.3%. Beside it, the
title's recompiled statements: Forza 2 108.6 to 111.2 ns, the native 110.4 to 112.6 in the same program; Far Cry 3 677.5
to 772.0 ns, the native 108.1 to 121.7. Those statements change no host stack, so they switch nothing: they are less
than a switch, and no reference for one.

**asin** (three passes, Crackdown's code): old 11.3 and 12.5 ns, new 14.1 and 14.3 ns (|x| at most 0.5, and above), 1.34x
and 1.39x the title's code. The old one gave a NaN another sign than the title's.

**mbtowc** (three passes, ten titles): 1.8x to 2.1x each title's code, lowest single pass 1.71x. In game it had been 0.6x
(Fable II) and 0.8x (Test Drive Unlimited, 39 calls), with the binding and the clock in each call; not measured again.

Not in this window: _add_exp and wcscpy, below 1x in some titles before.

## SetRenderState_DepthBias and signalling NaNs

Burnout's self-test had 232 calls of 3000 different, the first on 7F800001. The function copies its float with lfs and
stfs. By the Power ISA (Book I, 4.6.2 and 4.6.3) both keep a NaN's bits, so the console stores the input's word. The
recompiled code converts to a double and back, which sets the quiet bit. The native now stores the word itself: before,
it wrote float(double(x)), whose bits depended on whether the compiler folded it.

The self-test keeps those inputs and counts such a call apart, as "expected", when the native has the input's bits in both
words, the title's code has the same bits and the quiet bit, and every other byte and compared register is equal.
`host_d3d_selftest_tests` checks it with wrong natives, and counts the signalling NaNs the case's seed (393978C5) draws: 232
in 3000 calls, as many as Burnout's differences.

The same float copy, through a double, in other D3D natives (listed, not changed):

- `d3d_draw.h` ClearRects: the colour, whose quiet bit is set by hand, and the depth (`float(a.depth)`);
- `d3d_draw.h`, tiling: the resolve's clear depth, stored with `float(depth)` and loaded back for each tile;
- `d3d_draw.h`, tiling: the six viewport floats loaded back from the frame for set_viewport;
- `d3d_state.h` SetViewport and SetViewportFloats: min z and max z.

XAudioFill stores the word itself; only f0, which it leaves as a double, is quiet as the translation makes it. The in-game
verify of DepthBias (`any360_xdk_verify`) has no such count: it would report a signalling NaN as different.
