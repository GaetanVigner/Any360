# Xbox Live's background download status calls (2026-12-22)

Burnout Paradise's title DLL (BURNOUTUPDATE.XEX) imports XamBackgroundDownloadItemGetStatus (ordinal 2511) and
XamBackgroundDownloadItemGetHistoryStatus (2513). They were its last two system calls not native in Any360; neither
blocked it (the game reaches gameplay). With them, all 294 of its kernel and XAM imports are native.

## What the title does with them

sub_88677B58 (BURNOUTUPDATE.XEX) calls GetStatus(item, a 592-byte block, 0, 1, out1, out2, out3) with the three
outputs zeroed first:

- all three still 0: it answers ERROR_NOT_FOUND (1168) itself;
- out3 set: it answers GetStatus's return value;
- out1 or out2 set: it calls GetHistoryStatus(item, block, 1) and answers ERROR_DISK_FULL (112) as is, anything else
  as ERROR_IO_PENDING (997).

## Any360

A console that never signed in to Xbox Live has an empty download queue and no history. Both calls return
ERROR_NOT_FOUND (1168) and write nothing; Burnout then takes its own "not found" branch. The reference runtime
(ReXGlue) stubs both: they log and return whatever r3 held.

## Tests

`sys_io_tests` runs both against their model on Burnout's argument shapes (item ids, the block, null and valid output
pointers), 64 random trials each: the status, and every byte of both test blocks unchanged. Both 64/64.

## Benchmark (`sys_abi_bench 5 BackgroundDownload`, sys_abi_bench.txt)

| Call | original (ReXGlue stub) | Any360 | B/call | allocs | speed |
|---|---|---|---|---|---|
| XamBackgroundDownloadItemGetStatus | 116.8 ns | 2.3 ns | 0 | 0 | 50.5x |
| XamBackgroundDownloadItemGetHistoryStatus | 106.2 ns | 2.1 ns | 0 | 0 | 51.2x |

Floor: an empty function through the same loop costs 2.03 ns a call. (An earlier run: 94.0 -> 2.1 ns and 110.3 -> 2.5 ns, floor 1.98 ns.)

## Why 100x cannot be reached

The native is one register write, so it runs at the cost of the call itself (2.1-2.3 ns against the 2.03 ns floor).
100x on the 106-117 ns original would need 1.1-1.2 ns a call, under the cost of an empty function through the ABI.
The most any implementation can reach is 117 / 2.03 = 58x and 106 / 2.03 = 52x; Any360 is at 50.5x and 51.2x.
