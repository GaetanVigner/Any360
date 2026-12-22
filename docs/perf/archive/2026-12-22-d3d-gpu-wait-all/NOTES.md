# 2026-12-22: the D3D GPU wait step in every title: where it is, its forms, spinning against sleeping

Every wait of the XDK D3D runtime for the GPU (BlockOnFence, BlockUntilIdle, room in the ring, a query's result) is a
loop in its caller around one function, the wait's step (docs/NATIVE_FUNCTIONS.md, "The D3D runtime's GPU wait").
Recompiled, its db16cyc pauses do nothing and the caller's loop spins a processor for as long as the GPU needs:
Split/Second's main thread is 72% `sub_888E0A70` under `sub_888E5A18` (cpu-perf-handler), and Fable II's step
was 23.8% of the processor before its port bound it. Any360's native `D3dGpuWaitStep` (`xdk_natives.h`) runs the
step's own code, then, while the step says the wait goes on, sleeps on the GPU's progress count
(`xdk::D3dGpuWait`, at most `any360_d3d_wait_longest_us`, 2 ms). It reads no device field, so it needs no
`d3d_layout.json`: the builds below differ only in the step's own code, which stays the title's.

This folder is the proof for the native across every build of the step: where each title has it, what differs
between the builds, every form run with and without the sleep, and the processor time and wake latency of a wait,
spinning against sleeping. Finding and binding the step at build time is `tools/xdk_crt.py`'s
(`any360_bind_xdk_crt`), from the CPU perf handler's change, not this folder's.

## Where each title has it

Read from each title's generated code (the PowerPC in its comments) on 2026-12-22. The step's fixed points in every
build: the device from the state's first word; the device's stop flag (`lbz`, `rlwinm.`, a branch to the return of
0); the time from `lwz T,256(r13)`, `lwz U,88(T)` kept in the state; the ring's read pointer through a device word,
kept in the state's +8; the hang check against the kept time; returns of 1 and 0. Device offsets move between builds
(stop flag +10433 to +11069, read pointer's word +10384 to +11024).

| Title | Code image | Step | Build | Form here | Stop flag | Read pointer's word | Callers looping on it | Can bind |
|---|---|---|---|---|---|---|---|---|
| Crackdown | default | `0x826BBEE0` | pause-memory-5000ms | stop | +10813 mask 4 | +10768 | 5 | no: the port hooks it itself (`GpuPoll`); sleeps only with `--any360_gpu=true` (default false) |
| Test Drive Unlimited | default | `0x826737B8` | pause-memory-5000ms | stop | +10801 mask 2 | +10768 | 8 | yes, bound by hand; sleeps only with `--any360_gpu=true` (default false) |
| Split/Second (SPLITSECOND1.DLL module) | splitsecond1 | `0x888E0A70` | pause-ctr+priority-5000ms-retry | retry | +10941 mask 2 | +10896 | 7 | only from inside the module: an executable binding does not reach a DLL module's code |
| Split/Second (SKIPPER.DLL module) | skipper | `0x9804B778` | pause-ctr+priority-5000ms-retry | retry | +10941 mask 2 | +10896 | 6 | only from inside the module |
| Burnout Paradise | default | `0x825C1FD8` | pause-addic-5000ms-retry | retry | +10941 mask 2 | +10896 | 6 | yes |
| Burnout Paradise (BURNOUTUPDATE module) | burnoutupdate | `0x88690510` | pause-addic-5000ms-retry | retry | +10941 mask 2 | +10896 | 6 | only from inside the module |
| Far Cry 3 | default | `0x83657888` | pause-ctr+priority-word-retry | word | +11069 mask 2 | +11024 | 7 | yes |
| GTA IV | default | `0x829CFED0` | pause-memory-5000ms | stop | +10941 mask 2 | +10896 | 6 | yes |
| Forza Motorsport 2 | default | `0x82369340` | pause-memory-5000ms | stop | +10813 mask 4 | +10768 | 5 | yes |
| Fable II | default | `0x82B9BF90` | pause-addic+priority-5000ms-retry | retry | +10941 mask 2 | +10896 | 6 | yes, bound by hand |
| Sonic the Hedgehog (2006) | default | `0x8253EA08` | pause-memory-5000ms | stop | +10809 mask 2 | +10768 | 4 | yes |
| Need for Speed: Most Wanted | default | `0x825A5B20` | caller-pause-2000ms | caller | +10433 mask 4 | +10384 | 8 | yes, but a shape check for eight db16cyc and 5000 ms misses it |
| SmackDown vs. Raw 2009 | default | `0x82257958` | pause-addic+priority-5000ms-retry | retry | +10941 mask 2 | +10896 | 6 | yes (the same body as Fable II and Mirror's Edge); its port does not run any360_bind_xdk_crt |
| The Simpsons Game | default | `0x82452018` | pause-memory-5000ms | stop | +10941 mask 2 | +10896 | 10 | yes, bound by the port (`ring_wait.cpp`) |
| Mirror's Edge | default | `0x827FF5D0` | pause-addic+priority-5000ms-retry | retry | +10941 mask 2 | +10896 | 6 | yes, bound by hand |
| Call of Duty: Black Ops | default | `0x824B3F38` | pause-ctr+priority-5000ms-retry | retry | +10941 mask 2 | +10896 | 6 | yes, bound by hand |

Builds of the step (the pause forms do the same thing recompiled: nothing):

- `pause-memory-5000ms`: eight db16cyc in a count of 4 kept on the stack, 5000 ms hang check, the hang handler
  then 0 (Crackdown, Test Drive Unlimited, Forza 2, Sonic, The Simpsons Game; GTA IV the same with other registers).
- `pause-addic[+priority]-5000ms-retry`: the count in a register (`addic.`), with `cctpl` / `cctpm` around the pause
  in the later builds; the hang handler's 0 restarts the hang count and the wait goes on (Burnout Paradise, Fable II,
  Mirror's Edge, SvR 2009).
- `pause-ctr+priority-5000ms-retry`: the count in ctr (`mtctr` / `bdnz`) (Black Ops, Split/Second's two modules).
- `pause-ctr+priority-word-retry`: the same, the time-out read from a word of the title (Far Cry 3).
- `caller-pause-2000ms`: the 2005 runtime (Need for Speed: Most Wanted): no pause in the step at all; its callers
  pause (100 single db16cyc, the count on the stack) between two steps and look at their word after; the kept time
  at +4 instead of +12; a 2000 ms hang check whose path is inline (it logs, sets the stop flag, returns 0).

Not GPU waits, with eight or more db16cyc in the D3D runtime's range: Split/Second `sub_888E11E0` and Far Cry 3
`sub_83658318` (a spin on a 64-bit lock word with `ldarx` / `stdcx.`), Burnout Paradise `sub_8259B178` (16 db16cyc
in its frame limiter).

What a binding at build time has to know:

- Guest DLL modules: Split/Second's D3D runtime is in SPLITSECOND1.DLL (`generated/splitsecond1`, the profiled
  spin) with a second copy in SKIPPER.DLL; its `default.xex` has none. Burnout Paradise has a copy in its update
  module. A module is its own shared library: an `ANY360_XDK_BIND` in the executable does not replace the module's
  `sub_<step>`, and the native linked into the module would see its own `GraphicsBound()` (false) and never sleep.
  The module needs a binding that calls the executable's handler (a working one, `ANY360_MODULE_XDK_BIND` with a
  table the executable exports, was written and set aside for the CPU perf handler's change).
- SvR 2009's step has the same body as Fable II's and Mirror's Edge's; its port does not run `any360_bind_xdk_crt`.
- Need for Speed: Most Wanted's step has no db16cyc and a 2000 ms check: a shape keyed on the pause misses it.
- Hand bindings that would clash with a generated one: Test Drive Unlimited and Fable II (`src/xdk_natives.cpp`),
  Mirror's Edge and Black Ops (their own `sub_<step>` calling `D3dGpuWaitStep`), The Simpsons Game (`ring_wait.cpp`),
  Crackdown (its own hook `GpuPoll`).
- The step sleeps only while the graphics are on Any360 (`--any360_gpu=true`; Crackdown's and Test Drive
  Unlimited's ports default to false). `--any360_xdk_verify=true` has nothing to compare for it (its own code plus a
  sleep); the in-game check is the log's `Any360 d3d: GPU wait steps in 10 s: N (S slept, T of them to the time-out)`.

## Every form, with and without the sleep (`xdk_d3d_wait_forms_tests`)

`layer/xdk/tests/xdk_d3d_wait_forms_tests.cpp` (ctest `xdk_d3d_wait_forms_tests`) transcribes the step of each of the
four behaviours (stop: Crackdown's; retry: Black Ops'; word: Far Cry 3's; caller: Need for Speed: Most Wanted's)
from the recompiled PowerPC onto big-endian guest memory, with each build's offsets, and runs it as
`D3dGpuWaitStep` runs it (the step, then `D3dGpuWait::Sleep` on the GPU's progress while it returns nonzero) and
alone, as the recompiled title does:

- every path of the step (the device stopping, the read pointer moved, not moved, idle, the hang with the handler's
  1 and 0): the same bytes and the same r3 on both sides, and a step returning 0 never sleeps;
- 2,000 BlockOnFence waits a side, raced against a GPU thread writing the read pointer and the fence at random
  moments: every wait ends on its fence, none on a step's 0, no sleep reaches its time-out (no wake lost).

112 checks, 0 failing (bench/tests.txt). The transcription stands for the title's code; the binding keeps the
title's own step, so what this proves is the binding's side: sleeping between two steps changes nothing any form
computes.

## Spinning against sleeping

`xdk_d3d_wait_forms_tests --bench`: for each form and a GPU busy 100 us, 1 ms and 5 ms a wait (400, 400 and 100
waits), the waiting thread's processor time a wait (its cycles, `QueryThreadCycleTime`, at the rate measured on the
thread), the steps a wait, and the wake latency (the GPU thread's write to the caller's return), spinning (the
step alone) and sleeping (the native). Six runs a lane under the machine lock, the side that goes first alternating
from run to run; medians over the runs. Raw outputs in bench/.

### Lane A (cores 4-7), 6 runs, spin and native alternating which goes first

| Form | GPU busy a wait | Spin: processor a wait | Native: processor a wait | Less processor | Spin: steps a wait | Native: steps a wait | Spin: wake median / p99 | Native: wake median / p99 | Native: sleeps / to the time-out (all runs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| stop form | 100 us | 100.5 us | 4.08 us | 25x | 14264 | 1.0 | 0.10 / 0.20 us | 4.95 / 8.50 us | 2400 / 0 |
| stop form | 1000 us | 1001.9 us | 4.56 us | 220x | 138535 | 1.0 | 0.10 / 0.50 us | 5.30 / 11.85 us | 2400 / 0 |
| stop form | 5000 us | 4993.1 us | 6.72 us | 742x | 704534 | 1.2 | 0.20 / 1.00 us | 6.60 / 17.45 us | 704 / 104 |
| retry form | 100 us | 100.6 us | 4.04 us | 25x | 13891 | 1.0 | 0.10 / 0.25 us | 4.95 / 8.60 us | 2400 / 0 |
| retry form | 1000 us | 1000.8 us | 4.53 us | 221x | 140464 | 1.0 | 0.10 / 0.45 us | 5.45 / 10.95 us | 2400 / 0 |
| retry form | 5000 us | 4998.4 us | 6.64 us | 753x | 704982 | 1.2 | 0.20 / 0.70 us | 6.55 / 15.35 us | 706 / 106 |
| word form | 100 us | 100.6 us | 4.05 us | 25x | 12285 | 1.0 | 0.10 / 0.25 us | 4.85 / 7.95 us | 2400 / 0 |
| word form | 1000 us | 1001.1 us | 4.66 us | 215x | 126433 | 1.0 | 0.10 / 0.70 us | 5.50 / 11.85 us | 2400 / 0 |
| word form | 5000 us | 4995.1 us | 6.79 us | 735x | 649160 | 1.2 | 0.15 / 0.75 us | 6.65 / 17.30 us | 713 / 113 |
| caller form (2005) | 100 us | 100.6 us | 3.96 us | 25x | 13463 | 1.0 | 0.10 / 0.30 us | 4.70 / 7.90 us | 2400 / 0 |
| caller form (2005) | 1000 us | 1000.8 us | 4.54 us | 220x | 141703 | 1.0 | 0.10 / 0.55 us | 5.30 / 10.80 us | 2400 / 0 |
| caller form (2005) | 5000 us | 4995.3 us | 6.63 us | 753x | 681480 | 1.2 | 0.25 / 2.45 us | 6.45 / 18.05 us | 716 / 116 |

Bare condition-variable wake on this lane, the bound under the native: wake median 6.25 us, p99 18.80 us; processor a wake 5.47 us (medians over the runs).

### Lane B (cores 12-15), 6 runs, spin and native alternating which goes first

| Form | GPU busy a wait | Spin: processor a wait | Native: processor a wait | Less processor | Spin: steps a wait | Native: steps a wait | Spin: wake median / p99 | Native: wake median / p99 | Native: sleeps / to the time-out (all runs) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| stop form | 100 us | 100.9 us | 3.93 us | 26x | 12808 | 1.0 | 0.10 / 0.25 us | 4.70 / 8.35 us | 2400 / 0 |
| stop form | 1000 us | 1001.3 us | 4.24 us | 236x | 142475 | 1.0 | 0.10 / 0.55 us | 5.20 / 9.70 us | 2400 / 0 |
| stop form | 5000 us | 4990.0 us | 7.25 us | 688x | 703456 | 1.2 | 0.15 / 1.30 us | 6.75 / 18.70 us | 716 / 116 |
| retry form | 100 us | 100.6 us | 3.96 us | 25x | 13318 | 1.0 | 0.10 / 0.25 us | 4.85 / 8.25 us | 2400 / 0 |
| retry form | 1000 us | 1002.0 us | 4.54 us | 221x | 139105 | 1.0 | 0.10 / 0.60 us | 5.30 / 11.95 us | 2400 / 0 |
| retry form | 5000 us | 5002.2 us | 6.93 us | 721x | 711274 | 1.2 | 0.15 / 0.85 us | 6.65 / 22.55 us | 709 / 109 |
| word form | 100 us | 101.4 us | 3.96 us | 26x | 13114 | 1.0 | 0.10 / 0.20 us | 4.85 / 7.95 us | 2400 / 0 |
| word form | 1000 us | 1001.7 us | 4.36 us | 230x | 125639 | 1.0 | 0.10 / 0.60 us | 5.25 / 10.35 us | 2400 / 0 |
| word form | 5000 us | 4997.8 us | 7.22 us | 692x | 666726 | 1.2 | 0.20 / 1.95 us | 7.05 / 23.20 us | 714 / 114 |
| caller form (2005) | 100 us | 100.7 us | 4.07 us | 25x | 14110 | 1.0 | 0.10 / 0.25 us | 4.95 / 8.05 us | 2400 / 0 |
| caller form (2005) | 1000 us | 1000.8 us | 4.42 us | 226x | 133040 | 1.0 | 0.10 / 0.60 us | 5.20 / 12.85 us | 2400 / 0 |
| caller form (2005) | 5000 us | 4998.7 us | 6.77 us | 739x | 666803 | 1.2 | 0.15 / 1.50 us | 6.55 / 20.90 us | 700 / 100 |

Bare condition-variable wake on this lane, the bound under the native: wake median 7.80 us, p99 34.30 us; processor a wake 5.72 us (medians over the runs).

At 5 ms, longer than the 2 ms a sleep lasts at most, about one wait in six had a sleep end on its time-out (104 to
116 of 600 waits a lane). The step's own checks then ran once more and the thread slept again, as designed. The
rest slept through to the GPU's write: a 2 ms time-out on Windows ends at a timer tick, which can be later. No sleep
reached its time-out at 100 us or 1 ms.

## 100x or the limit

Processor time a wait: 100x and more wherever the GPU takes a millisecond or longer (about 220x at 1 ms, about 700x
at 5 ms). At 100 us the spin costs 100 us and the native about 4 us: 25x. Those 4 us are one block and one wake of the
thread, which a wait that does not spin cannot avoid. The bare condition-variable wake measured on the same lane
costs about as much (LIMITS.md), so the native sits at that floor.

Wake latency is the price: about 5 us median, 8 to 20 us p99, against 0.1 us for the spin. That is the floor of an
OS wake (the bare wake's latency on the same lane is of the same order), paid once a wait. It is negligible beside a
30 or 60 FPS frame, and it buys back a whole processor for the length of every wait.

D3D_PERF.md / LIMITS.md carry lane A's rows into docs/perf/FUNCTIONS.md (`tools/perf_index.py`).

## Not done here

- No title port changed and no game launched. The in-game measure (CPU% of the D3D thread and of the process, FPS
  median and 1% low, `any360_d3d_wait_sleep` on and off) comes with each port's binding.
- `db/xdk_seed.json`'s record keeps one address a title (Split/Second's SPLITSECOND1.DLL one, Burnout Paradise's
  executable one); the other modules' copies are named in its note.
