# Limits: D3DDevice_CreateTexture and Mirror's Edge's binders

Bound (CreateTexture) = the least any implementation does, measured in the same runs (host_d3d_texture_tests --bench,
the `bound` column): the three allocator calls through the same stand-in with the registers and return addresses the
title's calls have, the 22 saved registers, the frame's words, the 52-byte header filled and its two addresses, with
the layout (levels, sizes) computed before the timed loop. Any360 (ns) = the best native median of the ten runs
(lanes A and B), Bound = lane B's median. 100x is out of reach for every module: original / bound is 10x at most
(277-294 ns against 27-29 ns). The rows stay open at 1.9x the bound: the difference is the layout itself (the levels
count, a size a level through the format's block, the packed tail), which the bound takes as given.

Binders: the call floor is 1.006 ns (2026-12-10-xdk-limits-fields, xdk_limit_bench); each title's original is under
100 floors (8.6-28.9 ns here), so 100x cannot be reached; the native is the existing one, its rows in
2026-12-10-xdk-limits-fields/LIMITS.md. Any360 here is the median through this test's call (a lambda over the guest
context), not the in-game self-test.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| CreateTexture (burnoutparadise burnoutupdate) | through the ABI | 51.60 | 27.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.89x; original 287.5 ns / bound = 10.5x at most |
| CreateTexture (burnoutparadise default) | through the ABI | 51.20 | 27.00 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.90x; original 284.8 ns / bound = 10.5x at most |
| CreateTexture (codbo default) | through the ABI | 52.00 | 27.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.90x; original 285.2 ns / bound = 10.4x at most |
| CreateTexture (crackdown default) | through the ABI | 51.60 | 27.70 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.86x; original 294.1 ns / bound = 10.6x at most |
| CreateTexture (fable2 default) | through the ABI | 51.60 | 28.10 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.84x; original 291.4 ns / bound = 10.4x at most |
| CreateTexture (farcry3 default) | through the ABI | 51.60 | 29.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.76x; original 286.3 ns / bound = 9.8x at most |
| CreateTexture (forza2 default) | through the ABI | 51.60 | 27.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.89x; original 291.8 ns / bound = 10.7x at most |
| CreateTexture (gta4 default) | through the ABI | 51.60 | 27.00 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.91x; original 286.7 ns / bound = 10.6x at most |
| CreateTexture (mirrorsedge default) | through the ABI | 51.60 | 27.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.89x; original 291.8 ns / bound = 10.7x at most |
| CreateTexture (simpsons default) | through the ABI | 51.60 | 27.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.89x; original 293.0 ns / bound = 10.7x at most |
| CreateTexture (sonic06 default) | through the ABI | 51.60 | 29.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.76x; original 285.5 ns / bound = 9.7x at most |
| CreateTexture (splitsecond skipper) | through the ABI | 51.60 | 27.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.89x; original 285.5 ns / bound = 10.5x at most |
| CreateTexture (splitsecond splitsecond1) | through the ABI | 51.60 | 28.10 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.84x; original 284.0 ns / bound = 10.1x at most |
| CreateTexture (svr2009 default) | through the ABI | 51.60 | 27.30 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.89x; original 290.2 ns / bound = 10.6x at most |
| CreateTexture (tdu default) | through the ABI | 51.60 | 28.10 | stand-in allocator x3, saved registers, frame, header fill, layout precomputed; native/bound 1.84x; original 277.0 ns / bound = 9.9x at most |
| MagFilter (crackdown) | through the ABI | 6.64 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 8.6 ns is under 100 floors |
| MagFilter (mirrorsedge) | through the ABI | 6.64 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 11.3 ns is under 100 floors |
| MinFilter (crackdown) | through the ABI | 6.64 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 9.0 ns is under 100 floors |
| MinFilter (mirrorsedge) | through the ABI | 6.64 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 11.3 ns is under 100 floors |
| SetStreamSource (crackdown) | through the ABI | 8.20 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 17.6 ns is under 100 floors |
| SetStreamSource (mirrorsedge) | through the ABI | 8.20 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 17.2 ns is under 100 floors |
| SetTexture (crackdown) | through the ABI | 10.16 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 25.0 ns is under 100 floors |
| SetTexture (mirrorsedge) | through the ABI | 10.16 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 28.9 ns is under 100 floors |
