# fx-kernel: the run-time library calls slower than the reference, CRC-32, the profile mounts

Base: origin/main f758fddc (worktree `any360-fx-kernel-base`, `out/fx-kernel`) against this branch at f30c15f2. Before and after are two builds of different trees; their exes differ (`hashes.txt`, SHA-256). The rows this step leaves alone (KeTlsGetValue, RtlEnterCriticalSection, ...) match within 1.00-1.02x. Lane A, cores 8-11 (0x0F00), three runs of each side alternated; medians in `summary.txt`.

## Changes

- RtlFillMemoryUlong: the pattern in guest order, 16 bytes a store. 21.1 -> 6.7 ns (256 bytes), 3.2x.
- RtlCompareStringN: 16-byte blocks compared (case folded on request), the last block overlapping, the first byte that differs or ends both strings found by a mask; the result from that byte as before. 32.9 -> 6.0 ns (40 bytes), 5.5x.
- RtlMultiByteToUnicodeN / RtlUnicodeToMultiByteN: 16 characters a step (interleave with zero; narrow with "?" for characters over 255). 27.6 -> 7.3 ns and 30.0 -> 8.9 ns, 3.8x and 3.4x.
- RtlInitUnicodeString: the length from aligned 16-byte blocks (never past a page). 18.2 -> 4.8 ns, 3.8x.
- RtlTimeToTimeFields: Neri and Schneider's Euclidean affine civil date (constant divisions only); negative times keep the signed path. 17.3 -> 8.4 ns, 2.1x.
- RtlComputeCrc32: 64-byte blocks folded with PCLMULQDQ (reflected 0xEDB88320, Barrett reduction), the tail by the table; the processor checked once by CPUID. 418 -> 17.4 ns (256 bytes), 24x.
- SList: the header decoded with one byte swap, release push and acquire pop. Push 1.18x, pop 1.08x, flush 0.96x (noise level: one locked exchange is the floor).
- RtlInitializeCriticalSection: the lock count stored with release order. 1.0x (already at the floor).
- XamProfileOpen + XamProfileClose (mounted, unmounted): unmounted entries and removed links kept (16 at most) for a remount of the same device; mount entries compared as strings, not path components; names built without snprintf. 440-492 ns and 6 allocations -> 135-139 ns and none, 3.4x; the reference takes 136 ns.

## Correctness

sys_object_tests `RtlBlockForms`: every day from 1601 to 30828 (fields back to the same time, weekday one further); wide strings of 0-40 characters from every even offset; CRC-32 of 0-600 bytes from 16 offsets against the bit-at-a-time definition; 2000 random conversions and fills against byte loops (no write past the end); 20000 comparisons sharing a prefix in either case against a byte loop. `SListContention`: four threads popping and pushing back 64 entries 200000 times, every entry found once. sys_io_tests (131 calls against the reference) and sys_adapter_tests pass.

## Where the rows stand

The bench's own verdict (75% of the bound) is "open" on most rows: their bound is the no-op call floor (2.4-2.6 ns), and the reference takes 3-14 ns, so the ceiling is under 100x on every row but CRC-32. RtlFillMemoryUlong (0.7x), the conversions (0.8x) and RtlInitializeCriticalSectionAndSpinCount (0.7x) are still slower than the reference: the remaining cost is the call through the guest's memory, measured but not yet traced.

CRC-32 is 23x the reference; its bound is the dependency chain of the fold (LIMITS.md, 13.3 ns), so its ceiling is 30x.

## The fixed-cost batch (`sys_step12_bench_run1.txt`, exe 27D9DC1A, built at 7f47464a)

The clocks are at the bare host call (GetTickCount and KeQueryInterruptTime on QueryPerformanceCounter, kept for sub-tick resolution; GetSystemTimeAsFileTime on GetSystemTimePreciseAsFileTime). GetLastError, QueryPerformanceFrequency, the wait result and the timeout are at the call floor. Objects create/reference/close are 7.4-10.3x the host's CreateEvent/CloseHandle. Still open: RtlRandom (6.1 ns, two dependent multiply-and-modulo steps; no chain bound written yet), RtlGetStackLimits (1.9 ns against a 1.0 ns floor), and the file open (57 us against the host's 28 us: the path is resolved and stat'ed before the host open, 1422 bytes in 14 allocations a call; deferred to the next step).
