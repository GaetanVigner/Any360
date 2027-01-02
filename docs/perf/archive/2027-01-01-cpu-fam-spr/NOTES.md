# 2027-01-01: special-register moves

`mfvrsave` and `mtvrsave` translated: VRSAVE (SPR 256) is the one special register of this family a document defines
for user code and gives a meaning without hardware behind it (IBM VMX PEM 2.06, 2.2.3: 32 bits, kept by software). It
is the host thread's `ppc_status::t_vrsave`; ReXGlue has neither move. Before a thread's first `mtvrsave` the console
holds a value no document gives: 0 is read and a line logged, so `mfvrsave` is `translated_unknown`.

No title uses either. The other moves of the family are listed under `unknown` in `isa_differences.json`.

`cpu_flow_bench`, 15 interleaved runs, twice, lane R core: `mfvrsave` (after a write) 0.41 ns, `mtvrsave` 0.81 to
0.83 ns over the empty function (`mtvrsave`'s lowest runs: 0.21 and -0.06, within the placement noise). The translation
is a thread-local load and compare, or a thread-local store, so there is no other hand form; no ReXGlue time exists and
no limit is claimed. ARM/NEON: nothing needed.
