# XAudio's natives for every build at hand: I3DL2 reverb builds B-E, the mix with split vmaddfp

Any360 0.1.1035 (the flush-mode fix, pushed on its own first) and this change on top of it.

## What is covered now

| Native | Title | Address | Build / form | vmaddfp | Evidence (against the title's own recompiled code) |
|---|---|---|---|---|---|
| XAudio I3DL2 reverb | Fable II | 82CD6010 | A | split | 504 frames, 0 different (build A, as before) |
| XAudio I3DL2 reverb | SvR 2009 | 8275DD78 | A | split | 504 frames, 0 different |
| XAudio I3DL2 reverb | Crackdown | 82A4DCF0 | B | fused | 252 frames, 0 different (Crackdown stays bound to XAudio reverb) |
| XAudio I3DL2 reverb | Forza 2 | 823EFE68 | B | split | 504 frames, 0 different (build A's native: 439 differ) |
| XAudio I3DL2 reverb | The Simpsons Game | 82C50660 | C | split | 504 frames, 0 different (477 before) |
| XAudio I3DL2 reverb | Test Drive Unlimited | 826B2260 | D | split | 504 frames, 0 different (500 before) |
| XAudio I3DL2 reverb | Sonic the Hedgehog | 82562E70 | D | split | 504 frames, 0 different (500 before) |
| XAudio I3DL2 reverb | Mirror's Edge | 82826620 | E | split | 504 frames, 0 different (487 before) |
| XAudio I3DL2 reverb | GTA IV | 8216EC60 | E | split | 504 frames, 0 different (487 before) |
| XAudio mix | Crackdown | 82A4B7C8 (lock 0x82D2AF58) | 63e8b39cada4 | fused | 2,900 calls, 0 different |
| XAudio mix | Forza 2 | 823F29A8 (lock 0x829F102C) | 63e8b39cada4 | split | 2,900 calls, 0 different (fused native: 608 differ) |
| XAudio mix | Sonic the Hedgehog | 82565760 (lock 0x82D3B048) | 6680a9cf33a9 | split | 2,900 calls, 0 different (608 before) |
| XAudio mix | Test Drive Unlimited | 826B5240 (lock 0x82C20700) | 6680a9cf33a9 | split | 2,900 calls, 0 different (608 before) |
| XAudio mix | The Simpsons Game | 82C3DC08 (lock 0x82E2D980) | ea7c60587986 | split | 2,900 calls, 0 different (608 before) |
| XAudio mix | Fable II | 82CD8F58 (lock 0x83337070) | 0a862906a1ba | split | 2,900 calls, 0 different (608 before) |
| XAudio mix | SvR 2009 | 82760980 (lock 0x82CDB0D0) | 0a862906a1ba | split | 2,900 calls, 0 different (608 before) |
| XAudio mix | Mirror's Edge | 82824990 (lock 0x8310CAC0) | faeab78459ce | split | 2,900 calls, 0 different (608 before) |
| XAudio mix | GTA IV | 8216D7E0 (lock 0x8314749C) | 1054028bcd37 | split | 2,900 calls, 0 different (608 before) |
| XAudio mix ramp | Crackdown, Forza 2, Sonic, TDU | 82A4B6A0, 823F2880, 82565638, 826B50B8 | 998385676ef6 | fused / split | 2,000 ramps each (memory and r3-r11, v0-v13, v29-v31), 0 different (split titles: 1,888 differ with the fused ramp) |

"Before" is the native as it was on main: the I3DL2 native knew build A only; the mix and its ramp were fused only.
"0 different" counts two NaNs as the same value; see "NaN payloads" below (25-27 of the 2,900 mix calls of each split
title differ only there; none of Crackdown's).

The other builds' mix ramps (The Simpsons Game 82C3DA80, Fable II 82CD8E38, SvR 2009 82760860, Mirror's Edge
82824D10, GTA IV 8216DBB0) have other statements than the native ramp (their fingerprints differ): they are not bound
and stay their own code. The ramp is only called by the mix, so with the mix bound they run only on a declined call.

## One native a function, parameterised by build

- `xdk::VectorMultiplyAdd { kFused, kSplit }` (xaudio.h): `detail::MultiplyAdd<kSplit>` is the fused multiply-add or
  a multiply then an add. The mix ramp (`XAudioMixRamp(memory, x, madd)`), the mix's first gains and blocks
  (`XAudioMixPlan::madd`, `XAudioMixPlanned(..., madd)`) take it; the loops are templates on it, so each form compiles
  to its own straight code (no branch a sample).
- `xdk::XAudioI3dl2Build { kA..kE }` (xaudio.h) and `i3dl2::Form` (xaudio_i3dl2.h): each crossfading delay's fade
  per segment and remainder (`Fade::kB` = fma(b, fade, a*w), `kA` = fma(a, w, b*fade), `kSplit` = a*w + b*fade), the
  low-pass's by-8 lane, the tap delay's operand order and the late reverb's sums, as each build's recompiled stages
  have them. `XAudioI3dl2Planned(..., build, madd)`; the frame is a template on its form and on fused or split
  vectors, chosen once a call.
- Host handlers: `ANY360_XDK_BIND_XAUDIO_MIX(address, lock, fill_step, kFused|kSplit)`,
  `ANY360_XDK_BIND_XAUDIO_I3DL2(address, kA..kE, kFused|kSplit)` and
  `ANY360_XDK_BIND_WITH(ramp, XAudioMixRamp, VectorMultiplyAdd::kSplit)`.

How the forms were found: `tools/ppc_model.py` models of each title's reverb stages and frame (the stage list in
`xdk_xaudio_i3dl2_builds_tests.cpp`'s CMake list), compared statement by statement with registers renamed by first
use; then each form proven by the cross-build test. Build D's tail crossfade was first guessed with its second
remainder as `kA`; TDU's stage sub_826B1C28 (its second remainder loop `fmuls f11,f11,f13; fmuls f10,f10,f0; fadds`)
shows the plain form for the linear tail and `kB` for the remainder: the test went from 360 frames different to 0.

## Tests (registered with the suite, built where each title's generated code and image are)

- `xdk_xaudio_i3dl2_builds_tests_<title>` (9 titles): the title's frame modelled from its own recompiled code by
  `tools/ppc_model.py` at build time, run on the title's image, against the native with that title's build and
  vmaddfp: three input modes x 8 sequences x 10 frames, 24 frames with positions anywhere, reverbs dying out in
  silence entered with flush off and on, fma on and off; every byte of the state, the four outputs, the caller's word
  and the flush mode it leaves. Also counts how many frames build A's native would give differently ("before").
- `xdk_xaudio_mix_builds_tests_<title>` (9 titles): 3,000 random calls of the scenario (`xdk_xaudio_mix_scenario.h`:
  specials in samples and gains, format errors, both locks' paths), the title's mix modelled from its code with its
  lock, XMemSet and ramp, against `xdk::XAudioMix` with the title's vmaddfp: every byte but the stack frame, r3, the
  control word, the kernel calls; and 2,000 ramps against the title's ramp where it is bound. Counts what the other
  vmaddfp form would give.
- `tools_xaudio_bindings_tests`: the generator's unit checks and, with `--titles`, its findings for every title
  against the CMake lists the tests prove.
- `host_xdk_xaudio_i3dl2_tests` (with the flush-mode fix): the handler in native and verify modes.

## The cross-build check, before and after

| | before (main as it was) | after |
|---|---|---|
| I3DL2 reverb, Forza 2 (B split) | 439 of 504 frames differ | 0 |
| I3DL2 reverb, The Simpsons Game (C) | 477 of 504 | 0 |
| I3DL2 reverb, TDU and Sonic (D) | 500 of 504 | 0 |
| I3DL2 reverb, Mirror's Edge and GTA IV (E) | 487 of 504 | 0 |
| I3DL2 reverb, Crackdown (B fused) | 225 of 252 | 0 |
| XAudio mix, eight split titles | 608 of 2,900 calls (fused) | 0 (25-27 NaN payloads) |
| XAudio mix ramp, Forza 2 / Sonic / TDU | 1,888 of 2,000 ramps (fused) | 0 |

## Forza 2 0x823EFE68 ("XAudio reverb", 106 of 108 frames different)

It is build B, the same statements as Crackdown's 82A4DCF0; the only difference is that Forza 2's recompiled code
splits the frame's vmaddfp (the outputs' mix) where Crackdown's fuses it. `xdk::XAudioReverb` is Crackdown's code
made into one leaf, fused: so it differs on Forza 2. `XAudioI3dl2Reverb(kB, kSplit)` gives Forza 2's bits (504 of 504
frames); the seed's "XAudio reverb" keeps Crackdown only and Forza 2 moved to "XAudio I3DL2 reverb".

## NaN payloads

Where both operands of an add or a multiply are NaNs, x86 gives the first source operand's NaN, and LLVM treats fadd
and fmul as commutative: which NaN comes out depends on the order the compiler put the operands in, in the title's
recompiled code as in the native. The split titles' recompiled `_mm_add_ps(_mm_mul_ps(a, b), c)` comes out with `c`'s
NaN where the native's gives the product's (FFC00000 against 7FC00001: a gain of inf - inf times a sample, added to a
NaN destination sample). That is not an operation order the PowerPC code fixes (the console takes frA, frB, frC in
that order, which neither side follows), so the tests count two NaNs as the same value and report such calls apart.
In game the verify mode still compares bytes exactly; NaN samples in a mix are not expected, but a difference there
would read as FFC00000 against another NaN.

## Codegen findings for the CPU handler (local_0407861f)

Recorded here, not changed (the recompiled code stays the oracle):

1. vmaddfp split. Every title's recompiled code but Crackdown's turns `vmaddfp vD,vA,vB,vC` into
   `_mm_add_ps(_mm_mul_ps(vA, vB), vC)` (two roundings); the console's vmaddfp rounds once, as Crackdown's
   `simde_mm_vmaddfp` does. Sites met here: the mix's first gains (Forza 2 sub_823F29A8 two `vmaddfp v0,v0,v12,v13`;
   the same in Sonic sub_82565760, TDU sub_826B5240, The Simpsons Game sub_82C3DC08, Fable II sub_82CD8F58, SvR 2009
   sub_82760980, Mirror's Edge sub_82824990, GTA IV sub_8216D7E0), the mix ramp's four (Forza 2 sub_823F2880
   `vmaddfp v9,v7,v1,v9`, `v7,v6,v31,v4`, `v8,v8,v29,v2`, `v6,v5,v30,v3`; Sonic sub_82565638, TDU sub_826B50B8), the
   reverb frame's output mix (Fable II sub_82CD6010's last loop: `vmaddfp v5,v0,v8,v13`, `v4,v0,v9,v12`,
   `v3,v0,v7,v11`, `v2,v0,v6,v10`; the same loop in every other build's frame). So these titles' audio differs from the console's by the second rounding.
2. Flush mode around the save and restore helpers. `__savefpr_N` and `__restfpr_N` begin with `stfd` / `lfd`, which
   the recompiler emits behind `ctx.fpscr.disableFlushMode()`: a function that saves f14-f31 returns with the host's
   FTZ/DAZ off whatever its vector code set. On the console the scalar loads and stores do not touch the VSCR's NJ bit.
   It was the cause of the I3DL2 reverb's 39,003 of 39,003 in-game differences (fixed on Any360's side in 0.1.1035).
3. NaN propagation. The recompiled code does not keep the PowerPC's NaN priority (frA, then frB, then frC); it is
   whatever operand order LLVM chose (above).

## Binding notes

`F:\Crackdown\scratch\xaudio-builds\<title>.md` (forza2, sonic06, tdu, simpsons, fable2, svr2009, mirrorsedge, gta4,
crackdown): the lines `tools/xaudio_bindings.py <title>` writes, how the lock is supplied, the flags. The generator
finds the mix (by its KeRaiseIrqlToDpcLevel call, vmaddfp and the mix's +25/+26 fields), its lock, ramp, XMemSet and
step global and its vmaddfp form, and the reverb (its 17,6xx-18,0xx frame and ten stages), and writes a line only for
the forms proven here (`MIX_FORMS`, `MIX_RAMP_FORMS`, `I3DL2_BUILDS`); any other form gets a comment.

## Bench

Each title's own image and recompiled code against the native with that title's build and vmaddfp: the reverb a
frame (2,000 frames a run), the mix a call of eight entries added (2,000 calls a run); six runs a lane, each
alternating native and recompiled, capped at 2,000 calls and 60 s a run (90 s killed from outside); lane A = lot G
(cores 0x0F00), lane B = lot R (the small 2-core profile). Medians of the runs' figures; the timer's resolution is
100 ns. Raw outputs: `bench_lane<A|B>_<native>-<title>.txt`; the table: `bench_table.md`. Sonic's reverb and TDU's
mix share builds benched here (TDU's reverb, Sonic's mix). Verdicts in LIMITS.md: limit (24-51x is all any native
can win) and open.

| Lane | Native | Title | Runs | Recompiled avg / median / 10% low / 1% low (ns) | CPU% | Any360 avg / median / 10% low / 1% low (ns) | CPU% | Speed (median) | B / allocs a call |
|---|---|---|---:|---|---:|---|---:|---:|---|
| A (lot G) | XAudio I3DL2 reverb | crackdown | 6 | 114259 / 108200 / 151000 / 167250 | 99 | 18918 / 15700 / 24500 / 27250 | 106 | 6.89x | 0.00 / 0.0000 |
| A (lot G) | XAudio I3DL2 reverb | fable2 | 6 | 122702 / 113600 / 156600 / 172150 | 99 | 22187 / 23450 / 25000 / 29800 | 93 | 4.84x | 0.00 / 0.0000 |
| A (lot G) | XAudio I3DL2 reverb | forza2 | 6 | 122782 / 128450 / 154000 / 165700 | 100 | 20818 / 22050 / 25750 / 30050 | 98 | 5.83x | 0.00 / 0.0000 |
| A (lot G) | XAudio I3DL2 reverb | gta4 | 6 | 129181 / 141100 / 154600 / 164600 | 102 | 22122 / 21650 / 26250 / 30500 | 97 | 6.52x | 0.00 / 0.0000 |
| A (lot G) | XAudio I3DL2 reverb | simpsons | 6 | 120657 / 123200 / 149000 / 167600 | 100 | 20533 / 17950 / 24700 / 30300 | 101 | 6.86x | 0.00 / 0.0000 |
| A (lot G) | XAudio I3DL2 reverb | tdu | 6 | 123770 / 133150 / 156050 / 168350 | 98 | 21468 / 21300 / 25850 / 31100 | 97 | 6.25x | 0.00 / 0.0000 |
| A (lot G) | XAudio mix | crackdown | 6 | 3812 / 4000 / 4250 / 4600 | 96 | 445 / 450 / 500 / 600 | 95 | 8.89x | 0.00 / 0.0000 |
| A (lot G) | XAudio mix | fable2 | 6 | 3547 / 3600 / 4100 / 4550 | 94 | 590 / 600 / 700 / 800 | 89 | 6.00x | 0.00 / 0.0000 |
| A (lot G) | XAudio mix | forza2 | 6 | 3805 / 3850 / 4150 / 5200 | 91 | 477 / 500 / 550 / 650 | 90 | 7.70x | 0.00 / 0.0000 |
| A (lot G) | XAudio mix | gta4 | 6 | 3739 / 3750 / 4100 / 4400 | 112 | 536 / 500 / 600 / 700 | 90 | 7.50x | 0.00 / 0.0000 |
| A (lot G) | XAudio mix | mirrorsedge | 6 | 3668 / 3550 / 4000 / 4550 | 125 | 491 / 500 / 600 / 700 | 90 | 7.10x | 0.00 / 0.0000 |
| A (lot G) | XAudio mix | simpsons | 6 | 3728 / 3650 / 4050 / 4550 | 92 | 482 / 500 / 600 / 700 | 87 | 7.30x | 0.00 / 0.0000 |
| A (lot G) | XAudio mix | sonic06 | 6 | 3320 / 3050 / 4150 / 4550 | 70 | 428 / 400 / 500 / 600 | 100 | 7.62x | 0.00 / 0.0000 |
| B (lot R) | XAudio I3DL2 reverb | crackdown | 6 | 112952 / 109600 / 144500 / 162050 | 98 | 20829 / 22300 / 26000 / 30600 | 116 | 4.91x | 0.00 / 0.0000 |
| B (lot R) | XAudio I3DL2 reverb | fable2 | 6 | 143328 / 151450 / 162000 / 175250 | 98 | 23856 / 24850 / 26300 / 31900 | 93 | 6.09x | 0.00 / 0.0000 |
| B (lot R) | XAudio I3DL2 reverb | forza2 | 6 | 137130 / 143050 / 154850 / 170700 | 103 | 24065 / 24150 / 25500 / 31100 | 86 | 5.92x | 0.00 / 0.0000 |
| B (lot R) | XAudio I3DL2 reverb | gta4 | 6 | 133680 / 139800 / 155200 / 166750 | 96 | 23250 / 24100 / 25850 / 30950 | 97 | 5.80x | 0.00 / 0.0000 |
| B (lot R) | XAudio I3DL2 reverb | simpsons | 6 | 129872 / 133650 / 149800 / 182950 | 103 | 22112 / 22550 / 25400 / 32350 | 93 | 5.93x | 0.00 / 0.0000 |
| B (lot R) | XAudio I3DL2 reverb | tdu | 6 | 133252 / 145100 / 154800 / 172100 | 103 | 24615 / 24600 / 25750 / 30150 | 86 | 5.90x | 0.00 / 0.0000 |
| B (lot R) | XAudio mix | crackdown | 6 | 3822 / 4050 / 4300 / 4500 | 123 | 500 / 500 / 600 / 700 | 89 | 8.10x | 0.00 / 0.0000 |
| B (lot R) | XAudio mix | fable2 | 6 | 3485 / 3650 / 3850 / 4250 | 70 | 480 / 500 / 600 / 600 | 93 | 7.30x | 0.00 / 0.0000 |
| B (lot R) | XAudio mix | forza2 | 6 | 3880 / 4000 / 4150 / 4500 | 114 | 526 / 500 / 600 / 700 | 88 | 8.00x | 0.00 / 0.0000 |
| B (lot R) | XAudio mix | gta4 | 6 | 3694 / 3800 / 4100 / 4350 | 127 | 516 / 500 / 600 / 650 | 88 | 7.60x | 0.00 / 0.0000 |
| B (lot R) | XAudio mix | mirrorsedge | 6 | 3298 / 3450 / 4200 / 4400 | 103 | 474 / 400 / 600 / 700 | 94 | 8.62x | 0.00 / 0.0000 |
| B (lot R) | XAudio mix | simpsons | 6 | 3624 / 3550 / 4000 / 4300 | 87 | 590 / 600 / 700 / 700 | 93 | 5.92x | 0.00 / 0.0000 |
| B (lot R) | XAudio mix | sonic06 | 6 | 3760 / 4000 / 4200 / 4650 | 71 | 450 / 450 / 600 / 700 | 125 | 8.89x | 0.00 / 0.0000 |

`tools/perf_index.py` reads these outputs (`bench_lane*_*-*.txt`, `build_rows`): one row a native and title build in
docs/perf/FUNCTIONS.md ("<title> build, against the recompiled code"), joined to LIMITS.md.
