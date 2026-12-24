# Lionhead lhaudio dynamics processor: envelope follower and clamp (Fable II) — step 1 of the whole block

Status: on main since 0.1.1324, tests on Fable II's own code 0 failing; the in-game verify is still to run.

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

## What 82C5F810's callers read after it returns (read, 2026-12-24)

82C5F810 has three call sites in Fable II's generated code. Two are in 82C5B2E0 (0x82C5B33C and 0x82C5B528,
fable2_recomp.127.cpp). One is in 82C5B490 (0x82C5B52C, fable2_recomp.226.cpp). It is also in the function table
(fable2_init.cpp), but no other code takes its address. Its arguments are r3 (the processor, loaded from the owner +
196), r4, r5 (the sample buffer, owner + 232 in 82C5B2E0) and r6.

The liveness pass is `F:\Crackdown\scratch\fn-handler\f29\callers.py` (read only). It is f28's pass with the caller's
return reading what the PowerPC ABI keeps across a call: r1, r2, r13-r31, f14-f31, v14-v31, v64-v127, cr2-cr4, lr,
and r3, r4, f1 and v2 as possible return values. The same rule applies to every callee summary. For each call site, it
lists the volatile registers (r0, r3-r12, f0-f13, v0-v13, v32-v63, cr0, cr1, cr5-cr7, ctr, xer, the flush mode)
that are read after the call before being written again, intersected with what 82C5F810 may write.

| call site | volatile registers read after the return |
|---|---|
| 82C5B2E0, first call | f1, v2, xer.so, flush mode |
| 82C5B2E0, second call | f1, v2, xer.so, flush mode |
| 82C5B490 | f1, v2, xer.so, flush mode |

None of those four is a real use:

- **f1 and v2** are live only as the callers' own return values. They pass untouched through every later call down to
  the return. Both callers end with a call to 82C60458, which does not always write f1 (it writes f0 and f11-f13), so
  neither 82C60458 nor the callers return a float or a vector. The callers have no direct caller: they are reached
  only through the title's pointer table, so the ABI's "a void function's f1 is dead" is inferred, not shown.
- **xer.so** is read by every compare statement (`compare(..., ctx.xer)` copies SO into the CR field). Program-wide,
  one function writes it (sub_82CBA43C), and it is not in 82C5F810's call tree (50 functions). The block leaves SO
  as it found it.
- **The flush mode:** every floating-point use after the call sets it first. 82C5B490 statement 72 does
  `disableFlushMode()` before its compares, 82C5B2E0 has no floating-point statement, and 82C60458 sets it before
  each use. Each callee reached after the call (82C5DE68, 82C60638, 82C605D8, 82C60180, 82C60458) reads only
  r3-r6 at entry, besides the same f1, v2, xer.so and flush mode.

No caller reads r3 after the call: the block's return value is not used.

The pass with every return reading every register (as the verify compares them) instead lists all of cr0, cr1, cr5,
cr7, ctr, f0-f13, r0, r6-r12, v0-v13, v32-v63 and xer at the three sites. That comes from that convention, not from
the callers' code.

**Result:** the callers read none of the volatile registers 82C5F810 writes. The block's exit contract under the ABI:

- every byte of guest memory the block writes (the processor's state, the sample buffers);
- r1, r2, r13-r31, f14-f31, v14-v31, v64-v127, cr2-cr4 and lr as at entry;
- xer.so untouched;
- the stack below r1, which the callers never read before a later call writes it.

This revises the section above for the whole block. Its "simple form refuted" holds only under the verify's
convention. Inside a native block, the callees need only their memory effects and the values the block itself
consumes.

## The whole block: design (no code before step 1's bench)

- **Native and binding.** `lionhead::DynamicsBlock(Guest g, const DynamicsBuild& b, uint32_t processor, uint32_t a4,
  uint32_t buffer, uint32_t a6)`, bound at 82C5F810 (`ANY360_ENGINE_BIND_LIONHEAD_DYNAMICS_BLOCK(82C5F810,
  kDynamics)`). It reads r3-r6 and writes guest memory and nothing else. The binding saves and restores nothing,
  because the native touches no guest register. r3 is left as the title leaves it (one store), which costs nothing.
- **Reads and writes.**
  - Reads: the processor's state at r3 (detector and envelope states, thresholds, ratio, attack and release
    coefficients, gain, the per-channel filter state 82C62210 keeps, min/max trackers, the control-update counter and
    chunk position), the channel count, the buffers, and the build's constants (`DynamicsBuild`: 0x8200DE18,
    0x82000C0C, 0x82000CB0, plus what the rest of the tree reads).
  - Writes: the same state fields and the samples in place, as the title's statements do: same words, same order of
    rounding.
  - The field offsets come from reading the 50 functions, one struct per build.
- **Callees taken in (all of the call tree, inline, no guest dispatch):**
  - the peak 82C5F1B8 and the envelope follower 82C613D0 (twice; step 1's fast path);
  - the per-channel filter 82C62210 with 82C61898, 82C61B28, 82C61D78, 82C61FC8, 82C61950 and the copy 82C605D8;
  - 82C5ECE0 with 82C5EC70 and 82C5EC38, 82C5E698/E730/E7D8 and 82C5EB78;
  - the min/max tracking 82C5F330, the gain 82C606E8 and the clamp 82C5F2D8 (step 1);
  - the helpers 82C5DB00-82C5DE68, 82C5F0A8-82C5F0F8, 82C5F440, 82C5F610 and 82C61888;
  - memcpy 82CA30E8 as xdk::CrtMemcpy;
  - `__savegprlr`/`__restgprlr`/`__savefpr`/`__restfpr` are left out (no guest frame).

  82C5DE68, 82C5F440, 82C5F0E8, 82C61888 and 82C605D8 have other callers too; those keep calling the title's
  functions.
- **Exactness.**
  - Singles computed as the title does: double operations rounded once to single for `fmuls`, `fsubs` and `fmadds`,
    compares on doubles, `(float)(1.0 / channels)`.
  - Non-finite values are the open point. x86 and PowerPC give different NaN payloads and signs, so the block checks
    at entry that the state and the samples are finite and within a bound that keeps every intermediate finite. If
    not, it runs the title's code (a decline, counted in the report).
  - Whether such a bound exists for the filter's recursion is the first thing to settle when the code is read whole.
    If it does not, the decline must snapshot the state and buffers instead.
- **Tests.**
  1. `lionhead_dynamics_tests`: the native against `dynamics_reference.h` (the statements as a C++ model) on random
     states.
  2. `lionhead_dynamics_builds_tests_fable2`: the native against Fable II's recompiled sub_82C5F810 through the ABI.
     - Inputs: random processor states and buffers; 1-6 channels; 1-1024 samples; chunk boundaries and control
       updates inside the block; silence, full scale, denormals, values at the thresholds and the decline's edges.
     - Compared: every byte of guest memory the original writes above r1, plus r1, r2, r13-r31, f14-f31, cr2-cr4, lr
       and xer.so.
     - Not compared, by this section: the volatile registers and the bytes below r1. The test lists them.
  3. The verify mode in game: the title's block and the native on copies of the same state, compared the same way.
  4. The bench: one block, 2 and 6 channels, at the chunk and block sizes the frame report gives, against the title's
     82C5F810 (ns, bytes and allocations a call).
- **Order.** Step 1's bench first (envelope and clamp, in its slot). Then read the 50 functions' state layout and
  settle the non-finite bound, then write the block, its reference and its tests.

## Bench on 0.1.1324 (2026-12-24, 9 alternating runs, cores 4-7)

Every row: `bench-0.1.1324.txt`. 0 bytes and 0 allocations a call on both sides. An untimed game held the Radeon
meanwhile.

| Function (channels x samples) | Original (ns) | Any360 (ns) | Speed |
|---|---|---|---|
| Envelope mode 0 6x1 | 64.8 | 67.2 | 0.96x |
| Envelope mode 0 6x3 | 128.8 | 136.7 | 0.94x |
| Envelope mode 0 6x4 | 166.2 | 116.6 | 1.43x |
| Envelope mode 1 6x8 | 311.9 | 155.1 | 2.01x |
| Envelope mode 0 6x64 | 2206.1 | 446.1 | 4.95x |
| Envelope mode 0 6x256 | 8688.2 | 1503.4 | 5.78x |
| Clamp 6x1 | 68.0 | 69.6 | 0.98x |
| Clamp 6x8 | 253.8 | 94.8 | 2.68x |
| Clamp 6x64 | 1576.3 | 191.9 | 8.21x |
| Clamp 6x256 | 6074.6 | 481.0 | 12.63x |

15 of the 72 rows are at 0.94-0.99x, all at 1 to 3 samples a call: the envelope is bound only if the real calls are
larger, which the verify's report line gives.
