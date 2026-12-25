# Burnout Paradise: in-game verify and D3D self-test on Any360 0.1.1391

Port eec223f (not on the port's main yet), 2026-12-25, Radeon (Any360's Vulkan device "AMD Radeon(TM) Graphics"), minimized.

- `verify.txt`: the version line and the last report of the verify (`--any360_xdk_verify=true --any360_xdk_unchecked=true`,
  drive route, 9 minutes): 134,000,000 calls, 0 different, 0 not settled, counted for each address. "Not compared": the
  native left the call to the title's code.
- The unnamed host function under "D3D render state" is SetIndices 8868D830: the port wrote that bind by hand, without
  ANY360_XDK_BOUND. Its count is not recorded as a proof; its self-test case is. The port's next build names it.
- 8885CF98 (strtol's count) loads r5 = 10 and r4 = 0 and goes to strtol's entry 88862720: recorded as atoi.
- memcpy, bytes next to the destination: 3,372 calls during the title's code, 3,137 during the native, out of 49.5 M.
- `d3d_selftest.txt`: 21 cases of 3,000 calls, none "not run", none "nothing compared"; 20 with 0 different.
  D3D_TextureLevelBytes: 320 declined. CreateTexture's case is not a proof: the comparison ignores its allocations.
- SetRenderState_DepthBias 88686F28: 232 of 3,000 different, the first on the bias 7F800001, a signalling NaN. The
  title's recompiled code makes it quiet (vcvtss2sd, vcvtsd2ss); the console's lfs and stfs copy its bits (fn-handler,
  from the PowerPC manual). That the other 231 are the same is not shown by the report. In the game: 580,223 calls, 0
  different.
