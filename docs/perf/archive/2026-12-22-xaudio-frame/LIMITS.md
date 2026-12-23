# XAudio frame: the lower bounds

Each row: the native's median over five runs on lane B (lot R, 2026-12-23 02:30:16-02:30:20, after Fable II's
in-game bench; each run alternating native and recompiled calls,
`bench_laneB_<native>-<title>.txt`; batches of 32 calls against the timer's 100 ns steps, the full process frame one
call a sample) against a floor of the work the call has to do on this host (AMD Ryzen 7 7800X3D, 4.2 GHz).

- XAudio XMA submit, the bench's list: 16 entries with the copy flag. The call writes 16 contexts of 48 bytes (48
  16-byte stores) and 16 XMA register writes (in game a call into the MMIO handler each; in the bench a log entry each,
  one store). At two stores a cycle that is 32 cycles, 7.6 ns, before any load, flush or byte swap. 100x would need
  2.5-7.4 ns (the recompiled calls are 253-744 ns): at most 33-98x that floor. In game the register writes are 16 host
  calls, each at least the call floor of 1.85 ns (2026-12-22-d3d-limits-2): 29.6 ns, at most 8.3-25x.
- XAudio I3DL2 process (a frame): the reverb's operations floor, 2,777.1 ns (2026-12-22-xdk-audio-82CD6010), plus the
  process's own floor below. The recompiled frames (84.2-87.6 us) are at most 30-31x: the reverb sets the frame.
- XAudio I3DL2 process alone (the reverb an empty external call on both sides): XAudio's lock is four kernel calls
  (KeRaiseIrqlToDpcLevel, KeAcquireSpinLockAtRaisedIrql, KeReleaseSpinLockFromRaisedIrql, KfLowerIrql), each at least
  the call floor of 1.85 ns: 7.4 ns. The recompiled call is 47-50 ns: at most 6.8x.
- XAudio mix ramp, 256 samples of one channel: 1 KB of destination written back, 32 256-bit stores at one a cycle,
  7.6 ns (and 96 byte-swap shuffles for the two loads and the store of every vector, at two a cycle 48 cycles, 11.4
  ns, not counted). The recompiled ramps (262-266 ns) are at most 34-35x.

Verdict: limit (no native can reach 100x: the floors leave 6.8-98x), and the natives are open: XMA submit 8.6-11.5x
its floor (the dcbf loop's flush checks, the entries' big-endian loads, the bounds checks a call before writing),
the process alone 2.1x (its plain-memory checks), the ramp 4.5x (the byte swaps), and the process frame is the
I3DL2 reverb's open row (libs' xaudio-limits work).

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| XAudio XMA submit | crackdown build, against the recompiled code | 65.6 | 7.6 | stores floor: 16 contexts of 48 bytes and 16 register writes, 64 stores at two a cycle, 4.2 GHz; recompiled 246.9 ns, at most 32x |
| XAudio XMA submit | fable2 build, against the recompiled code | 68.8 | 7.6 | stores floor: 16 contexts of 48 bytes and 16 register writes, 64 stores at two a cycle, 4.2 GHz; recompiled 262.5 ns, at most 35x |
| XAudio XMA submit | simpsons build, against the recompiled code | 78.1 | 7.6 | stores floor: 16 contexts of 48 bytes and 16 register writes, 64 stores at two a cycle, 4.2 GHz; recompiled 743.8 ns, at most 98x |
| XAudio XMA submit | tdu build, against the recompiled code | 87.5 | 7.6 | stores floor: 16 contexts of 48 bytes and 16 register writes, 64 stores at two a cycle, 4.2 GHz; recompiled 265.6 ns, at most 35x |
| XAudio I3DL2 process | crackdown build, against the recompiled code | 15200.0 | 2784.5 | the reverb's operations floor 2777.1 ns (2026-12-22-xdk-audio-82CD6010) and the lock's four kernel calls at the call floor (7.4 ns); recompiled 84200 ns, at most 30x |
| XAudio I3DL2 process | fable2 build, against the recompiled code | 15000.0 | 2784.5 | the reverb's operations floor 2777.1 ns (2026-12-22-xdk-audio-82CD6010) and the lock's four kernel calls at the call floor (7.4 ns); recompiled 86300 ns, at most 31x |
| XAudio I3DL2 process | mirrorsedge build, against the recompiled code | 15100.0 | 2784.5 | the reverb's operations floor 2777.1 ns (2026-12-22-xdk-audio-82CD6010) and the lock's four kernel calls at the call floor (7.4 ns); recompiled 87600 ns, at most 31x |
| XAudio I3DL2 process alone | crackdown build, against the recompiled code | 15.6 | 7.4 | call floor: the lock's four kernel calls at 1.85 ns (2026-12-22-d3d-limits-2); recompiled 47 ns, at most 6.3x |
| XAudio I3DL2 process alone | fable2 build, against the recompiled code | 15.6 | 7.4 | call floor: the lock's four kernel calls at 1.85 ns (2026-12-22-d3d-limits-2); recompiled 47 ns, at most 6.3x |
| XAudio I3DL2 process alone | mirrorsedge build, against the recompiled code | 15.6 | 7.4 | call floor: the lock's four kernel calls at 1.85 ns (2026-12-22-d3d-limits-2); recompiled 50 ns, at most 6.8x |
| XAudio mix ramp | fable2 build, against the recompiled code | 34.4 | 7.6 | stores floor: 1 KB written back, 32 256-bit stores at one a cycle, 4.2 GHz; recompiled 265.6 ns, at most 35x |
| XAudio mix ramp | svr2009 build, against the recompiled code | 34.4 | 7.6 | stores floor: 1 KB written back, 32 256-bit stores at one a cycle, 4.2 GHz; recompiled 262.5 ns, at most 35x |
