# Parked for the integration phase

Work set aside on 2026-12-30, when the owner put the migration of every system call, GPU unit, library function and CPU
instruction first (unit tests, theoretical comparison, benchmarks; no game run). Each needs a game or a capture to be
finished. The branches are local, in worktrees under `F:\Any360`.

| Item | Branch and commit | State | To resume |
|---|---|---|---|
| Shorter GPU waits at a join (Crackdown's renderer thread 10.2 -> 7.0 ms) | `join-no-wait` 2e542269, timings on `frame-wait` 3e8a5356 | all tests pass, no loss on Split/Second's race | Far Cry 3's `trails.a360cap`, RTX: the second pass of the replay differs from 0.1.1529 with a build that also holds the next row; dump the frames of main, this branch and the next two, find which one changes them and which picture is right |
| Two rendering defects of resolves (words kept in another layout; a band over a wider depth image) | `resolve-order-bugs` 29132f7f and 3159a355 | tests pass on both cards, fail without the fixes | the same Far Cry 3 answer, then the first one's timing; three more reads to test: a texture after a CPU resolve inside a larger GPU one, a read between two landings, lost memory exports |
| GPU memory caps (Split/Second at x2 with MSAA 4x holds 5.9 GB and crashes at 8 GB) | `gpu-memory-caps` f2681ab3 | first part written, not built | staging capped at the peak, then the surfaces, MSAA images and resolves unused for a while; "before": `F:\Crackdown\scratch\bind-ready-splitsecond\mem-x2held-20261226-1921` |
| Forza Motorsport 2's race: textures and swaps made of several resolves taken on the GPU | `forza-race-waits` 84179a0b | written, never built | build, repro tests first, then `F:\Forza2\captures\forza2_race.a360cap` |
| Input replay markers | `replay-markers` 331c6587 | built; one check of the random scripts to settle | rebuild, then Black Ops and Test Drive Unlimited |
| Stale texture check | `texture-stale-check` 50987735 | not built | build, tests, one Far Cry 3 run |
| Lock hand-over (Fable II) | `section-wait-back` 4e966cec, `section-young-waiters` d5fc1170 | tested | the owner's choice between the two |
| Common wait counters | `wait-until-idle` 8e45cbe9 | tested | a game that counts them |
| Fable II in slow motion under its frame rate: its loop drops late ticks | none | known, not started | the port runs its fixed step through `any360::sys::FixedSteps` (docs/SYS_BINDING.md, "Game speed"), then a run held under 30 FPS keeps real time |
| Display calls on Any360 (display mode, widescreen, `VdPersistDisplay`: 65 calls) | on main, off by default | tested, not tried in a game | a title includes `any360/host/display_exports.inc`; check its picture size, its widescreen layout and a D3D reset |
