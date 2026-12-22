# XAudio builds: the lower bounds

Each row: the native's lower median over the two lanes (six runs on lane A, cores 0x0F00, and six on lane B, the
small profile, each run alternating native and recompiled calls; `bench_lane<A|B>_<native>-<title>.txt`; the
timer's resolution is 100 ns) against the bound the earlier archives measured for the same function on this host:

- XAudio I3DL2 reverb: the operations floor of [2026-12-22-xdk-audio-82CD6010](../2026-12-22-xdk-audio-82CD6010/LIMITS.md),
  2,777 ns (17,184 multiply-adds and 19,406 other float operations a frame, every one at AVX2 vector throughput).
  The builds run the same stages on the same frame (they differ only in which multiply-adds are fused), so their
  operation counts are the same within the few splits; split builds add one rounding a split multiply-add and no
  vector work. The recompiled frames here (108-141 us at the native's better lane) are at most 39-51x that bound: no native reaches 100x.
- XAudio mix: the bench call is eight matrix entries added (mode 0). The samples floor of
  [2026-12-22-xaudio-mix](../2026-12-22-xaudio-mix/LIMITS.md) is 96.6 ns at six entries and 188.4 ns at twelve, linear
  in the entries (15.3 ns an entry): 127.2 ns at eight. The recompiled calls (3.0-4.0 us) are at most 24-31x that
  bound: no native reaches 100x. The split form's native is within the timer's 100 ns of the fused one (400-500 ns
  against Crackdown's 450 ns).

Verdict: limit (no native can reach 100x: the bound leaves 24-51x), and the natives are open: 5.7-8.4x over the
bound for the reverb (as build A was, 5.3x), 3.1-3.9x for the mix at this shape (its plan's checks, lock and scalar
steps; the earlier archive's open rows). Nothing in this change moved them; the remaining work is the one those
archives name.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| XAudio I3DL2 reverb | crackdown build, against the recompiled code | 15700.0 | 2777.1 | operations floor 2777.1 ns (17,184 multiply-adds at 0.137 ns, 19,406 float operations at 0.051 ns, AVX2 throughput; 2026-12-22-xdk-audio-82CD6010); recompiled 108200 ns, at most 39x |
| XAudio I3DL2 reverb | fable2 build, against the recompiled code | 23450.0 | 2777.1 | operations floor 2777.1 ns (17,184 multiply-adds at 0.137 ns, 19,406 float operations at 0.051 ns, AVX2 throughput; 2026-12-22-xdk-audio-82CD6010); recompiled 113600 ns, at most 41x |
| XAudio I3DL2 reverb | forza2 build, against the recompiled code | 22050.0 | 2777.1 | operations floor 2777.1 ns (17,184 multiply-adds at 0.137 ns, 19,406 float operations at 0.051 ns, AVX2 throughput; 2026-12-22-xdk-audio-82CD6010); recompiled 128450 ns, at most 46x |
| XAudio I3DL2 reverb | gta4 build, against the recompiled code | 21650.0 | 2777.1 | operations floor 2777.1 ns (17,184 multiply-adds at 0.137 ns, 19,406 float operations at 0.051 ns, AVX2 throughput; 2026-12-22-xdk-audio-82CD6010); recompiled 141100 ns, at most 51x |
| XAudio I3DL2 reverb | simpsons build, against the recompiled code | 17950.0 | 2777.1 | operations floor 2777.1 ns (17,184 multiply-adds at 0.137 ns, 19,406 float operations at 0.051 ns, AVX2 throughput; 2026-12-22-xdk-audio-82CD6010); recompiled 123200 ns, at most 44x |
| XAudio I3DL2 reverb | tdu build, against the recompiled code | 21300.0 | 2777.1 | operations floor 2777.1 ns (17,184 multiply-adds at 0.137 ns, 19,406 float operations at 0.051 ns, AVX2 throughput; 2026-12-22-xdk-audio-82CD6010); recompiled 133150 ns, at most 48x |
| XAudio mix | crackdown build, against the recompiled code | 450.0 | 127.2 | samples floor 127.2 ns at 8 entries (96.6 ns at 6, 188.4 ns at 12, linear; 2026-12-22-xaudio-mix); recompiled 4000 ns, at most 31x |
| XAudio mix | fable2 build, against the recompiled code | 500.0 | 127.2 | samples floor 127.2 ns at 8 entries (96.6 ns at 6, 188.4 ns at 12, linear; 2026-12-22-xaudio-mix); recompiled 3650 ns, at most 29x |
| XAudio mix | forza2 build, against the recompiled code | 500.0 | 127.2 | samples floor 127.2 ns at 8 entries (96.6 ns at 6, 188.4 ns at 12, linear; 2026-12-22-xaudio-mix); recompiled 3850 ns, at most 30x |
| XAudio mix | gta4 build, against the recompiled code | 500.0 | 127.2 | samples floor 127.2 ns at 8 entries (96.6 ns at 6, 188.4 ns at 12, linear; 2026-12-22-xaudio-mix); recompiled 3750 ns, at most 29x |
| XAudio mix | mirrorsedge build, against the recompiled code | 400.0 | 127.2 | samples floor 127.2 ns at 8 entries (96.6 ns at 6, 188.4 ns at 12, linear; 2026-12-22-xaudio-mix); recompiled 3450 ns, at most 27x |
| XAudio mix | simpsons build, against the recompiled code | 500.0 | 127.2 | samples floor 127.2 ns at 8 entries (96.6 ns at 6, 188.4 ns at 12, linear; 2026-12-22-xaudio-mix); recompiled 3650 ns, at most 29x |
| XAudio mix | sonic06 build, against the recompiled code | 400.0 | 127.2 | samples floor 127.2 ns at 8 entries (96.6 ns at 6, 188.4 ns at 12, linear; 2026-12-22-xaudio-mix); recompiled 3050 ns, at most 24x |
