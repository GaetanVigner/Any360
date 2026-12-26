# The Simpsons Game: D3D_PatchVertexFetches (0x8245EDC8) self-test, 2026-12-26

The port's build at next-1498 43331ef0 against Any360 0.1.1529 (0648ae22). It binds D3D_PatchVertexFetches with its tables
at 0x8206B038 and 0x8206B048. The in-game D3D self-test (`--any360_d3d_selftest`) ran this case alone, untimed, at 18:35.

Result: 3000 calls, 0 declined, 0 different. Median time 895 ns for the original, 315 ns for the native (2.84x). Nothing
allocated; 156 bytes of output on each side. The RAM guard's log has no JOB LIMIT for this run.

File: `d3d_selftest.txt` (the self-test's report).
