# D3D natives on each title's own code, landing 3's suite (2026-12-25)

`host_d3d_limit_bench[_<title>] <image> check`, run by the suite of landing 3 (65497b36); its `layer/` is 0.1.1391's, file for
file. Each case is 256 calls of a native, through the function a title binds, against the title's recompiled code.
`table.txt` has every case, taken from the suite's log: the counts of the line before each `RESULT` line, and that line's state.

- `declined`: calls the native left to the title's code. `quieted`: calls left out for a signaling NaN the model quieted.
  `compared` = calls - declined - quieted. The `RESULT` line gives compared then different, not the refusals.
- `runs` is 2 for Crackdown: the same cases with the device at another address (A0010000). They count once in the proofs.
- 712 addresses proven, 0 different; 92 of them with some calls declined, at most 114 (the count is in each proof).
- 159 addresses not bound: natives measured slower, the title's code is kept. No proof is made of them.
- 10 addresses not reached: no call compared. No proof is made of them.
- An address with two cases (FlushFetchConstants and FlushWaitGroup, PM4 and records) has one proof, the sum of both.
- D3DDevice_DrawVerticesUP, changed in 0.1.1391: 256 calls each on Crackdown 826B9688, Sonic '06 826FE5C0, The Simpsons Game
  8244C910, Mirror's Edge 82804DD0 and Split/Second 888E4418.
- No case for D3D dirty constants and D3D dirty words, changed in 0.1.1391 too: they are to prove again.

Proofs by title: burnoutparadise 19, codbo 47, crackdown 102, fable2 22, farcry3 54, forza2 95, gta4 92, mirrorsedge 40, nfsmw 3, simpsons 78, sonic06 49, splitsecond 15, svr2009 37, tdu 59.
