# Bounds of the rows this step proves

Bound = the least time the work can take on this machine (4.9 GHz, 0.204 ns a cycle); the rows whose ceiling (the reference over the bound) is under 100x are at "limit < 100x". The other rows of this step take their bound from the bench itself (`sys_kernel_bench_run*.txt`, max of the call floor and the work at the issue rates; see NOTES.md).

| Function | Measure | Bound (ns) | Any360 (ns) | Basis |
|---|---|---:|---:|---|
| RtlComputeCrc32 | without the ABI | 13.3 | 16.77 | chain of the fold: 3 folds of the four 128-bit lanes, 3 folds into one, 2 reductions to 64 then 32 bits and the Barrett step, each a carry-less multiply (7 cycles latency) and an exclusive or (1 cycle): 65 cycles |
| GetTickCount | 0 bytes, without the ABI | 16.7 | 17.0 | the bare QueryPerformanceCounter it divides (sub-tick resolution kept) |
| KeQueryInterruptTime (host: QPC alone) | 0 bytes, without the ABI | 16.7 | 16.1 | the bare QueryPerformanceCounter |
| KeQueryInterruptTime (host: steady_clock) | 0 bytes, without the ABI | 16.7 | 16.1 | the bare QueryPerformanceCounter |
| GetSystemTimeAsFileTime | 0 bytes, without the ABI | 19.4 | 19.4 | GetSystemTimePreciseAsFileTime (22.1 ns timed through the host's import) |
| GetLastError | 0 bytes, without the ABI | 1.0 | 1.0 | the call floor (a no-op call, 1.0 ns) |
| QueryPerformanceFrequency | 0 bytes, without the ABI | 1.0 | 1.0 | the call floor |
| Wait result (WaitForSingleObject) | 0 bytes, without the ABI | 1.0 | 1.0 | the call floor |
| Timeout (Sleep, waits) | 0 bytes, without the ABI | 1.0 | 1.2 | the call floor |
| RtlDowncaseUnicodeChar (host: towlower) | 0 bytes, without the ABI | 1.0 | 1.3 | the call floor |
