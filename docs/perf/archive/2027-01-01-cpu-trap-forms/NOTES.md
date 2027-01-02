# 2027-01-01: times of t, ti and trap

The three lacked only a time. `t` and `ti` are `tw` / `twi` with a condition no extended mnemonic names (TO 3), `trap`
is `tw 31, r0, r0`. No translation changed: rows added to `tools/flow_bench.py`. `trap`'s row passes the stand-in a
type other than 0, so that the bench does not count it as a conditional trap taken.

`cpu_flow_bench`, 15 interleaved runs, twice, lane R cores: `t` and `ti` read 0 to 0.6 ns over the empty function, the
same for ReXGlue, Any360 and the hand form (a compare and a branch not taken, within the placement noise of a run).
`trap` reads 1.20 and 1.63 ns against ReXGlue's 1.00 and 1.42 with the same statements in both forms: placement, as the
`twi` row shows. No limit claimed.
