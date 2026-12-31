# 2026-12-31: translated branches, traps, mfmsr and mftb

`cpu_flow_bench`, 15 interleaved runs, twice, lane R cores, Ryzen 7 7800X3D. ns an instruction over a marked empty
function, each run the fastest of five samples a form; a figure near 0 is below what this subtraction resolves (lows reach
about -1 ns). `bytes / allocations a call` are those of the sampler's clock reads.

- ReXGlue and Any360 are the same statements on 32 of the 36 rows (branches, traps): those rows measure the code once.
  Their two columns still differ by up to 0.26 ns: a smaller gap between any two forms here is noise.
- `mfmsr` alone: the runtime's global lock in both forms. With a reservation held, Any360 takes no lock.
- `mftb`: Any360 16.9 and 19.1 ns (the two runs) against 20.8 and 22.5, the hand form (`rdtsc` and a scale, a lower bound) 5.4 and 5.6.
- Traps: the not-taken path only. A taken trap, `twi 31,r0,imm`, `bctrl`, tail calls, `blrl` and `mtmsrd` are not timed.
- Unknown: what the console does on a taken trap, the other MSR bits `mfmsr` returns, the console's time base rate.
- Runs with the single-sample baseline (lows to -30 ns) were not kept.
