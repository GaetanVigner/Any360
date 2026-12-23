# The Lionhead engine's dither and noise-shaping block (task F9a)

Fable II's lhaudio output stage reduces each block of samples to the output's word length. Its block function
82C60180 and that function's FIR 82C62548 take 8.8 s of 60 s on the NVIDIA lane. They run on the audio thread's serial path:
16-thread profile shows 82C62548 at the top of it.

## What the code does (the queue's reading, checked against the recompiled code)

- **82C60180** (state r3, input pointer array r4, output pointer array r5, sample count r6). Its one caller, 82C5B490
  (vtable 0x8200D890 slot 28), passes r4 == r5 (in place). After the call it sets r3, r4 and r5 and calls 82C60458.
- With the state's word at +52 clear, each channel is copied by 82C605D8: float to double to float, backwards when the
  output lies above the input, the count compared unsigned.
- Otherwise, for each channel (the count re-read from +0 each time) and each sample:
  - `shaped = x - y`, where y is the filter's last output (a double kept at +88 + 8c between calls);
  - two draws of the generator (`s = a * s + c` on 32 bits, a, c and s at +60, +64, +68). It is shared by the
    channels, in channel then sample order;
  - `dither = (fma(d2, k, d1 * k) - 1) * step`, where `k = 2^-32 (1 + 2^-32)` (0x8200DD98). This fma is a true one:
    its product is not exact;
  - with +56 set, the dither is 0. **The draws are still consumed** (both are taken before the flag is read);
  - `q` = round half away from zero of `(dither + shaped) * (1 / step)` (82C60140: `trunc(v + 0.5)` or
    `trunc(v - 0.5)`; NaN gives 0x80000000, `>= INT_MAX` gives INT_MAX);
  - the output is `q * step` clamped to `[-1, 1 - step]` and stored as a float. The step is `2 / scale`, with the scale
    a double at +72;
  - the error `float(q * step - shaped)` goes into the channel's filter (+8 + 4c), whose output is the next y. With no
    filter, or with +56 set, y is 0, but with +56 set the filter still runs.
- **82C62548** (44-byte filter: ramp count +8, delay line +12, coefficients +16, steps +20, N +36, index +40).
  - The sum starts from 0.0f. It takes x[index] .. x[N - 1] against h[N] down, then x[0] .. x[index - 1], so the
    oldest error comes first. Each step is a single-precision fma: the exact float product plus the sum, rounded to
    double, then to float.
  - The new error goes to x[index], and the index wraps at N. The output is `fmadds(h[0], e, sum)`.
  - With the ramp count above 0, each coefficient adds its step after its use (h[0] last), and the count goes down by
    one. No code in Fable II sets the ramp count.
- **The filter's real length** is N + 1 taps. N is the table's length - 1 (82C62510 is called with len - 1): 23 for
  11.025 to 44.1 kHz, 31 at 48 kHz, 47 at 8 and 88.2 kHz, 63 from 96 kHz. The "Flat" table has N = 0. The constructor
  allocates 64 + 1.
- **Channels and rate in Fable II.** They are run-time arguments: 82C60400(rate f1, channels r4) is called once by
  82C5B700 (the output object's setup) with the output object's own values, so the decomp does not fix them. The binding's frame report
  now prints the last call's channel count, sample count and taps, so the first run with the native will show them.

## The native

`layer/engines/lionhead/include/any360/engines/lionhead/noise_shaping.h`: `lionhead::NoiseShapeBlock(ctx, memory, build)`.
It is templated on the context, so it runs on the title's `PPCContext` and on `ppc_model::Ctx`.

- **What it runs.** It runs the function's own statements and its four callees' statements. `tools/ppc_model.py` made
  them from the recompiled code, and the constants' addresses come from `NoiseShapingBuild`. Every register (volatile
  ones too), the stack frame with its temporaries, and memory are left as the title's code leaves them.
- **Why it runs them.** The register-flow analysis of the 79 slot-16 call sites found 1062 conservative read paths
  (unknown imports, partial cr0 writes), so it could not prove that callers ignore the volatile registers. Leaving them
  exact costs almost nothing.
- **The fast path.** At the sample loop's head (82C60228), when a channel has more than one sample, `FastSamples`
  runs all of its samples but the last. The FIR runs in its transposed form: each new error `e_n` is added into the
  partial sums of the N outputs it feeds (`P[j] = r(P[j+1] + h[j+1] e)`). These are the same additions in the same
  order as the direct form, each partial sum starting from 0.0. The partial sums are rebuilt from the delay line when
  the run starts.
- **Why it is exact.** A float times a float is exact in a double, so a multiply and an add rounded once give the
  fmadds result.
- **The channel's last sample** runs through the statements, which set the registers and the frame's temporaries.
- **What the fast path declines.** A ramping filter (the statements run those samples until the ramp ends). A sample
  whose writes overlap something another sample reads or writes: the delay line, the coefficients, the filter, the
  generator, the frame's temporaries or the constants. The input and the output may overlap, since each sample reads
  its input before writing its output on both sides. Non-finite coefficients, delay line, step, scale or last output.
- **Where a run stops.** A run stops before a sample whose shaped value or error is not finite, so a NaN payload can
  never depend on operand order. The statements take the rest.
- **Two copies.** It is compiled twice, for hosts with FMA3 and without, with contraction off.
- **`NoiseShapingPlanned`** checks each call:
  - plain memory, at most 8 channels, orders 0 to 64 with the index below N, under 2^20 samples;
  - no data write (outputs, delay lines, ramping coefficients) on what sets addresses: the state's first 56 bytes, the
    pointer arrays, the filters, the constants, the frame.
  - It also gives verify mode the ranges written.
- **Reference model:** `noise_shaping_reference.h`, the direct form, the decomp's reading one load and store at a time.
- **Binding:**
  - `ANY360_ENGINE_BIND_LIONHEAD_NOISE_SHAPE_BLOCK` (`any360/host/engine_natives.h`). It has its own path in
    `engine_natives.cpp`.
  - The usual modes (native, original, verify, skip `LionheadNoiseShapeBlock`). Verify compares every register,
    volatile ones included (r0 to r31, f0 to f31, cr0 to cr7, xer, lr, ctr, the guest's fpscr bits), and every byte
    the plan names.
  - The frame report gives calls, declines, verified/different, and the last call's channels, samples and taps.

## Tests (lot C, round 1)

- `lionhead_noise_shaping_tests` (title-free): 561 cases, 2014 checks, 0 failing. Each case is checked three ways:
  - the native against the model on every byte outside the frame;
  - the native against the native with every sample forced through the statements, on every register and every
    byte;
  - for plain cases, a count of the fast samples, which must equal channels x (count - 1).
  - The cases:
    - orders 0, 1, 2, 3, 23, 31, 47, 63, 64 and random; counts 0 to 300;
    - 1 to 8 channels, the quiet flag, null filters, ramps;
    - layouts: in place, apart, output 4 to 12 bytes below or above the input, output over the delay line, every
      channel into one buffer;
    - inputs: quiet NaNs of distinct payloads, infinities, values near FLT_MAX, denormals with the flush bit set on
      entry, loud coefficients;
    - a delay line with a NaN in it, scales from 1e-310 to 1e300, shaping off;
    - every register drawn at random, upper halves included.
  - A 40-block sequence against the model.
- `lionhead_noise_shaping_builds_tests_fable2`: 561 cases plus 11 block sequences of 20 to 30 blocks (orders 0, 23,
  31, 47, 63; 2 and 6 channels; quiet; a ramp running out), 1762 checks, 0 different. The comparison is against Fable
  II's recompiled 82C60180 with its callees (a `tools/ppc_model.py` model of the generated code, the constants read
  from Fable II's image), on every register and on every laid-out byte, including the frame, the state, the filters,
  the delay lines, the coefficients and the buffers.
- `host_engine_lionhead_noise_tests` (the binding): 60 checks, 0 failing. It covers the native path against the
  statements (all registers and bytes), a nine-channel state left to the title's code, verify mode (0 different, then
  1 for a wrong byte, 1 for a wrong r7, the stand-in's results kept), and the report.
- `lionhead_huffman_image_tests` and `host_engine_lionhead_tests` were run again: 0 failing.

Two bugs were found and fixed on the way:
- A null filter read its coefficients from guest address 0.
- The tests compared MXCSR's exception flags (the sides raise different ones). They now compare the control bits only.

## Bench

`lionhead_noise_shaping_builds_tests_fable2 <image> bench 5`: 256 samples a channel, in place. The original is the
title's recompiled statements through the ABI. Each figure is the median of 5 alternating runs, in ns a call, on lot C
(shared cores: the final lane figures come from the slot).

| Call | Original (run 1) | Any360 (run 1) | Speed (run 1) | Original (run 2) | Any360 (run 2) | Speed (run 2) | Bytes | Allocations |
|---|---|---|---|---|---|---|---|---|
| 2 ch x 256, N 23 | 54061 | 9539 | 5.67x | 47183 | 9175 | 5.14x | 0 | 0 |
| 2 ch x 256, N 31 | 90126 | 10544 | 8.55x | 62369 | 10103 | 6.17x | 0 | 0 |
| 2 ch x 256, N 63 | 143013 | 14111 | 10.14x | 116835 | 12676 | 9.22x | 0 | 0 |
| 6 ch x 256, N 23 | 188731 | 28829 | 6.55x | 177958 | 27376 | 6.50x | 0 | 0 |
| 6 ch x 256, N 31 | 216918 | 31621 | 6.86x | 198081 | 29173 | 6.79x | 0 | 0 |
| 6 ch x 256, N 63 | 424465 | 45108 | 9.41x | 341215 | 38095 | 8.96x | 0 | 0 |

- Both sides use the function's 304-byte frame below r1. The native also keeps 1632 bytes of host locals (the
  coefficients and two rows of partial sums). Neither side allocates.
- A first reading on lot R (non-exclusive, `lionhead_noise_shaping_bench_first_lot_r.txt`) gave 5.2x to 7.9x.
- The native runs at 18 to 29 ns a sample.

## Results on an exclusive lane (cores 8-11, the 20:10 slot, nothing else timed or built)

`lionhead_noise_shaping_bench_lane_run1.txt` and `_run2.txt`: 6 checks each, 0 failing. Figures are ns a call, the
median of 5 alternating runs. The native allocates nothing and uses 0 bytes a call.

| Call | Original (run 1) | Any360 (run 1) | Speed (run 1) | Original (run 2) | Any360 (run 2) | Speed (run 2) |
|---|---:|---:|---:|---:|---:|---:|
| 2 ch x 256, N 23 | 46,153 | 9,078 | 5.08x | 70,758 | 9,797 | 7.22x |
| 2 ch x 256, N 31 | 58,990 | 10,002 | 5.90x | 90,335 | 10,270 | 8.80x |
| 2 ch x 256, N 63 | 99,278 | 13,891 | 7.15x | 119,272 | 14,293 | 8.34x |
| 6 ch x 256, N 23 | 169,570 | 28,533 | 5.94x | 184,279 | 29,347 | 6.28x |
| 6 ch x 256, N 31 | 226,649 | 30,047 | 7.54x | 217,038 | 31,581 | 6.87x |
| 6 ch x 256, N 63 | 400,221 | 40,487 | 9.89x | 382,300 | 40,534 | 9.43x |

- The native agrees within 8% between the two runs. The original varies more (up to 1.5x on 2 channels).
- The suite in the same slot: exit 0, 137 of 137 tests, 0 validation messages on NVIDIA and Radeon (48 runs under
  the layer).
- **The rows stay open against the 100x target:** 5x to 10x. The bound in "Limit (open)" puts 100x out of reach for
  an exact result.
- The suite ran green on 6be1c9e1. The branch was then rebased over data, `tools/xdk_crt.py` and the two generated
  test tables of 2dd66600 (`layer/xdk/tests/d3d_title_layouts.inc` and `d3d_title_binding_layouts.inc`, included by
  `xdk_d3d_state_tests` and `xdk_d3d_binder_variants_tests`). This suite did not cover them.
- Not measured in game yet, and not verified in game (`--any360_xdk_verify`).

## Limit (open)

- These rows are "open": correct and faster, and further from the best bound found than 1.3x.
- Inside one channel, each sample waits on the last through about fifteen dependent floating-point steps: y, then the
  shaped value, the dither add, the scale, the half-away rounding, the conversion to an integer and back, the step,
  the error, its float rounding, h[0] e plus the partial sum, the float rounding, then the next shaped value. That is
  roughly 60 cycles, 12 to 15 ns.
- Channels share only the generator: a linear congruential one with a draw count independent of the data (the quiet
  flag consumes its draws too). Channel c can therefore start from a jump-ahead of 2 x samples x c draws and run
  beside the other channels.

### Step B: channels side by side (dropped)

Step B ran the later channels as lanes, interleaved sample by sample, each from the jumped-ahead generator, and
declined any filter, delay line or buffer shared between channels. It was exact: title-free test 669 cases, 2731
checks, 0 failing (the three overlapping layouts at 0 channels side by side); Fable II through the ABI 669 cases, 1978
checks, 0 different. It was slower than this version on every row, so it was dropped. The code stays on the branch
`lionhead-noise-shaping-f9b-dropped` (4864167f).

Bench, ns a call, 256 samples a channel, in place, median of 5 alternating runs, 0 bytes and 0 allocations on both
sides. One run on lot G, not an exclusive lane (`step_b_channels_side_by_side_lot_g.txt`):

| Row | Original | This version (F9a) | Step B | Step B against F9a |
|---|---|---|---|---|
| 2 ch x 256, N 23 | 49,856 | 10,542 | 12,296 | 0.86x |
| 2 ch x 256, N 31 | 56,933 | 10,327 | 14,335 | 0.72x |
| 2 ch x 256, N 63 | 105,129 | 14,027 | 24,006 | 0.58x |
| 6 ch x 256, N 23 | 156,368 | 29,059 | 39,934 | 0.73x |
| 6 ch x 256, N 31 | 212,003 | 33,001 | 42,108 | 0.78x |
| 6 ch x 256, N 63 | 357,468 | 45,313 | 74,377 | 0.61x |

It loses at 2 and at 6 channels, so limiting it to some channel counts would not save it. The likely cost, not
profiled: the lanes' bookkeeping, and 6 lanes' partial sums spilling to memory (about 3 memory operations a
tap-channel).

A SIMD version was not written. From the chain (latency and ports), it would gain at most 1.0x to 1.15x over the
interleaved scalar form at 6 channels, under the 1.3x needed.

### Bound

This is the best bound we found for an exact result: one rounding to single per tap and sample-by-sample feedback. A
different arrangement could hide the filter differently, so it is not a proof that nothing can do better.

- The filter costs about 1.5 FP uops a tap-channel: about 36, 48 and 96 uops a channel-sample at N 23, 31 and 63. The
  rest of the sample is about 20 uops, on a chain of about 60 cycles. The core issues about 3 FP uops a cycle.
- With the channels interleaved: cycles a sample = max(60, C x (filter + 20) / 3), times 256 samples.
- The clock was not measured on its own. The Ryzen 7 7800X3D reports 4.2 GHz base and boosts to about 5.05 GHz. The
  table uses 4.2 GHz; at 5.05 GHz the bound is 17% lower in ns.
- Measured: this version on the exclusive lane, run 1.

| Row | Bound, cycles | Bound, ns at 4.2 GHz | Measured | Gap | State |
|---|---|---|---|---|---|
| 2 ch x 256, N 23 | 15,360 | 3,660 | 9,078 | 2.5x | open |
| 2 ch x 256, N 31 | 15,360 | 3,660 | 10,002 | 2.7x | open |
| 2 ch x 256, N 63 | 19,712 | 4,690 | 13,891 | 3.0x | open |
| 6 ch x 256, N 23 | 28,672 | 6,830 | 28,533 | 4.2x | open |
| 6 ch x 256, N 31 | 34,816 | 8,290 | 30,047 | 3.6x | open |
| 6 ch x 256, N 63 | 59,392 | 14,140 | 40,487 | 2.9x | open |

Why the rows stay open:

- This version runs the channels one after another, so it pays the 60-cycle chain on every channel-sample. That form's
  own bound, 60 x 256 x C cycles, is 7.3 us for 2 channels and 21.9 us for 6 at 4.2 GHz.
- The native is within 1.24x (2 ch, N 23) to 1.30x (6 ch, N 23) of that bound. At N 63 it is 1.85x (6 ch), because
  the filter is not fully hidden behind the chain.
- Only working across channels can close the rest of the gap. Step B, the one attempt, lost.
- 100x is out of reach by this bound: even at the bound, 6 ch, N 31 is about 25x faster than the original.

## Bind line for Fable II (not applied to the port)

```cpp
#include "any360/host/engine_natives.h"
constexpr any360::engines::lionhead::NoiseShapingBuild kNoiseShaping{
    0x82000DE0, 0x82000CB0, 0x82000CA8, 0x82000D30, 0x82000D28, 0x8200DD98, 0x82000C0C};
ANY360_ENGINE_BIND_LIONHEAD_NOISE_SHAPE_BLOCK(82C60180, kNoiseShaping)
```

The constants are 2.0, 1.0, -1.0, 0.0, 0.5, the draw scale 0x3DF0000000100000, and 0.0f, all checked in Fable II's
image.

## Files

- `lionhead_noise_shaping_tests.txt`, `lionhead_noise_shaping_builds_tests_fable2.txt`,
  `host_engine_lionhead_noise_tests.txt`: test outputs (lot C).
- `lionhead_noise_shaping_bench_run1.txt`, `lionhead_noise_shaping_bench_run2.txt`: bench runs (lot C).
- `lionhead_noise_shaping_bench_first_lot_r.txt`: the first reading (lot R, non-exclusive).
- `lionhead_noise_shaping_bench_lane_run1.txt`, `lionhead_noise_shaping_bench_lane_run2.txt`: the exclusive lane's runs.
- `step_b_channels_side_by_side_lot_g.txt`: step B against this version and the original (lot G, one run, not
  exclusive).
