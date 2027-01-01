# Allocation calls: where their time goes; contended critical sections measured

No game launch. Off-game only.

## What was measured

- `sys_memory_bench` (new): `NtAllocateVirtualMemory` / `NtFreeVirtualMemory` and `MmAllocatePhysicalMemoryEx` /
  `MmFreePhysicalMemory`, the reference runtime's `__imp__` and Any360's adapter through the PowerPC ABI on a guest
  thread, reference kernel running. Any360's manager claims and releases each range in the runtime's heap, as a title's
  host sets it. "fresh" = pages never committed before, "recycled" = the same pages allocated again, "+ write" = one
  byte written in every 4 KB page after the call. Medians of single calls, 3 alternated runs a side; `medians.txt`.
- `sys_wait_bench section` (new section): 2, 4 and 8 threads on one critical section; `section_medians.txt`.
- Machine: machine lock lot G for the timed series. The runtime opens its process to all 16 logical processors, so the
  memory bench was not pinned; the section bench was run both unpinned and pinned to 4 logical processors.

## Where the time goes

- Zeroing is most of a committing call. 16 MB recycled: about 2.8 ms zeroed against 95 us with `MEM_NOZERO`; 1 MB:
  170 us against 9 us.
- What zeroing costs there is mostly the first touch of the pages, not the fill: "no zero + write" (16 MB recycled
  2.0 ms, 1 MB 127 us) is close to the zeroed call. The runtime's release of a virtual region leaves its pages
  inaccessible (`BaseHeap::SyncHostPageAccess`, ReXGlue SDK), and the first access after reuse faults again. A title
  that writes what it allocates pays that fault with or without the zeroing.
- The rest of a large virtual call is the runtime's claim: 16 MB no zero 95 us, of which claim 85 us; reserve only the
  same (the claim commits the range even for a reservation). Release of 16 MB: 4.0 us, of which the runtime 1.8 us.
- Physical allocations: the reference runtime does not zero them at all
  (`MmAllocatePhysicalMemoryEx_entry`, `xboxkrnl_memory.cpp`), Any360 does. That is the whole gap on those rows
  (16 MB: 87 us against 2.7 ms). What the console leaves in a new physical block: unknown (nothing on it in
  `docs/`; no title's code examined). Any360 keeps zeroing.

## Change

- A commit zeroes with one `memset` call a 4 KB page, both for a search and at a fixed base. A fixed-base commit used
  to list its new pages in a `std::vector` (and `AllocFixed` its claimed runs in another): 1 to 22 host allocations a
  call, now 0.
- Same bytes zeroed, statuses, addresses and protections as before.
- Gains (before -> after): zeroed 1 MB and 16 MB recycled 1.23x to 1.26x; 1 MB fresh 1.15x to 1.17x; fixed-base commit
  on touched pages 4 KB 70 -> 50 ns, 64 KB 750 -> 500 ns, 1 MB 10.8 -> 8.9 us, 16 MB 156 -> 140 us. 16 MB fresh:
  no difference outside the spread (2 calls a run: no evidence either way).
- "64 KB fresh, no zero" reads 830 -> 1030 ns on a path the change does not touch. The same code gave 990 and 830 ns
  in two other builds (`zeroing-variants/stores_*`): the row has two modes.
- Why one call a page is faster than one call over the block on this host: not established, only measured.

## Tried and not kept

- Removing the vectors alone, one `memset` a run: 16 MB fixed-base commit on touched pages got slower (173 -> 252 us,
  `zeroing-variants/stores_after_run*`), which led to the chunk size comparison.
- Non-temporal stores (`ZeroPages`) on the virtual path (`stores_nt_run*`): no gain.
- Chunks of 4 KB against 64 KB (`chunk_c1000_run*`, `chunk_c10000_run*`): alike; 4 KB kept.
- 4 KB `memset` chunks for physical blocks instead of `ZeroPages` (`chunk_c1000p_run*`): 1.16x to 1.2x better on
  recycled pages, worse on fresh ones (1 MB 214 -> 284 us, 16 MB 4.07 -> 4.61 ms). Physical path unchanged.
- Not zeroing pages the host hands out zeroed: `MemoryManager` cannot tell which those are. Its tables say nothing
  about bytes after `Reset`, release or decommit; the physical views share pages; the runtime's allocator uses the same
  address space and releases ranges it wrote. It would need the host to declare fresh ranges, and "+ write" shows the
  title pays the fault anyway.

## Critical sections (measured only, `threading.cpp` unchanged)

- Wake latency: both sides about 5 to 6 us at the median when the waiter sleeps. With 2 threads and a section held
  20 us, Any360 1.2 us against 5.2 us (its first waiter looks for its turn before sleeping).
- Processor time: Any360's `Enter` costs more with 2 threads (held 200 us: 9.2 against 4.8 us; 20 us: 3.9 against
  2.7 us), about the same or less with 4 and 8. Each processor time holds two cycle counts, about 210 ns.
- A section held 0.3 us with 4 or 8 threads: Any360 does 6% to 14% fewer takes a second.
- Any360: no host allocation a call in the steady state. The reference's heap is in its DLL and not seen by the meter.
- "Wake latency" counts the takes whose `Enter` began before the previous owner's `Leave`, from just before that
  `Leave` to the `Enter` returning.

## Tests

`sys_object_tests` (`MemoryTests`): every byte after a search commit and after fixed-base commits over free, reserved
and committed runs, `MEM_NOZERO`, a run the shared owner refuses, and 0 host allocations. Before the change its four
allocation checks failed (`objtests_before_fix.txt`, byte checks passing).

## Open

- Still slower than the reference: physical allocations without a write (0.02x to 0.8x, the zeroing above; recycled
  1 and 16 MB with a write still 0.86x and 0.75x), `MmFreePhysicalMemory` (0.54x to 0.8x), `NtFreeVirtualMemory`
  releasing 1 MB or more (0.44x to 0.64x) and 16 MB reserve only (0.39x to 0.59x).
- Neither 100x nor a limit proof for these calls.
- Not measured: Linux, a title in game, `XamAlloc`, the kernel pool's pages and the encrypted heap (still one `memset`
  over the block).
