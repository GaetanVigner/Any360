# 2026-12-10 fx-kernel: the 50 most-called kernel calls against ReXGlue, with bounds

## What was measured

`sys_kernel_bench` (new, `layer/sys/tests/sys_kernel_bench.cpp`) times each call three ways in the same loop:

- **original**: ReXGlue's `__imp__<name>` from `rexruntimerd` (the reference build at `F:/Crackdown/crackdown-xbox360-recompiled/tools/rexglue/win-amd64`);
- **any360 abi**: the Any360 adapter, called the way a translated import calls it;
- **direct**: the Any360 native function, without the ABI.

The runtime runs in tool mode and the bench runs on a guest XThread (entry 0x82000000), so both sides see a real guest thread, its PCR and its kernel state. Each row first checks that both sides answer the same (r3 and written memory) on 50 calls, then times a throughput loop. `sys_kernel_bench.exe 5` runs 5 repetitions; three such runs (`sys_kernel_bench_run1-3.txt`) were pinned to cores 0x0F00 under lane A after the full suite (lane AB) passed. `summary.txt` gives the median of the three.

Measured on origin/main 9f52a85 with the lock-free lookup applied (the dispatcher code main changed since is not in these runs).

## Bound model

bound = max(floor, work).

- floor: a no-op adapter (abi column) or a no-op direct call (direct column) in the same loop.
- work = max(cycles x cycle_ns, atomics x atomic_ns, bare host op), with cycle = 0.234 ns (4.28 GHz) and a locked CAS = 1.84 ns, both measured on this host.
- cycles = max(loads/3, stores/2, (loads+stores)/3, bytes/64, the work's own dependency chain).

Hand-derived chains:

- **RtlComputeCrc32** (256 B): fold of 256 B with VPCLMULQDQ in a tree (4 lanes, 3-cycle latency, 2 levels) then a Barrett reduction (2 multiplies + xors): about 30 cycles.
- **RtlTimeToTimeFields**: 100 ns ticks to days (one constant division), days to year (a 400/100/4/1-year chain of constant divisions), month from a table, then hours/minutes/seconds/ms (three more constant divisions); each constant division is a multiply-high plus shift (4 cycles): about 30 cycles and 8 stores.
- **RtlTimeFieldsToTime**: days from year/month (one table load, three constant divisions for the leap days) then one multiply-add chain to 100 ns ticks: about 18 cycles and 8 loads.

Dispatcher rows (KeSetEvent, KeResetEvent, KeWaitForSingleObject, NtSetEvent, NtClearEvent, NtPulseEvent, NtWaitForSingleObjectEx) count one atomic: the console takes the dispatcher lock once.

Verdict per row: **100x** when original / measured >= 100; **limit** when the ceiling (original / bound) is under 100x and the measured time is at least 75% of the bound; otherwise **open**.

## Rows checked against the console

Two rows are not compared with ReXGlue's answer because ReXGlue answers wrong (check mode `kConsole`: both Any360 paths must give the console's answer, and the original's answer is printed for information):

- **RtlUpcaseUnicodeChar('a')**: ReXGlue returns 'a' (a stub). The console returns 'A'; `sys_object_tests` asserts it.
- **KeSetEvent**: ReXGlue always returns 1 (Xenia's XEvent::Set). The console returns the previous signal state (0 on a cleared event).

## Artifact found and fixed

A first version rebuilt the KEVENT header before every call. ReXGlue then created a new host event every call (20-60 us) and three rows read as fake 1000x+ wins. The header is now written once and only the signal state is reset between calls; the reference's event calls cost 200-260 ns.

## Notes on rows

- Direct KeWaitForSingleObject skips APC delivery, which the adapter does; the gap between the two columns is that.
- Rows that are open only through the ABI (abi column open, direct limit: KeTls*, spin locks, IRQL calls, KeGet/SetCurrentProcessType) are the ABI glue's cost and belong to fx-abi (see 2026-12-10-fx-abi-glue).
- Most rows: ReXGlue costs 3-10 ns, so the ceiling is under 100x and the row can only be a limit, never 100x.
- Slower than ReXGlue, the next targets: RtlFillMemoryUlong, RtlCompareStringN, RtlMultiByteToUnicodeN, RtlUnicodeToMultiByteN, RtlInitUnicodeString, RtlTimeToTimeFields, InterlockedPush/PopEntrySList, RtlInitializeCriticalSectionAndSpinCount.
- RtlComputeCrc32: 392 ns on both sides against a 6 ns bound (ceiling 65x): the largest open gap, to do with PCLMUL.
- Event and wait rows: 7-22x faster than ReXGlue, ceilings 76-100x; the dispatcher's recursive mutex is what is left.

Median of three runs, abi column: 38 open, 12 limit, 0 at 100x. LIMITS.md gives the median bounds to tools/perf_index.py, and lists only the rows the bench finds at the limit; the open rows (slower than the original, or under 75% of the bound) stay without a bound there.

## Lock-free handle lookup

`ObjectManager::Lookup` now reads an atomic slot table (256 chunks of 1024 slots, made on first use, written under the lifetime mutex by AddHandle, HandleClosed and Reset) without taking a lock. The Nt event, semaphore, mutant and timer calls, ReferenceObjectByHandle and the waits use it. `sys_object_tests` HandleLookups covers valid, misaligned, out-of-range and closed handles, slot reuse, Reset, and a reader racing 200000 open/close cycles of one slot.

A/B, 5 interleaved runs each, lane A 0x0F00, medians (`lookup-ab/`), ns per call. Before and after were built in two worktrees with their own build directories (the before one from a fresh checkout of the base, removed since, so its exe was not hashed); the rows the change does not touch (RtlNtStatusToDosError, 1.00-1.04x) match while the lookup rows move 1.15-2.89x, which identical binaries cannot give:

| call | path | before | after | gain |
|---|---|---:|---:|---:|
| NtWaitForSingleObjectEx | abi | 68.4 | 59.6 | 1.15x |
| NtWaitForSingleObjectEx | direct | 63.8 | 55.3 | 1.15x |
| NtSetEvent | abi | 23.7 | 17.6 | 1.34x |
| NtSetEvent | direct | 23.1 | 14.6 | 1.59x |
| NtClearEvent | abi | 18.7 | 11.3 | 1.65x |
| NtClearEvent | direct | 17.7 | 10.6 | 1.68x |
| NtPulseEvent | abi | 32.5 | 11.5 | 2.84x |
| NtPulseEvent | direct | 31.7 | 11.0 | 2.89x |

The slot table costs 4 KiB per 1024 handles in use, plus 4 KiB of chunk pointers.
