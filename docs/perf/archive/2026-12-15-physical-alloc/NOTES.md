# MmAllocatePhysicalMemoryEx: page search on bitmaps, large blocks zeroed past the caches

Follow-up of 2026-12-15-guest-heap-profile, which found the titles' heap calls cheap and the physical allocation
(any360::sys MemoryManager::AllocatePhysical, under XPhysicalAlloc and XMemAlloc) at 45-100 us a call.

## Where the time went (Crackdown loading, crackdown_phys_trace.tsv, from phys_probe_v2.patch)

1,931 calls, 366 MB: search 69.5 ms, zeroing 79.5 ms, claim in the runtime 14.1 ms.
- Search: top-down over the 4 KB view, one page a step past each taken page (8,477 steps a call on average, 82,035
  at most): the small calls (1,640 of 4 to 64 KB) were 42 us each, nearly all search.
- Zeroing: 311 of the 345 MB in blocks over 64 KB were pages never written before; 66 blocks over 1 MB took ~1 ms each.
  At ~5 GB/s it is the host's first-touch page faults, not the fill (zero_bench.cpp, 512 MB in 4 MB blocks, this PC):
  memset 7.9 GB/s on fresh pages and 57-66 GB/s on touched ones; non-temporal stores 12.9-13.5 GB/s fresh, 57-65
  touched; PrefetchVirtualMemory first makes it worse.
- Claim (AllocFixed commit in the runtime's heap): 4 us small, ~100 us over 1 MB. Left as it is: pre-claiming would
  change the addresses the runtime's own allocator hands out.

## Change

- Each heap keeps a bitmap of its taken pages beside its page table, kept in step wherever a page's state changes
  (take, AllocFixed, Release, MarkForeign); the physical page map is a bitmap too. A window is tested against
  the heap's word or'ed with the physical words of the other views.
- Top-down requests of up to 64 pages (the small ones) search a word of 64 pages at a time: the starts of free runs
  of the size (the 128-bit word pair anded with itself shifted), masked by alignment and range; the highest start is
  the window the page-by-page search would reach first. A refused claim marks what the runtime holds and the search
  goes on below. Larger requests keep the window walk, which now skips a whole run of taken pages at once.
- Blocks of 1 MB and more are zeroed with non-temporal stores (fresh pages: 1.7x the memset rate).
Guest-visible behaviour unchanged: same addresses (the random fragmentation tests compare every result against what
a one-window request gets), alignment, range, protection, zeroed contents, the same failure when full.

## Tests (objtests_b5.txt: sys_object_tests, 0 failing checks)

- random fragmentation, both directions, bounded and aligned, 4 KB and 64 KB views sharing physical pages: 0 missed
  windows, 0 out of bounds (as before);
- beside a shared owner holding scattered ranges and refusing claims on them: 999 allocations, 0 missed windows, none
  in its ranges;
- exhaustion (63 pages then a failure, the freed page given back) and 4 threads allocating/freeing 4-12 KB at once:
  7,629 allocations, 0 overlapping pages, the view whole after;
- blocks of 12 KB, 1 MB and 3 MB written 0xCD, freed and allocated again: all zero.

## sys_abi_bench (bench_base_b5.txt / bench_new_b5.txt, fastest of 5, 3 rounds, lane A cores 8-11)

4 KB view fragmented as Crackdown's loading leaves it (2,000 pages taken, every third freed), Any360's side alone
(the reference runtime's call needs its own kernel memory):
- 8 KB + MmFreePhysicalMemory: 5,464-5,561 ns -> 427-819 ns (12x), 0 B / 0 host allocations a call before and after;
- 4 MB + free, pages already written: 61-67 us -> 69-71 us (non-temporal stores lose ~10% on touched pages, which
  the in-game run, mostly fresh pages, outweighs).

## In game (ingame/*.tsv, Crackdown start + loading, 90 s, alternated)

| | calls | ms in physical allocation | us a call |
|---|---|---|---|
| main, 4 cores (2 runs) | 1866 / 1867 | 147.3 / 145.9 | 78.9 / 78.2 |
| branch, 4 cores (2 runs) | 1865 / 1862 | 88.4 / 88.2 | 47.4 / 47.3 |
| main, 2 cores | 1880 | 171.7 | 91.3 |
| branch, 2 cores | 1887 | 104.8 | 55.6 |

-40% (~58 ms on 4 cores, ~67 ms on 2) of a ~45 s load. Wall-clock load time cannot resolve that and was not claimed.

## Limit (why not 100x a call)

What is left per call is the first touch of fresh host pages: ~300 MB of never-written pages at the measured 13 GB/s
non-temporal rate is ~23 ms, plus the runtime's commit (14 ms). Below that the pages must already be faulted in,
which moves the cost to the title's first write, not away. The search on small requests is now a few hundred ns.
