# XAudio I3DL2 reverb, the Fable II / SvR 2009 / Burnout Paradise build (2026-12-22)

Fable II's `sub_82CD6010` cost 6.2% of its CPU. It is XAudio's I3DL2 reverb: one frame of 256 samples, two channels
in, four out, its state in line (0x4B9D0 bytes). It is the same function as Crackdown's `82A4DCF0` (already native as
`xdk::XAudioReverb`, a generated leaf), not the mix (`82A4B7C8`) and not a wrapper of a kernel export. The task's SvR
2009 address, `0x8275DD78`, is the same build.

## Identity

The frame, per input channel (state offsets from r3): a crossfading delay of 16384 samples (two taps, faded by
0.0002 a sample), two one-pole low-passes, a three-tap delay (512), an all-pass of 128 samples (its position back
to 0 each frame), a three-tap delay (2048), all-passes of 256 (in place) and 512 (into another buffer), a two-tap
delay (1024). Then the early reflections of each channel mixed with the other's, the late reverb's network one sample
at a time (16 delay lines, 10 two-sample histories with a flag picking which is read, over 100 state words), four
all-passes of 512, two crossfading delays of 256, and the outputs (dry and wet mixed for the first two, the wet tails
at twice the level for the other two, 4-float vectors with VMX's flush mode).

The input mode (state +100): 1 both channels from input 0, 2 both from input 1, else one each. Outputs: r5's first,
second, fourth and fifth pointers. The caller's word at r1+20 gets r3.

## Titles and builds

Found by signature (frame of 17,9xx bytes, `lwz r11,100(r30)` / `cmpwi cr6,r11,2`, the stage calls at the same state
offsets), each with its ten stages:

| Title | Address | Build (by its statements, constants' addresses aside) |
|---|---|---|
| Fable II | 0x82CD6010 | A |
| WWE SmackDown vs. Raw 2009 | 0x8275DD78 | A |
| Burnout Paradise (game module, base 0x88000000) | 0x886A4538 | A |
| Burnout Paradise (launcher module) | 0x825D6298 | A |
| Crackdown | 0x82A4DCF0 | B (XAudio reverb, xdk::XAudioReverb) |
| Forza Motorsport 2 | 0x823EFE68 | B |
| The Simpsons Game | 0x82C50660 | C |
| Test Drive Unlimited | 0x826B2260 | D |
| Sonic the Hedgehog | 0x82562E70 | D |
| Mirror's Edge | 0x82826620 | E |
| GTA IV | 0x8216EC60 | E |

Not found: Call of Duty: Black Ops, Split/Second, Far Cry 3 (none of the stage offsets anywhere). Need for Speed:
Most Wanted has XAudio's I3DL2 parameter code (`sub_828619C0`, `sub_82863628` write the state's +0x47B0 / +0x47B4,
two of the early mix's gains) but no frame function of this shape.

The builds differ in how their compiler fused multiplies and adds, stage by stage and lane by lane of the unrolled
loops (stage 1: Crackdown 13 adds / 11 multiply-adds / 14 multiplies, The Simpsons Game 18 / 6 / 19, Fable II
12 / 12 / 13), so a bit-exact native is one build's. This one is build A's.

## The native

`layer/xdk/include/any360/xdk/xaudio_i3dl2.h`: `xdk::XAudioI3dl2Planned` (the call's plan: inputs, outputs, what it
writes; declines memory that is not plain, buffers not 16-byte aligned, buffers over the state or over the title's
stack frame (0x4800 bytes below r1 up to the caller's word), a state under that frame, and delay positions from
which a frame would write past its line) and `xdk::XAudioI3dl2Reverb` (one frame). The stages are written as
functions (CrossfadeDelay, LowPass2, TapDelay3, AllPass, AllPass128, TapDelay2, EarlyMix, LateReverb, OutputMix) on
the guest state (big-endian, in place), the stack's work buffers as host arrays. Allocates nothing.

The late reverb's 16 delay lines run one of two ways, chosen each frame from their taps: when every tap reaches no
sample the frame writes before reading it (0, or a frame or more back, modulo the line), each tap's 256 samples are
loaded (byte-swapped, vectorized) before the loop and the line's 256 writes stored after it (`BlockRing`); else the loop
reads and writes the guest's memory sample by sample as the title does (`GuestRing`). Its 52 coefficients are held as
doubles (`Coef`: a float's product with a float is exact in double, so the multiplies and multiply-adds give the float
operations' bits without converting the coefficient at each use). Both measured on lane B with a stage timer
(`stage_time.cpp`, `stage_time_near.cpp`): the late reverb 6.9 -> 4.9 us with the lines in blocks, the frame 15.9 ->
14.0 us, before the coefficients.

Bit-exactness rules followed:
- fmuls / fadds / fsubs: the host's float operation, same operand order (the recompiled code's double then float
  rounding gives the same bits).
- fmadds: `float(fma(double a, double b, double c))`, two roundings like the recompiled code (not `fmaf`: the test
  case 24929 * 673 + 2^-30 gives 16777216 here, 16777218 with one rounding). The frame is compiled twice:
  `FrameFma` (target avx2, fma, movbe: one `vfmadd` a multiply-add, guest loads and stores byte-swapped by `movbe`),
  chosen when the host has them, and `FramePlain` (any x86-64: the C library's `fma`); the same bits.
- Each lane of the build's unrolled loops keeps its own fusing (CrossfadeDelay's first stretch: lane 0
  `fma(b, fade, a * w)`, lanes 1-3 `fma(a, w, b * fade)`; LowPass2's first lane; EarlyMix's lane 1 of every 8).
- `#pragma clang fp contract(off)` in every stage: no fusing the build did not do.
- Flush-to-zero off for the scalar stages, on for the output vectors; the frame leaves it on (csr | 0x8040).
- fctidz as the recompiled code has it (NaN -> 0x8000000000000000, saturating).
- Reads before writes per sample in every delay line, unmasked writes where the title's are unmasked (the plan keeps
  them in the line), the copy path's 4 floats past the frame read and written on.

The positions rule: the title's delay positions start at 0 and move by whole frames (256 a frame, masked), so every
unmasked write stays in its line. A position from which a frame would write past the line (pos > length - 256;
the 128-sample all-pass's must be 0, the 256-sample lines' too) makes the plan decline; the original runs.

## Proof: bit-exact

`xdk_xaudio_i3dl2_tests` (CTest): the native against Fable II's recompiled code (its model,
`any360/xdk/xaudio_i3dl2_reference.h`, generated by `tools/ppc_model.py` from Fable2Rewrite's `sub_82CD6010` and its ten
stages, with the build's constants planted at their image addresses): every byte of the state, the four outputs and the
caller's word, nothing written outside the plan, the control word; 660 frames in 120 sequences, with and without the FMA
unit, input modes 0-2, outputs laid over the inputs (in place, and crossed), histories' flags drawn, positions whole
frames (sequences of 10) and anywhere the plan takes (single frames), reverbs dying out into denormals entered with
flush off and on: 0 different. The crossfading delays' paths are counted and each must run (16384-sample lines: fade
runs out 83/81, copy 49/63, linear 131/116, masked 397/400; the 256-sample lines have no linear paths). 1348 checks, 0
failing (`tests.txt`; with the late lines both ways: 343 frames sample by sample, 317 in blocks). The model gives the
same bits over other stack bytes (its work buffers are written before they are read), so the native's host buffers are
equivalent.

Cross-build (`cross_build.cpp`, output `cross_build.txt`; it needs the titles' generated sources: each title's own
recompiled code as its model, its own image at its base, 108 frames each): SvR 2009 0 different, Burnout Paradise game
module 0, launcher module 0, Fable II 0; Crackdown, Forza 2, The Simpsons Game, Test Drive Unlimited, Sonic, Mirror's
Edge, GTA IV: every frame (or 106 of 108) differs (their fusing): not bound there.

## Bench

`xdk_xaudio_i3dl2_bench` (each frame timed on its own, native and recompiled runs alternating, 2,000 frames a run,
5 runs a process; the recompiled side is Fable II's code as its model, compiled at -O2 like the other models), six
processes a lane under the machine lock (lane A cores 8-11, lane B cores 12-15), the same executable (hash
41C207D03EF2C622 stamped in each file). The bench's state has the late lines' taps a frame or more back (lines in
blocks); the same native with taps under a frame (lines sample by sample) is the `near taps` row. ns a frame, over the
30 runs of a lane (average of averages, median of medians, average 10% / 1% lows, process CPU%):

| Lane | Side | Average | Median | 10% low | 1% low | CPU% |
|---|---|---:|---:|---:|---:|---:|
| A | recompiled | 91,032 | 88,700 | 93,457 | 136,553 | 99.2 |
| A | native | 15,684 | 15,150 | 16,447 | 22,103 | 99.6 |
| A | native, near taps | 17,097 | 16,750 | 17,550 | 22,133 | 91.3 |
| B | recompiled | 93,992 | 88,900 | 103,393 | 142,753 | 99.4 |
| B | native | 16,447 | 15,450 | 17,173 | 26,617 | 99.1 |
| B | native, near taps | 18,251 | 16,700 | 20,750 | 37,017 | 92.3 |

5.8-6.0x on the median in every run (best rows 14.8 us against 88.7 us, 5.99x). Allocations: 0 B in 0 a call (22,000
timed calls a process). Before the late lines' blocks and coefficients (`before/`, the same bench without them and
with the older scalar floor lines): 16.5-16.7 us, 5.2-5.4x.

Verdict (LIMITS.md): 100x is out of reach. The frame's operations at the host's vector throughput (every one of them
taken as vectorizable) cost 2.8 us against the recompiled frame's 88.7 us: at most about 32x for any native here. The
native at 14.8 us is 5.3x over that bound: open, not a limit.

## XAudio mix in Forza 2 and Sonic the Hedgehog

Asked on the way (the mix, `xdk::XAudioMix`, landed on main as 0.1.1019): the mix ramp's caller in each title is the
mix. Forza 2 `sub_823F29A8` (lock 0x829F102C) has Crackdown's statements, Sonic the Hedgehog `sub_82565760` (lock
0x82D3B048) Test Drive Unlimited's, constants' and globals' addresses masked (`mix_compare.txt`): same calls (format
steps, KeRaiseIrqlToDpcLevel, KeAcquireSpinLockAtRaisedIrql, the mix ramp twice, XMemSet, XMemCpy, the release and
KfLowerIrql). Their recompiled code, like Test Drive Unlimited's, turns the console's two `vmaddfp` into a multiply
then an add where Crackdown's keeps them fused; the native is fused (the console's and Crackdown's), so on those titles
it can differ from the recompiled code by the second rounding, as the mix ramp's seed note already says for Test Drive
Unlimited. Added to the "XAudio mix" seed record; not run against those titles' models here.

## Binding (title repositories not edited here)

Per-title notes in `F:\Crackdown\scratch\xdk-audio-82CD6010\<title>.md`:

    Fable II:              ANY360_XDK_BIND(82CD6010, XAudioI3dl2Reverb)
    SvR 2009:              ANY360_XDK_BIND(8275DD78, XAudioI3dl2Reverb)
    Burnout Paradise game: ANY360_XDK_BIND(886A4538, XAudioI3dl2Reverb)

The host handler (`layer/host/rexglue/src/xdk_natives.cpp`, `XAudioI3dl2Reverb`, function "XAudio I3DL2 reverb")
has the native, verify (`--any360_xdk_verify`: both sides on the plan's writes, flush mode compared) and bench modes;
declined calls run the original. The in-game check (0 different) and measure are the ports' next step.

## Fix: the flush mode the frame leaves (0.1.1033 or later)

Fable II in game (0.1.1023, Radeon lane B, Bowerstone, `--any360_xdk_verify=true --any360_xdk_unchecked=true`,
`F:\Crackdown\scratch\port-fable-2\i3dl2-verify.log`): 39,003 of 39,003 calls different, every one on the register
check "flush mode" only; the bytes written were the same. The bench in the same run: 137.2 -> 25.7 µs (5.3x).

Cause: every build's frame returns through `__restfpr_14` (`bl` before its `b __restgprlr_14`), and ReXGlue's
recompiled `__restfpr_N` / `__savefpr_N` begin with `lfd` / `stfd`, which it emits behind
`ctx.fpscr.disableFlushMode()`. The recompiled frame therefore returns with the flush mode off. `ppc_model`'s
`RestFpr` / `SaveFpr` did not do it, so the model returned flush on (its last vector loop's), the native was written
to match the model (`csr |= flush`), and the unit tests, which do compare the control word with the model's, passed.

Fix, generic (all five builds end the same way; checked in each title's model):
- `ppc_model.h`: `SaveFpr` and `RestFpr` turn the flush mode off, as the recompiler's helpers do. This also corrects
  `xdk::XAudioReverb` (Crackdown 82A4DCF0, built from the model), which left flush on the same way; its handler did
  not compare the flush mode at all and now does.
- `xaudio_i3dl2.h`: `XAudioI3dl2Reverb` leaves the flush mode off.
- New `host_xdk_xaudio_i3dl2_tests`: the handler in native and verify modes, the title's function a stand-in running
  the model; the flush mode the context ends with compared, entered with it off and on. On the code before the fix
  it fails (see below); after, 0 different.

On the console `lfd` / `stfd` do not touch the VSCR's NJ bit (it is the vector unit's): leaving flush off is the
recompiler's behaviour, which is the oracle here, not the console's. Noted for the CPU handler: ReXGlue turns the
flush mode on and off around scalar and vector instructions (`enableFlushMode` / `disableFlushMode`), so the mode a
function returns with depends on its last floating-point instruction, here the register restore helper.
