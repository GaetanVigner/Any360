# Bounds of the kernel calls in sys_kernel_bench

The rows the bench finds at the limit (median verdict of the three runs: ceiling under 100x and at least 75% of the bound); the open rows are in NOTES.md. Median of the three runs. Bound = max(the no-op call floor of the same path, the work: essential accesses at the issue rates, one locked atomic on the dispatcher rows, or the work's own chain); see NOTES.md.

| Function | Measure | Bound (ns) | Any360 (ns) | Basis |
|---|---|---:|---:|---|
| KeTlsGetValue | without the ABI | 2.38 | 2.77 | call floor / accesses / atomics |
| KeTlsSetValue | without the ABI | 2.38 | 2.77 | call floor / accesses / atomics |
| RtlLeaveCriticalSection | through the ABI | 2.77 | 3.17 | call floor / accesses / atomics |
| RtlLeaveCriticalSection | without the ABI | 2.58 | 3.01 | call floor / accesses / atomics |
| RtlInitializeCriticalSection | through the ABI | 2.58 | 3.37 | call floor / accesses / atomics |
| KeReleaseSpinLockFromRaisedIrql | through the ABI | 2.58 | 2.77 | call floor / accesses / atomics |
| KeReleaseSpinLockFromRaisedIrql | without the ABI | 2.38 | 2.58 | call floor / accesses / atomics |
| KeAcquireSpinLockAtRaisedIrql | without the ABI | 2.38 | 2.58 | call floor / accesses / atomics |
| KeTryToAcquireSpinLockAtRaisedIrql | without the ABI | 2.38 | 2.77 | call floor / accesses / atomics |
| KfReleaseSpinLock | through the ABI | 2.57 | 3.17 | call floor / accesses / atomics |
| KfReleaseSpinLock | without the ABI | 2.38 | 2.77 | call floor / accesses / atomics |
| KfLowerIrql | through the ABI | 2.58 | 2.77 | call floor / accesses / atomics |
| KfLowerIrql | without the ABI | 2.38 | 2.58 | call floor / accesses / atomics |
| KfRaiseIrql | without the ABI | 2.38 | 2.77 | call floor / accesses / atomics |
| KeRaiseIrqlToDpcLevel | through the ABI | 2.57 | 3.37 | call floor / accesses / atomics |
| KeRaiseIrqlToDpcLevel | without the ABI | 2.38 | 2.57 | call floor / accesses / atomics |
| KeGetCurrentProcessType | without the ABI | 2.38 | 2.77 | call floor / accesses / atomics |
| KeSetCurrentProcessType | through the ABI | 2.57 | 3.17 | call floor / accesses / atomics |
| KeSetCurrentProcessType | without the ABI | 2.38 | 2.97 | call floor / accesses / atomics |
| KeEnterCriticalRegion | through the ABI | 2.58 | 2.97 | call floor / accesses / atomics |
| KeEnterCriticalRegion | without the ABI | 2.38 | 2.77 | call floor / accesses / atomics |
| KeLeaveCriticalRegion | through the ABI | 2.58 | 2.97 | call floor / accesses / atomics |
| KeLeaveCriticalRegion | without the ABI | 2.38 | 2.77 | call floor / accesses / atomics |
| KeQueryPerformanceFrequency | through the ABI | 2.58 | 3.37 | call floor / accesses / atomics |
| KeQueryPerformanceFrequency | without the ABI | 2.38 | 2.58 | call floor / accesses / atomics |
| RtlUpcaseUnicodeChar | through the ABI | 2.61 | 3.44 | call floor / accesses / atomics |
| RtlUpcaseUnicodeChar | without the ABI | 2.38 | 2.79 | call floor / accesses / atomics |
| KeQuerySystemTime | through the ABI | 18.82 | 20.20 | call floor / accesses / atomics |
| KeQuerySystemTime | without the ABI | 18.82 | 19.80 | call floor / accesses / atomics |
