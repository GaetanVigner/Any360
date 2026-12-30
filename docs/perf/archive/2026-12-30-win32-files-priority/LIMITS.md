# Limits: Win32 file calls

[sys_kernel_bench_run1.txt](sys_kernel_bench_run1.txt), 2026-12-30.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| SetFileTime | through the ABI | 44231 | 44073 | the host's open, set and close of the file; the reference (2.3 ns) does nothing |
| GetFileAttributesExA | through the ABI | 5406 | 4985 | the host's question about the file; the reference (1666 ns) answers from its tree of names |
| CompareFileTime | through the ABI | 3.1 | 2.7 | the call through the binding and the two loads |
