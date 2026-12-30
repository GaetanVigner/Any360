# Limits: file information calls

`sys_kernel_bench 9 File` ([sys_kernel_bench_run1.txt](sys_kernel_bench_run1.txt)), 2026-12-30.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| NtSetInformationFile (basic, a time) | through the ABI | 54920 | 54200 | the host's open, set and close of the file; the reference (34 ns) only stores the time in memory |
| NtSetInformationFile (basic, normal) | through the ABI | 6373 | 5318 | the host's question about the file |
| NtSetInformationFile (position) | through the ABI | 19.1 | 2.5 | the call through the binding; ceiling 9.6x, not at the bound |
| NtSetInformationFile (mode) | through the ABI | 16.9 | 2.5 | the call through the binding; ceiling 7.1x, not at the bound |
| NtQueryInformationFile (network open) | through the ABI | 6183 | 5465 | the host's question about the file; the reference asks it too (5857 ns), ceiling 1.1x |
| NtQueryInformationFile (position) | through the ABI | 17.4 | 2.5 | the call through the binding; ceiling 10.6x, not at the bound |
| NtQueryFullAttributesFile | through the ABI | 5914 | 5626 | the host's question about the file; the reference (1817 ns) answers from its tree of names |
