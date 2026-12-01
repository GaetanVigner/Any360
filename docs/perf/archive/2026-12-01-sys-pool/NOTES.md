# 2026-12-01: the kernel pool on size classes; the dispatcher wake checked

## What changed

`ExAllocatePool`, `ExAllocatePoolWithTag`, `ExAllocatePoolTypeWithTag` and `ExFreePool` used to hand out whole
4 KB pages through `MemoryManager::AllocatePages`. Each call was a scan of the 4 KB heap's page table under the
memory manager's lock, about 1 us a pair. The jobs scene showed it at 1.1-2.2 us a call.

They now go through `any360::sys::PoolAllocator` (`layer/sys/include/any360/sys/pool.h`):

- **Slabs and classes.** Blocks up to 2024 bytes come from 64 KB slabs. There are 23 size classes, 32 to 2032 bytes
  a slot with the header included.
- **Free slots.** Each class keeps a host-side stack of free slots. A freed slot is the next one handed out.
- **Slab bookkeeping.** A slab is found from an address through a page-number map. Each class keeps at most one
  empty slab; another one is given back.
- **Placement.** Slabs come from the top of the 4 KB heap (a new `top_down` flag on `AllocatePages`), away from the
  low addresses titles reserve themselves.
- **Allocations and locking.** Steady allocate/free makes no host allocation. One mutex covers the pool.
- **Alignment and zeroing.** A block is 16-byte aligned and zeroed, as the whole pages were.
- **Header.** The 8 bytes before a block hold an NT-style pool header:
  - byte 0: previous size, in 8-byte units;
  - byte 1: pool index (0);
  - byte 2: block size, in 8-byte units;
  - byte 3: pool type + 1 while allocated, 0 once freed;
  - bytes 4-7: the tag, big-endian as the title passed it. `ExAllocatePool` gets 'None'.

  The layout follows NT's POOL_HEADER. It is not verified against the 360 kernel's own; no known title reads it.
- **Freeing.** A small block is freed by any address inside it. A second free of a small block is counted and ignored,
  and its slot is never handed out twice.
- **Large blocks.** Blocks over 2024 bytes stay whole pages, freed by an address in their first page, as before.
- **Trim.** `PoolAllocator::Trim` gives every empty slab back.
- **Test memory.** sys_net_tests now gives the memory manager a heap inside its guest buffer: top-down slabs landed past its 256 KB.
- **Signatures.** `Xam::FreePool` and `XNetQosRelease` now take the guest, to write the header.

Per-thread caches were not added. Four threads allocating at once cost about 50 ns a pair each (200 ns of wall time
for 4 x 100,000 pairs), against 35-43 ns alone. The jobs scene makes 128 pool calls a frame, so contention is not
where its time goes.

## Tests (sys_object_tests PoolTests, plus the SonicTests pool check)

- Every size from 1 to 2024 bytes:
  - 16-byte aligned;
  - the header's block size matches the slot and covers size + 8;
  - type + 1 while allocated, 0 after the free;
  - the tag as given;
  - zeroed after the slot was dirtied and freed;
  - the same slot handed back.
- The exports' tags.
- A free by an inside address.
- A double free: counted, and the slot is handed out once.
- A large block: whole pages, zeroed, freed.
- Four threads, 20,000 operations each: no block shared, nothing left in use.
- Ten rounds of 3000 mixed blocks end with the slabs of the first round, at most one empty slab a class. Trim leaves
  0 slabs.
- 10,000 allocate/free pairs: no host allocation.

## Micro-benchmark (`sys_object_tests --bench-pool`, median of 7 x 100,000 pairs; pool-*.txt, rerun-*.txt)

| allocate + free pair | 0xFF | 0x3 | bytes / allocations a pair |
|---|---:|---:|---|
| pool, 64 B | 39.1 ns | 38.8-43.0 ns | 0 / 0 |
| pool, 256 B | 34.3 ns | 35.5-36.5 ns | 0 / 0 |
| pool, 1024 B | 40.7 ns | 42.3-42.8 ns | 0 / 0 |
| whole pages (before), 64-1024 B | 1037-1054 ns | 1048-1070 ns | 0 / 0 |
| host malloc / free (+ memset), 64-1024 B | 25.2-28.7 ns | 26.9-32.1 ns | not seen by the meter (malloc) |

- **Against the whole pages:** 25-30x faster.
- **Against the host's malloc:** 1.3-1.5x slower. The pool also zeroes the block, writes the header and takes its
  lock.
- **Original:** the reference runtime's `__imp__ExAllocatePool` could not be timed through `sys_abi_bench`. It
  faults (access violation) outside its runtime, since it needs its own kernel memory set up. No original figure.

## Jobs scene A/B (5 v 5, 6000 frames, uncapped; jobs-small/, jobs-laneA/)

| | small 0x3 + Radeon | lane A 0xFF + NVIDIA |
|---|---|---|
| ExAllocatePool ns a call | 1025 -> 110 | 2142 -> 221 |
| ExFreePool ns a call | 63 -> 58 | 1277 -> 175 |
| FPS (median) | 278.0 -> 277.0 (z 0.10) | 770.9 -> 774.2 (z -0.73) |
| 1% low | 191.8 -> 193.4 | 565.0 -> 565.8 |

The pool calls' time a frame goes from 0.07 to 0.01 ms on small, and from 0.22 to 0.025 ms on lane A. The frame
rate difference is not proven at 5 runs; the scene is bound elsewhere.

## The NtReleaseSemaphore question (wake-*.txt)

The jobs table showed NtReleaseSemaphore at 0.37 ms a call on two cores in one run. Its mean in the five runs a
variant here is 18-20 us on small and 9 us on lane A. That is a tail: about one call in twenty preempted, not the
call's own cost.

`sys_object_tests --bench-wake` reproduces the scene's pattern on the dispatcher alone:

- the main thread releases a semaphore by 4;
- 4 waiting workers spin 20 us each;
- the last worker sets an event the main thread waits on.

Two builds, 3 alternating runs each:

- **before:** waiters notified under the dispatcher lock, as today;
- **deferred:** waiters marked woken under the lock and notified after it is released, so a woken thread never finds
  it held. The patch is kept in this folder (wake-deferred.patch), not applied.

| | small 0x3 release | small frame | lane A release | lane A frame |
|---|---:|---:|---:|---:|
| before (median) | 1.9 us | 51.0-51.2 us | 5.4 us | 34.4-34.5 us |
| deferred (median) | 2.0-2.2 us | 50.5-50.7 us | 5.3-5.4 us | 34.3-34.4 us |

The release costs 2 us on two cores either way, with a 99th percentile of 4.1 us. Deferring the notification gains
nothing measurable, so no change goes in (no half features).

How this compares with NT:

- NT's KeReleaseSemaphore (Increment 1, the semaphore boost) readies waiters in FIFO order. Each gets its priority
  raised by the increment.
- With equal base priorities, a woken waiter outranks the releaser, so on NT too it preempts the releaser when they
  share a processor.
- The 360 kernel behaves the same way. Titles there pin their threads to hardware threads, which keeps the case rare.

The tail in the scene is therefore scheduling by the host, with the render, audio and timer threads competing on two
cores, not the call. Next: `--any360_hitch_trace_ms` on the jobs scene, to see which thread holds the core in the
slow releases.
