# XAudio I3DL2 reverb: the lower bound

The native's fastest median over twelve locked runs (six on lane A, six on lane B, five alternating native and
recompiled frames each, `xdk_xaudio_i3dl2_bench_run<N>_lane<A|B>.txt`, the same executable) against the larger of two
floors the same bench measures on the same host:

- the chain floor: the frame's longest recurrence, one multiply-add of the recompiled form (float to double, fused
  multiply-add, back to float: the double rounding the title's code has, so not a float fma) a sample, 256 in a row:
  530-600 ns;
- the operations floor: the frame's floating-point operations counted from the model on the bench's state (17,184
  multiply-adds, 19,406 other float operations), every one of them at the host's vector throughput for independent
  ones (8 floats an AVX2 instruction; a multiply-add as two 4-double fmas with their conversions): 0.137 ns a
  multiply-add and 0.051 ns another operation, 2.78-3.61 us over the runs (noise only adds; the lowest is kept). This
  takes every operation as vectorizable, which the late reverb's sample-by-sample network is not, so it is below any
  real implementation.

The recompiled code over the bound is about 32x (24.5x-31.3x over the runs' own floors): no native of this frame
reaches 100x on this host. The native is 5.3x over the bound (14.8 us): open. Where it goes (lane B stage timer,
scratch): the late reverb's network a sample at a time about a third, its instruction count (loads, byte swaps and
conversions around 66 arithmetic instructions a sample) above its recurrence; the two channels' stages (crossfading
delay, low-passes, tap delays, all-passes) and the tail about half; the outputs and the early mix the rest. Reaching
the bound would mean the channels' stages vectorized across samples with each lane's fusing kept, and the late network
written by hand against its model.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| XAudio I3DL2 reverb | a call, against the recompiled code | 14800.0 | 2777.1 | operations floor 2777.1 ns (17,184 recompiled multiply-adds at 0.137 ns and 19,406 float operations at 0.051 ns, every one at AVX2 vector throughput) over the chain floor 0.58 us (256 dependent multiply-adds); recompiled 88.7 us, at most 32x |
