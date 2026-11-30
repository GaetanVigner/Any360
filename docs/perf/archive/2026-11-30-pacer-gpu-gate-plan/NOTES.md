# The spin pacer's cadence gate keyed on GPU progress: a plan, parked (2026-11-30)

Not implemented. Written down so it survives the pause of the in-game A/Bs. It stacks on a4cd98e (branch
`bench-waits-pacer`: the idle back-off after 0.2 ms instead of 2 ms, spin pacing on by default), which waits for its own
in-game A/Bs (Black Ops route1, The Simpsons Game, Mirror's Edge route2) before main.

## Why

The idle back-off slices only threads whose zero-delay waits have no cadence (the aperiodic gate): frame limiters and
render threads waiting for the game thread's commands at a cadence must never be slept (Mirror's Edge's 1% low, 56 to 34
FPS, `../2026-11-24-idle-backoff/`). The bench's render thread yields on its fence and ring space, which end at the frame
cadence too, so the gate protects them as well. On 0xC000 + Radeon (A/B #5 on the pacer branch, 6 v 6) dropping the gate
gave +5% FPS (z 2.1) and +16% on the 10% low (z 2.9). `spin_pacer.h` only sees `Sleep(0)` timing; it cannot tell what a
wait waits for.

## The idea

- `any360::sys` holds a GPU-progress word: incremented whenever the command processor writes memory the CPU may poll.
- `SpinPacer` notes, for each streak end, whether it came within about 50 us after a bump. A thread whose last 16 ends
  mostly (12 or more) followed GPU progress is a GPU waiter: sliced after 0.2 ms whatever its cadence. Each slice waits
  on the word (std::atomic wait / WaitOnAddress / futex) with the slice as its timeout, so it wakes when the GPU moves,
  not 0.5-1 ms later.
- Frame limiters (clock deadlines) and render threads fed by the game thread do not follow GPU progress: the gate keeps
  protecting them.

## Conditions (refresh-codbo, which owns the command processor, and the in-game handler)

1. One place only: `CommandProcessor::NotifyProgress` (command_processor.cpp, already called at every write the CPU may
   poll: the read-pointer write-back, the EVENT_WRITE / MEM_WRITE fences, interrupts and the other sites). No new call
   sites in packet handlers.
2. Hot path: one relaxed or release atomic increment of the word. The wake happens only when a waiter count says someone
   waits: no system call otherwise, no lock the command processor holds, no allocation.
3. `NotifyProgress` today takes `progress_mutex_` and notifies a condition variable each time; `GpuProgress()` /
   `WaitGpuProgress` (the D3D GPU wait step) rely on it. Keep those semantics. Folding them into the same word with the same
   waiter-count rule is allowed if gfx_cp_tests' progress and wait checks still pass and the GPU wait step still sleeps
   and wakes (host_rexglue_tests).
4. No change to what the command processor runs or when: no new flushes, no reordering. Portable: std::atomic wait/notify
   or a futex on Linux, not Windows-only.

## Test plan

- gfx_cp_tests: (a) a waiter on the word wakes on each kind of write (write-back, fence, interrupt); (b) `NotifyProgress`
  with no waiter and with one, timed per call against the current mutex + condition variable version (ns a call, 0
  allocations), archived; it must not be slower.
- SpinPacer, simulated clock: fence waits at 300 FPS with progress events are sliced and woken at the event; a frame
  limiter beside frequent unrelated bumps is never sliced and never late; the cadenced render-thread case is unchanged.
- Scheduler: a slice ends early when the word moves.
- Bench A/B, 5+ v 5+ alternating, on 0xC000 + Radeon and on 16 processors: gate on, gate off, GPU-keyed. Target:
  gate off's gain without dropping the gate, no 16-processor regression.
- In game: Mirror's Edge route2 (1% low), Black Ops route1 (both profiles), The Simpsons Game.
