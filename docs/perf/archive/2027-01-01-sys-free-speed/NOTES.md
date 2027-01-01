# Free calls: the release of a region no longer writes its pages; 16 MB reserve and contended sections analysed

No game launch. Off-game only. Machine lock lot G for every timed series; the memory bench is not pinned (the runtime
opens its process to all 16 logical processors).

## Change

- `MemoryManager::Release` only clears the region's bits in the heap's page map (`taken`, one bit a page). The page
  entries keep what the allocation wrote; `Heap::At` reads a page whose bit is clear as all zeros, and every reader goes
  through the bit (`QueryRegion`, `QueryProtect`, `QueryAllocationSize`, `SetProtect`, `ProtectVirtual`,
  `QueryStatistics`, the searches and commits). Before, `Release` cleared a 16 byte entry a page (64 KB for 16 MB).
- The window test of a top-down or bottom-up search reads the same bits a word at a time.
- Statuses, addresses, sizes, protections, memory contents, the calls to the shared owner and host allocations (0) are
  as before.

## Measured

Release rows from `medians.txt`: the whole bench, 3 alternated runs a side in one lock window; ns, median (min-max).
"after write": the free of the pass that writes one byte a 4 KB page, where both sides free pages they have touched.
0 host allocations a call on Any360's side. The "before" values match the archive of
2027-01-01-sys-alloc-section-speed.

| call | original | before | after | original/before | original/after |
|---|---:|---:|---:|---:|---:|
| NtFreeVirtualMemory 1 MB | 265 | 470 (460-500) | 320 (300-460) | 0.56x | 0.83x |
| NtFreeVirtualMemory 1 MB, no zero | 180 | 280 (280-280) | 150 (150-280) | 0.64x | 1.20x |
| NtFreeVirtualMemory 1 MB, 64 KB pages | 110 | 210 (190-210) | 190 (160-200) | 0.52x | 0.58x |
| NtFreeVirtualMemory 1 MB, reserve only | 180 | 290 (290-530) | 150 (150-150) | 0.62x | 1.20x |
| NtFreeVirtualMemory 16 MB | 1940 | 4660 (4640-4700) | 2120 (2110-2340) | 0.42x | 0.92x |
| NtFreeVirtualMemory 16 MB, no zero | 1770 | 3990 (3950-4210) | 1840 (1830-1880) | 0.44x | 0.96x |
| NtFreeVirtualMemory 16 MB, 64 KB pages | 345 | 640 (600-950) | 450 (410-630) | 0.54x | 0.77x |
| NtFreeVirtualMemory 16 MB, reserve only | 1785 | 3970 (3950-4200) | 1850 (1830-1900) | 0.45x | 0.96x |
| MmFreePhysicalMemory 1 MB | 275 | 540 (530-540) | 380 (380-390) | 0.51x | 0.72x |
| MmFreePhysicalMemory 1 MB, after write | 320 | 830 (720-890) | 530 (470-640) | 0.39x | 0.60x |
| MmFreePhysicalMemory 16 MB | 3645 | 6240 (6070-6390) | 4040 (3950-4170) | 0.58x | 0.90x |
| MmFreePhysicalMemory 16 MB, after write | 3810 | 7090 (6500-8720) | 4370 (4030-5870) | 0.54x | 0.87x |

- `recycled-rows/medians.txt` (`sys_memory_bench recycled`, 5 alternated runs a side) shows the same direction with
  two modes on both sides on several rows (16 MB zeroed release before: 4320-8030 ns).
- The allocation rows show no difference from the change outside the spread. Two rows of an earlier series looked slower (16 MB commit at a base
  + write, 1 MB decommit); 5 more alternated runs do not show it (`commit-rows/medians.txt`).
- A run of the recycled rows alone leaves the reference's heap nearly empty, and its allocation calls are then much
  faster than after the fresh rows (16 MB reserve only: 4.6 against 58 us; 64 KB physical: 1.3 against 17 us), while
  Any360's do not move. The allocation ratios of `medians.txt` are for a populated heap.
- `sys_memory_bench` changed: the timers inside the claim and release callbacks run in a pass of their own for the
  recycled rows (fresh rows are timed with them on), the free of the "+ write" pass is printed, and blocks of 64 KB and
  less are also freed 256 in a row ("batched"), a single timer read being too coarse for them.

## What is left

- A release mirrors itself in the runtime's heap (`ReleaseInRuntime`, `layer/host/rexglue/src/system.cpp`; the bench's
  copy). That release is nearly the whole of Any360's time on the large rows (the "runtime part"
  column, timed in a separate pass). The original's call is about the same release, so these rows are bounded near 1x
  while both allocators share the address space. A measured property of the arrangement, not a limit proof of the call.
- `MmFreePhysicalMemory` 1 MB: the runtime's release alone (366 to 377 ns) is above the original's call (270 ns). Why: not
  established. With both sides' pages touched the ratio is no better (0.49x to 0.60x), so a zeroed against untouched block does
  not explain it alone; the size of what Any360's zeroing leaves in the caches was not varied.
- Small blocks (4 KB to 64 KB): mostly 0.6x to 0.9x, some tens of ns a call above the original; not split further.

## 16 MB reserve (0.41x fresh, 0.60x recycled): unchanged

The claim in the runtime's heap is 56 of 68 us fresh and 85 of 97 us recycled, more than the original's whole call (28
us fresh; recycled 58 us after the fresh rows, 4.6 us in a nearly empty heap). The claim commits the range read-write even for a reservation (`ClaimInRuntime`), which makes reserved pages
accessible to the guest and lets a later commit of them go without a call. Claiming a reservation only would change what
a touch of reserved memory does, and need a second callback from `MemoryManager` to the host on every commit of reserved
pages. Not done, not measured. Any360's own part is about 12 us (search and one entry a page).

## Critical sections, 2 threads (analysis only, `threading.cpp` and the waits unchanged)

`section_medians.txt`: medians of 3 runs a configuration (the original: 6), pinned to 4 logical processors and unpinned.
`sys_wait_bench section <mask> <ns>` sets the spin before sleeping for that run (`SetSectionSpin`, default 5000).

Pinned, processor time in `Enter` a take (us) and wake latency median (us):

| held | original | Any360, spin 5 us | Any360, spin 0 |
|---|---:|---:|---:|
| 200 us | 5.13 / 5.4 | 9.50 / 5.5 | 4.51 / 5.5 |
| 20 us | 2.83 / 5.2 | 4.05 / 1.2 | 2.53 / 5.3 |
| 0.3 us | 0.32 / 0.6 | 0.35 / 0.8 | 0.41 / 1.2 |

- The extra processor time with 2 threads is the 5 us the first waiter looks for its turn before sleeping
  (`ObjectManager::WaitForSection`, `before == 0`). Without it `Enter` costs no more than the original's when held 20 or
  200 us.
- It buys latency only when the owner leaves within the 5 us: held 20 us, 1.2 against 5.3 us. Held 200 us it buys
  nothing and costs about 5 us of processor time a contended take.
- Only the first waiter spins. With 4 or 8 threads most waits find another waiter already there, and `Enter` costs
  about the original's or less (archive of 2027-01-01-sys-alloc-section-speed).
- Each processor figure holds two cycle counts, about 200 ns.
- What the console's kernel does between the header's spin count and the sleep: unknown. The default stays 5 us.
  Possible next step, not done: stop spinning on a section whose last spins expired.

## Tests

`sys_object_tests`: new `MemoryModelTests` compares every page's `QueryRegion`, `QueryProtect`,
`QueryAllocationSize` and `QueryStatistics` with an eager model over 4000 random calls (reserve, commit at a base,
release, decommit, protect, physical allocate and free) on a virtual and a physical heap; it passes on the code before
and after. `sys_object_tests` and `sys_section_tests` pass. The full suite was not run (only these targets were built).

## Open

- What the console leaves in a new physical block: unknown. Any360 keeps zeroing it; the zeroing is the gap on the
  `MmAllocatePhysicalMemoryEx` rows. An open question, not a limit.
- Neither 100x nor a limit proof for the free or reserve calls.
- Not measured: Linux, a title in game.
