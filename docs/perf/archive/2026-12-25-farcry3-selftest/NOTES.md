# Far Cry 3's D3D self-test on 0.1.1392

One launch of the port's work branch (0d3a56f) on the NVIDIA card, 2026-12-25, `--any360_d3d_selftest=true
--any360_d3d_selftest_slice_ms=100`. Each case runs the title's own code and the native on generated inputs, on a copy
of the device.

- 60 cases of 60 run, 3000 calls each: 0 different, 0 declined. `d3d_selftest.txt`: each case's line.
- They cover every D3D function the port binds, `_add_exp`, `_sptype` and D3DDevice_CreateTexture (whose native stays
  behind `any360_xdk_unchecked`). The dirty words have two cases (PM4 and records).
- No native is slower than the title's code here. The medians are a few nanoseconds for the state setters, near the
  clock's step (1.25 ns): their ratios say "not slower", no more.

## In-game verify, same build and day

One launch of 331 s, launch to New Game and the first scene, `--any360_xdk_verify=true --any360_xdk_unchecked=true`.
`verify.txt`: the last report, a count for each address.

- 81 addresses called, 0 different. Two character classes are never called on this route: 8360ED18 and 8360ED58
  (proven on the title's own code).
- forward copy 8360D938: 52,048 calls compared, 42,386 not compared (left to the title's code).
- The verify runs each function twice and the picture is broken in game (trails, a band over the bottom rows), as on
  0.1.1025: nothing here says anything about the frame rate or the picture.
