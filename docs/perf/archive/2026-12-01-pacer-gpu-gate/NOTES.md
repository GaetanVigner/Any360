# The spin pacer's cadence gate keyed on GPU progress (2026-12-01)

Stacked on a4cd98e (the idle back-off after 0.2 ms, `../2026-11-28-bench-waits/`), which waits for its in-game A/Bs.
The plan, with its owners' conditions, is `docs/perf/archive/2026-11-30-pacer-gpu-gate-plan/NOTES.md` on the
`bench-stream` branch.

## Why

The idle back-off slices only threads whose zero-delay waits have no cadence: frame limiters and render threads fed by
the game thread at a cadence must never be slept (the Mirror's Edge 1% low). A thread polling a fence or the read
pointer waits at a cadence too, so the gate kept it yielding; dropping the gate gave the bench +5% FPS and +16% on its
10% low on 0xC000 + Radeon (A/B #5).

## The change

- `any360/sys/gpu_progress.h`: the GPU's progress word. `Bump()` is one atomic increment and wakes the waiters only
  when some are counted (WakeByAddressAll on Windows, a futex on Linux; no system call otherwise, no lock, no
  allocation); `WaitChange(seen, timeout)` waits for it to move.
- `CommandProcessor::NotifyProgress`, the one hook (already called at every write a title may poll: the read pointer
  written back, fences, memory writes, interrupts after their draws, MMIO writes): the progress count, then the word.
  `WaitProgress` (the D3D GPU wait step) and the command processor's own WAIT_REG_MEM sleeps now wait on the word, with the same
  rule as before (a thread that read the count before it looked at its word misses no write); the mutex and condition
  variable NotifyProgress took and notified at every call are gone. Nothing the command processor runs changes.
- `SpinPacer`: `Returned(now, progress)` records the word on each zero delay's return; a streak whose last zero delay
  saw the word move ended right after the GPU moved. A thread with 12 of its last 16 streak ends so is a GPU waiter
  (`gpu_waiter()`): its long waits are sliced after 0.2 ms whatever their cadence. Others keep the aperiodic gate.
- `Scheduler::ZeroDelay`: a GPU waiter's back-off slice waits on the word (it ends when the GPU moves, or at the
  slice's time rounded up to the host's wait unit) instead of the high-resolution timer.

## Tests

- SpinPacer, simulated clock: the 16.13 ms +- 1 ms render thread of the Mirror's Edge test with the word moving at
  each wait's end is a GPU waiter, sleeps 98% of its idle time and sees every frame's work within the wake-up's
  latency (0 of 560 frames later); with the word moving every 100-200 us at unrelated times it is not, sleeps nothing
  and is never late. The earlier pacer tests (limiters, cadenced render thread, job system yields, back-off) unchanged.
- `GpuProgressTests` (sys_object_tests): 1000 moves with no waiter wake nothing; a wait times out when the word stays;
  a waiter wakes when another thread moves it; a move before the wait starts means no sleep.
- `GpuProgressWord` (gfx_cp_tests): a thread waiting on the word wakes for a memory write (a fence), a kick's read
  pointer written back, and an interrupt; the existing guest-wait tests (3000 writes, no wait reaching its time-out,
  with and without a renderer) pass on the folded `WaitProgress`.
- ctest without the bench (38 tests) on 0x3F00.

## Measured (2026-12-01, lane lock held, AboveNormal, raw files in this folder)

`gfx_cp_tests --bench-progress` (progress-*.txt, median of 7 x 1,000,000, two runs on each profile):

| call | 0xFF | 0x3 |
|---|---:|---:|
| NotifyProgress, no thread waiting | 3.3 ns | 3.3 ns |
| the mutex + condition variable it replaced, no waiter | 8.3 ns | 8.3-8.8 ns |
| NotifyProgress, a thread waiting on the word | 32.1-33.2 ns | 32.0-34.4 ns |

No allocation in any of them.

The bench's city scene, 5 alternating runs a variant, 6000 frames, uncapped (gate-small/, gate-laneA/): on = the
aperiodic gate (50b4f14), off = the same with the gate removed (an experiment build), gpu = the gate keyed on GPU
progress (this change). z against "on".

| variant | 0x3 + Radeon FPS | 10% low | 1% low | 0xFF + NVIDIA FPS | 10% low | 1% low |
|---|---:|---:|---:|---:|---:|---:|
| on | 349.0 | 269.6 | 209.7 | 777.0 | 676.0 | 559.3 |
| off | 367.3 (z -2.19) | 332.5 (z -2.61) | 251.4 (z -1.78) | 801.9 (z -0.52) | 676.8 | 573.5 |
| gpu | 369.4 (z -2.19) | 330.1 (z -2.61) | 256.1 (z -1.78) | 802.8 (z -0.94) | 677.1 | 574.1 |

On two cores the GPU-keyed gate gives what removing the gate gives (FPS +5.8%, 10% low +22%, 1% low +22%; gpu
against off z within 1), while threads waiting on anything else keep the gate. No difference proven on lane A.

## Still to measure

- In game: Mirror's Edge route2 (1% low), Black Ops route1 (both profiles) and The Simpsons Game, once in-game A/Bs
  resume.
