# XAudio mix: the lower bound

Each row: the native's fastest time over ten locked runs (five on lane A, five on lane B,
`xdk_xaudio_mix_bench_run<N>_<lane>.txt`) and the larger of two floors measured by the same bench on the same memory
(the `model:` lines carry the samples floor):

- the call floor: an empty function taking the call, the lock's words and its four kernel calls, the control word's
  two writes;
- the samples floor: each channel's 256 samples alone through a hand-written AVX2 kernel on host pointers (the byte
  swaps, the fused multiply-add or the multiply, the stores; the gains in registers; no plan, no lock, no scalar
  step), the vector flush mode on around it. Its loops sit at their own bounds: the add loop at the vector pipes
  (llvm-mca on `mix_ramp_loop_avx2.s`, `llvm_mca.txt`: 7.16 cycles for 16 samples on Zen 4, FP0 and FP1 91% busy:
  six byte shuffles, two fused multiply-adds, two adds); the overwrite loop at its gain chain
  (`mix_overwrite_loop.s`: each vector's gain is the last plus the step, rounded each time as the title's code does,
  64 dependent 3-cycle adds a channel; data dependencies 80% of its cycles).

The reference over the bound is 7.3x to 19.0x at every shape: no native reaches 100x on these calls. The native is
within 1.5x of the bound on three shapes (12 entries 145%, overwrite of 6 entries 122%, 6 channels without a matrix
126%) and open on six (155% to 268%). The basis also gives the native's own work timed from a plan made beforehand
(the lock, the entries' scalar steps, the blocks, the stores): the native over it is its plan's checks (about 20 ns a
call), the work over the samples floor is the lock, the scalar steps and the flush mode switches.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| XAudio mix | 1 entries, against the recompiled code | 50.84 | 18.96 | samples floor 18.96 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.04 ns; the add loop 7.2 cycles a 16 samples on Zen 4 (llvm-mca, FP0/FP1 91%); the native's work without its plan 29.60 ns |
| XAudio mix | 2 entries, against the recompiled code | 71.92 | 35.20 | samples floor 35.20 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.11 ns; the add loop 7.2 cycles a 16 samples on Zen 4 (llvm-mca, FP0/FP1 91%); the native's work without its plan 51.37 ns |
| XAudio mix | 6 entries, against the recompiled code | 152.23 | 96.62 | samples floor 96.62 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.13 ns; the add loop 7.2 cycles a 16 samples on Zen 4 (llvm-mca, FP0/FP1 91%); the native's work without its plan 130.46 ns |
| XAudio mix | 12 entries, against the recompiled code | 273.60 | 188.38 | samples floor 188.38 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.13 ns; the add loop 7.2 cycles a 16 samples on Zen 4 (llvm-mca, FP0/FP1 91%); the native's work without its plan 250.65 ns |
| XAudio mix overwrite | 2 entries, against the recompiled code | 108.54 | 69.84 | samples floor 69.84 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.10 ns; the overwrite loop a chain of 64 dependent gain adds a channel (llvm-mca: data dependencies 80% of the cycles); the native's work without its plan 80.45 ns |
| XAudio mix overwrite | 6 entries, against the recompiled code | 252.38 | 206.07 | samples floor 206.07 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.08 ns; the overwrite loop a chain of 64 dependent gain adds a channel (llvm-mca: data dependencies 80% of the cycles); the native's work without its plan 226.72 ns |
| XAudio mix without a matrix | 1 channels, against the recompiled code | 44.02 | 18.87 | samples floor 18.87 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.10 ns; the add loop 7.2 cycles a 16 samples on Zen 4 (llvm-mca, FP0/FP1 91%); the native's work without its plan 24.64 ns |
| XAudio mix without a matrix | 2 channels, against the recompiled code | 59.14 | 34.22 | samples floor 34.22 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.09 ns; the add loop 7.2 cycles a 16 samples on Zen 4 (llvm-mca, FP0/FP1 91%); the native's work without its plan 39.62 ns |
| XAudio mix without a matrix | 6 channels, against the recompiled code | 121.32 | 96.06 | samples floor 96.06 ns (the samples alone through a hand-written AVX2 kernel, the flush mode on around it) over the call floor 4.13 ns; the add loop 7.2 cycles a 16 samples on Zen 4 (llvm-mca, FP0/FP1 91%); the native's work without its plan 101.37 ns |
