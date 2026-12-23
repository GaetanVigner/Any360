# Lionhead lhaudio dynamics processor: envelope follower and clamp (Fable II) — step 1 of the whole block

Status: written, not compiled yet. Figures and test outputs come from the slot.

## What the functions are (read from Fable II's decomp and generated code)

- 82C5F810 (952 B) is lhaudio's dynamics processor (compressor / limiter), called by 82C5B2E0 (twice) and 82C5B490
  (which also leads to the noise-shaping block 82C60180): the mixer's output path, the audio thread. It works a block
  in chunks (the samples to the next control update): channel pointers (82C5F1B8), two envelope followers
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
