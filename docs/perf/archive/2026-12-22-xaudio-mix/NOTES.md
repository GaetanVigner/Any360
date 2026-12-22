# 2026-12-22: XAudio's mix of one voice into another, native (`xdk::XAudioMix`)

Crackdown's city route spent 17.2 ms of a core a second in `sub_82A4B7C8` (10 K calls a second,
titles/crackdown/HOT_FUNCTIONS.md): half in the mix ramp Any360 already had (`XAudioMixRamp`, bound), half in the
function's own recompiled code: the lock, the matrix walk, the scalar steps, the overwrite mode, the copies and clears.
This step makes the whole function native, once for every title.

## The function

The same steps in three builds, found by their masked instructions (`F:\Crackdown\scratch\xaudio-mix\tools\find_mix.py`,
not kept): Crackdown `sub_82A4B7C8`, The Simpsons Game `sub_82C3DC08`, Test Drive Unlimited `sub_826B5240`
(db/xdk_seed.json "XAudio mix"). They differ in stack slots, the order of the unlock's stores (TDU) and the lock's
address (Crackdown 0x82D2AF58, The Simpsons Game 0x82E2D980, TDU 0x82C20700); the constants it loads (0, 1, 2, 3, 4,
1/256) are the same in the three images. What it does is in `layer/xdk/include/any360/xdk/xaudio_mix.h`'s header
comment: the destination's format step in mode 1, XAudio's lock (IRQL raised, the kernel spinlock taken unless the
thread owns it, a recursion count), then the matrix (each entry's 256 samples ramped from the gain now to the gain
wanted, added in mode 0, overwritten in the other modes, or the channel cleared) or, without a matrix, channel to
channel, then the lock given back.

## How it is made

- `xaudio.h`: the mix ramp's loop is now `MixRampStart` / `MixRampLoop` / `MixRampLoopAvx2`, which the bound
  `XAudioMixRamp` kernels and the new mix both call (the kernels keep their last group in line for the registers they
  leave); `xdk_xaudio_tests` unchanged and green.
- `xaudio_mix.h`: `XAudioMixPlanned` (every check before the first write), `XAudioMixLock` / `XAudioMixUnlock` (the
  lock's words, the kernel calls through a `Kernel`), `XAudioMixLocked` (the matrix and mode read again under the
  lock; the steps of every entry with the scalar unit's flush mode off, then the blocks with the vector unit's on, the
  host's control word written only where the mode changes; one body for AVX2 and one for AVX, the block loops in
  line), clears and copies through `XMemSet` / `XMemCpy`.
- `xaudio_mix_reference.h`: the model, an element at a time, the flush mode switched where the title's code switches
  it, the scalar round trips through double written out.
- `any360/host/xdk_natives.h` `XAudioMix(ctx, base, original, lock, fill_step)`: the binding; the kernel calls are the
  title's own imports (`__imp__KeRaiseIrqlToDpcLevel`, `KeAcquireSpinLockAtRaisedIrql`,
  `KeReleaseSpinLockFromRaisedIrql`, `KfLowerIrql`) with r1 at the function's frame; verify and bench modes compare
  the destination's samples, the matrix's gains, the destination's channel count, the lock's words, r3 and the flush
  mode (Function::kXAudioMix, "XAudio mix").

## Tests

- `xdk_xaudio_mix_tests`: 6,000 random calls (modes 0, 1, 2; 1-16 entries, channels 0-8 with channels out of range;
  no matrix; the same voice twice; format errors; the lock free or held by the thread; the flush mode on or off at
  entry and other rounding modes; denormals, infinities, quiet and signalling NaNs in the samples and gains; ramps
  whose step is a denormal) on the 128-bit and the 256-bit paths against the model: every byte, r3, the control word,
  the kernel calls in order; twelve kinds of declined call leave memory and the lock untouched and call nothing.
  42,720 checks, 0 failing.
- `xdk_xaudio_mix_original_tests` (built where Crackdown's generated code is, like `xdk_crt_limit_bench_check`):
  Crackdown's `sub_82A4B7C8` with every function it calls, its recompiled statements made into a model at build time
  by `tools/ppc_model.py`, run through the PowerPC ABI (r1, r3-r5, r13; its constants, XMemSet's and XMemCpy's step
  globals and its lock at the build's addresses; its kernel imports the same kernel), against the native and the
  model: 2,900 calls (410 format errors), then 400 calls with samples off 16 bytes, 8,701 checks, 0 failing.
- `host_xdk_xaudio_mix_tests`: the binding (`XAudioMixNative`, `RunXAudioMixSlow`) on a guest arena, the kernel
  imports as stand-ins, the title's function a stand-in running the model: 200 native calls (every byte, r1, r3, the
  flush mode, four kernel calls, the lock free after), two declines (nothing written, nothing called, registers as
  given), verify (0 different for the same result, 1 for a wrong byte, the title's result standing, the lock free) and
  bench. 1,626 checks, 0 failing.
- Found on the way:
  - a rewrite of the locked phase gave the ramp's start the step a sample instead of the step a vector; both tests
    failed on it before the fix (1,010 and 503 failures);
  - samples that do not start on 16 bytes: the title's `lvx` / `stvx` drop an address's low four bits, the native
    loaded and stored at the address itself. The test with the source or destination at +4, +8 or +12 failed first
    (191 failures in 400 calls); the plan now declines such calls (the title's code runs them; the in-game bench's
    count of calls left to the functions' own code says whether any occur);
  - verify and bench put the lock's words back between the two sides; without the lock held around them another
    XAudio thread could take it or change a gain in between. `RunXAudioMixSlow` now takes the lock (as the thread's
    own, recursive) around both sides.

## Benchmark

`xdk_xaudio_mix_bench` (fastest of 7 runs in each process), ten processes alternating lane A (cores 0x0F00) and lane
B (cores 0xF000) under the machine lock (`xdk_xaudio_mix_bench_runs.ps1`, `xdk_xaudio_mix_bench_run<N>_<lane>.txt`):

| Shape | Reference (ns) | Native (ns) | Model (ns) | Speed | Native lane A / B (ns) | Call floor | Samples floor | Bound | Native / bound | Reachable | Work without the plan | Verdict |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| XAudio mix, 1 entries | 351.5 | 50.8 | 583.0 | 6.9x | 50.8 / 50.9 | 4.04 | 19.0 | 19.0 | 268% | 18.5x | 29.6 | open |
| XAudio mix, 2 entries | 641.4 | 71.9 | 1157.7 | 8.9x | 71.9 / 72.5 | 4.11 | 35.2 | 35.2 | 204% | 18.2x | 51.4 | open |
| XAudio mix, 6 entries | 1808.1 | 152.2 | 3473.2 | 11.9x | 152.2 / 152.5 | 4.13 | 96.6 | 96.6 | 158% | 18.7x | 130.5 | open |
| XAudio mix, 12 entries | 3569.8 | 273.6 | 6914.5 | 13.0x | 273.6 / 274.0 | 4.13 | 188.4 | 188.4 | 145% | 19.0x | 250.7 | limit < 100x |
| XAudio mix overwrite, 2 entries | 541.1 | 108.5 | 1057.4 | 5.0x | 108.6 / 108.5 | 4.10 | 69.8 | 69.8 | 155% | 7.7x | 80.5 | open |
| XAudio mix overwrite, 6 entries | 1512.3 | 252.4 | 3128.3 | 6.0x | 252.4 / 255.5 | 4.08 | 206.1 | 206.1 | 122% | 7.3x | 226.7 | limit < 100x |
| XAudio mix without a matrix, 1 channels | 342.4 | 44.0 | 570.4 | 7.8x | 45.6 / 44.0 | 4.10 | 18.9 | 18.9 | 233% | 18.1x | 24.6 | open |
| XAudio mix without a matrix, 2 channels | 617.4 | 59.1 | 1131.0 | 10.4x | 60.2 / 59.1 | 4.09 | 34.2 | 34.2 | 173% | 18.0x | 39.6 | open |
| XAudio mix without a matrix, 6 channels | 1739.6 | 121.3 | 3415.3 | 14.3x | 122.6 / 121.3 | 4.13 | 96.1 | 96.1 | 126% | 18.1x | 101.4 | limit < 100x |

Fastest of the ten runs a column; lane A and lane B agree within 4%. No run found a difference between the
reference and the native on its first call (no `DIFFERENT`). The runs' own `work floor` and `bound` columns are
the native's work without its plan and the larger of it and the call floor; the table above and LIMITS.md take the
samples floor instead, which no version of the function can go below.

- Reference: Crackdown's recompiled function and callees as `tools/ppc_model.py` writes them (the build's own
  statements, the same code the title runs, without ReXGlue's function table between them; its frame and saved
  registers included). The in-game measure (`--any360_xdk_bench=true`) times ReXGlue's compiled original itself, after
  the binding lands.
- Model: the hand-written reference, printed apart.
- 0 bytes and 0 allocations a call on every side.

## The bound (LIMITS.md)

- Samples floor (`samples floor` in the runs' `model:` lines): each channel's samples alone through a hand-written
  AVX2 kernel on host pointers (the byte swaps, the fused multiply-add or the multiply, the stores; the gains in
  registers; no plan, no lock, no scalar step), the vector flush mode on around it. The add loop is bound by the
  vector pipes: llvm-mca (`llvm_mca.txt`, `mix_ramp_loop_avx2.s`) gives 7.2 cycles for 16 samples on Zen 4 (FP0/FP1
  at 91%: six byte shuffles, two fused multiply-adds, two adds), 4.3 on Alder Lake, so 115 cycles a 256-sample
  channel on this machine. The overwrite loop is bound by its gain chain (`mix_overwrite_loop.s`): each vector's gain
  is the last one plus the step, rounded each time as the title's code does, 64 dependent adds of 3 cycles
  (llvm-mca: data dependencies 80% of the cycles; the order is the result, so it does not split).
- Call floor: an empty function taking the call, the lock's words and its four kernel calls, and the same two control
  word writes.
- Bound = the larger. The reference over the bound is under 100x at every shape (7.3x to 19.0x): 100x is out of reach
  for any native, so the rule's verdict is the limit where the native is within 1.5x of the bound: three of the nine
  shapes (12 entries 145%, overwrite of 6 entries 122%, 6 channels without a matrix 126%). The six others stay open
  (155% to 268%).
- Where the rest goes, from the `Work without the plan` column (the native's own work timed from a plan made
  beforehand: the lock with its kernel calls, each entry's gains read and steps made with the scalar flush mode off,
  the blocks with the vector flush mode on, the gains stored): the plan (every check before the first write) costs
  about 20 ns a call (one entry: 50.8 against 29.6 ns; a breakdown outside the bench: plan 19.7 ns, lock and unlock
  2.6 ns, work 32.4 ns), and the work sits 5% to 56% over the samples floor (the lock, the per-entry scalar steps and
  the flush mode switches). Both weigh most on the smallest calls.

## XAudioReverb

Not reached here. Its native is 27 us a frame (2026-11-19-reverb-context-registers), bound by its instruction count:
932 instructions an iteration of its per-sample loop (155 cycles at 6 a cycle) against a longest recurrence of 22
cycles (chains.py), while a sample takes about 500 cycles (27 us / 256 at about 4.8 GHz): about 3x that floor. Reaching that floor means the loop rewritten by hand against its model (the next
step that archive names), not a measure of the current native; its proof stays open.

## Left

- The in-game check in Crackdown (the binding patch in `F:\Crackdown\scratch\xaudio-mix\crackdown-xaudio-mix.patch`,
  not applied): `--any360_xdk_verify=true` over the city route, 0 different, then `--any360_xdk_bench=true`.
- The Simpsons Game and Test Drive Unlimited bindings (their lock addresses above, XMemSet's step global of each
  build).

## Fix: the flush mode the mix leaves (with the I3DL2 reverb's, 0.1.1033 or later)

The recompiled `sub_82A4B7C8` saves f26-f31 through `__savefpr_26` on entry and restores them through
`__restfpr_26` before its only return; ReXGlue's helpers begin with `stfd` / `lfd`, emitted behind
`ctx.fpscr.disableFlushMode()`. Every call therefore returns with the flush mode off, format errors included.
`ppc_model`'s `SaveFpr` / `RestFpr` did not turn it off, so the model, the hand-written reference and the native all
left it on after a mix without a matrix (and as entered on a format error). Now the model's helpers turn it off,
`xdk::XAudioMix` and `reference::XAudioMix` end with it off on every path, and `xdk_xaudio_mix_original_tests`
(the title's own code against both) checks it. The same cause gave the I3DL2 reverb's 39,003 of 39,003 calls
different in Fable II (`docs/perf/archive/2026-12-22-xdk-audio-82CD6010/NOTES.md`). The test's report no longer
reads guest memory at an address it did not find different (it crashed on a difference in the control word only).
