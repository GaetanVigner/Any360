# Burnout Paradise: in-game verify and D3D self-test on Any360 0.1.1498

Port c5011bf, 2026-12-26, minimized, builds running, no JOB LIMIT in the memory guard's log.

- `verify.txt` (NVIDIA): the version line, the time base's line and the last report of the verify
  (`--any360_xdk_verify=true --any360_xdk_unchecked=true`, drive route, 9 minutes): 217,000,000 calls, 0 different, 0 not
  settled, counted for each address. qsort 8278DB78 (launcher): 0 calls.
- `d3d_selftest.txt` (Radeon): every case but CreateTexture, 21 of 3,000 calls, 0 different. SetRenderState_DepthBias: 232
  calls apart, "expected" (signalling NaN). D3D_TextureLevelBytes: 320 declined.
- CreateTexture's case is open: in 6 launches out of 18 the title read a wrong address during the case, 5 times at the
  same place in its heap's free (886854A8, 88683298: read of 436B971B), once at another (read of 0). In the other 12 the
  case ran to the end, 0 different. By variant, crashes / launches: every native on 4 / 8, only sin skipped 1 / 2, the D3D
  natives skipped 1 / 2, the memory and string natives skipped 0 / 2, any360_xdk_natives=false 0 / 4. Too few launches to
  name a cause. The case passed on 0.1.1260 and 0.1.1391.
