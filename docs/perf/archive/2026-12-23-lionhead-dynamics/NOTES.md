# Lionhead lhaudio dynamics processor: envelope follower and clamp (Fable II) — step 1 of the whole block

Status: written, not compiled yet. Figures and test outputs come from the slot.

## What the functions are (read from Fable II's decomp and generated code)

- 82C5F810 (952 B) is lhaudio's dynamics processor (compressor / limiter), called by 82C5B2E0 (twice) and 82C5B490
  (which also leads to the noise-shaping block 82C60180): the mixer's output path, the audio thread. It works a block
  in chunks (the samples to the next control update): the chunk's peak and where it is (82C5F1B8: the largest
  magnitude over the channels from the running peak, and the first sample index holding it), two envelope followers
  (82C613D0), the gain, a filter per channel (82C62210), 82C5ECE0, the min/max tracking (82C5F330), the gain applied
  (82C606E8), the control update at a chunk's end; then the clamp (82C5F2D8) over the whole block.
- Profile before F9a (port-fable-2 ab-20261223-0242-G, defaults), own ms: 82C613D0 1,533; 82C5F2D8 604; 82C5F1B8 480;
  82C606E8 318; 82C5F330 91; 82C5ECE0 78; 82C5F810 itself 108; total under 82C5F810 4,236.
- 82C627E0 and 82C60140 (the generator and the rounding) are called only from 82C60180 (two calls and one in
  fable2_recomp.126.cpp's sub_82C60180, no other reference in the generated code); Fable II binds 82C60180
  (src/engine_natives.cpp), and the native never declines, so every call goes through F9a's block.

## Order of the work

The whole block 82C5F810 is the target. The envelope follower and the clamp are half of its time and come first, as
natives of their own (bound at their addresses: the processor calls them through the guest's dispatch, so they run
native inside the title's 82C5F810 until the block is taken whole). Next: 82C5F1B8, 82C606E8, 82C62210, 82C5F330,
82C5ECE0, then 82C5F810 whole on the caller's context as F9a.

## Exactness (from the generated code)

- Envelope: the detector's compares on the singles' doubles; the mean square's sum `fmadds` (double fma, then single);
  the scale `(float)(1.0 / channels)`; the detector's `fmuls` and the step's `fsubs` (double, then single); the step
  `fmadds`; the floor compare on doubles. The fast path computes the same: a product of two singles is exact in a
  double, so the double sum rounded once is the fused result, and a double rounded to single once is the single
  operation. It stops before a non-finite detector, step or result (NaN payloads are left to the statements).
- Clamp: compares in double against f1 and -f1; the fast path compares singles, so it runs only when f1 is a single
  (exact in float); otherwise the statements take every sample.
- Both: the call's last sample runs through the function's statements, which leave the registers.

## Bind lines for Fable II (not added to the port)

    constexpr any360::engines::lionhead::DynamicsBuild kDynamics{0x8200DE18, 0x82000C0C, 0x82000CB0};
    ANY360_ENGINE_BIND_LIONHEAD_ENVELOPE(82C613D0, kDynamics)
    ANY360_ENGINE_BIND_LIONHEAD_CLAMP(82C5F2D8)

## The verify / frame report line

The report gives each function's last call's channels and samples and the most samples a call had (the chunk and
block sizes for the bench); verify's "differs" line gives the call's channels and samples.

## Bench

`lionhead_dynamics_builds_tests_fable2 <image> bench`: each detector and the clamp, 2 and 6 channels, 1, 4, 16, 64 and
256 samples a call; rows not faster than the title's code are counted. A call of 1 sample runs only the statements
(plus the plan check), so it is not expected to be faster: those rows say how often such calls matter once the
report gives the real sizes.

## Taking 82C5F810 whole: what a callee leaves in the registers (read, 2026-12-23)

The question: may the block's callees run in a form that only gets memory and return values right? Checked by a
liveness pass over the generated statements (F:\Crackdown\scratch\fn-handler\f28\live.py, read only): at each call
site in 82C5F810 and in 82C62210, the registers read on some path before being written again, the block's return
counting as reading every register (the verify compares them all), intersected with what the callee may write.
Callees' summaries come from their own statements, recursively. Result (floating-point, condition and carry included):

- 82C5F1B8: r8, r31, fpscr. 82C613D0 (first): f8, r8, fpscr; (second): cr0, f8-f12, r6, r8, r9, xer.ca.
- 82C62210: cr0, ctr, f0-f13, r1, r6-r10, r27-r31, xer.ca. 82C5ECE0: ctr, f0-f13, r0, r1, r3-r7, r9, r12, r29-r31.
- 82C5F330: cr0, cr6, f0, f13, r8-r11, xer.ca. 82C606E8: cr0, cr6, f0, f3-f13, r7-r11, r28-r31, xer.ca.
- In 82C62210: 82C61898, 82C61B28 (twice), 82C61D78, 82C61FC8, 82C61950, 82C605D8 each leave several of f0-f13,
  r4-r11, cr0, cr6, xer.ca live.

Part of this is the pass being conservative (registers a callee saves and restores, such as r31 and r27-r31, count as
written; 82C5EC70's summary is everything), but not all of it: a volatile register a callee writes and nothing after
it writes again reaches the block's return, and with the return reading every register it is live. The callees of
the chunk loop run in every chunk, but 82C62210's own callees depend on its state (82C61B28, 82C61D78, 82C61FC8,
82C61950 or the copy), so a register one of them leaves in an early chunk can survive to the return. So the simple
form is refuted for an exact exit; each callee keeps an exact form instead: its statements on the context with a fast
path for all its samples but the last (step 1's design), run inline by the block's own statements (no guest dispatch,
the plan checked once a block). The cost against the simple form is one sample of statements a call.

Other callers (generated code): 82C5DE68 also from 82C5B2E0 (7 calls); 82C5F440 also from 82C5F470 and 82C5F708;
82C5F0E8 also from 82C5F470; 82CA30E8 (memcpy) from about 35 functions; 82C61888 also from 82C5F768; 82C605D8 also from
82C5B490 and 82C60180. The others are called from the block only (82C62210's callees from 82C62210 only). The block
runs its callees inline, so those other callers keep calling the title's functions; nothing changes for them.

Stack: the block's own frame and its callees' frames below it are written as the title writes them (the statements
store the same words); the verify and the tests compare the bytes below r1 down to the deepest callee frame (the block's
frame plus its callees' save areas), none left out.
