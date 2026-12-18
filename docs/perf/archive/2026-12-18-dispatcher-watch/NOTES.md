# Dispatcher header writes past a host's watch (2026-12-18)

## The bug

Far Cry 3 froze about 62 s into loading after New Game (2 runs of 2, Any360 0.1.896): an ABBA deadlock between
`ObjectManager::dispatcher_mutex_` and the reference runtime's global critical region.

- The runtime's interrupt thread holds the global lock while the guest's ISR runs (`FunctionDispatcher::ExecuteInterrupt`).
  The ISR calls KeSetEvent and waits for `dispatcher_mutex_`.
- The audio thread's KeSetEvent holds `dispatcher_mutex_` and stores the event's signal state. The event sits in a
  physical page the renderer watches (written-to pages are read-only until written), so the store faults, and the
  runtime's MMIO handler waits for the global lock.

Every dispatcher routine that writes an object header under the lock had the same shape: SetEvent, ResetEvent,
PulseEvent, ReleaseSemaphore, ReleaseMutant, SetTimer, CancelTimer, Poll (timers falling due), and a wait taking a
synchronization event, a semaphore, a mutant or a synchronization timer (`TrySatisfy`).

## The fix

Under `dispatcher_mutex_`, header stores go through `Guest::unwatched`: a physical view's address (0xA0000000 up) is
written through the runtime's own mapping of physical memory (`g_physical_membase`), which no watch protects, so the
store never faults. The ranges written that way are kept per thread and told to the host's write hook
(`TellGuestWritten`, the hook `BeforeGuestWrite` already calls) when the thread's outermost `HeaderScope` ends, after
the lock is released: the renderer still sees the page written, and the global lock is taken without the dispatcher
lock held. Addresses outside the physical views, and hosts that set no physical mapping, store as before.

The view at 0xE0000000 starts at physical 0x1000 (the reference's `PhysicalHeap::GetPhysicalAddress`), whatever the
host's mapping offset; an address whose physical offset would pass 512 MB stores through `host()`.

Rejected: touching the header before taking the lock (the renderer can watch the page again between the touch and the
store); taking the global lock around the dispatcher (every signal would wait for interrupt dispatch).

## The test

`sys_dispatcher_watch_tests`: physical pages mapped twice (the watched view and the runtime's mapping), a fault handler
that takes a stand-in global lock, the write hook taking it too. For each routine above, one thread holds the global
lock and then sets an event while another runs the routine on an object in a watched page. Both must end within 10 s,
the header must hold the expected value, no write fault, the range told to the hook. Old code: `SetEvent: deadlock
between the dispatcher and the global lock` (exit 1); fixed: all pass.

## Cost

`sys_kernel_bench 5 Event` (3 runs each, lane A cores 8-11; best of runs, Any360 ns a call):

| Call | Before | After | Bytes / allocations a call |
|---|---:|---:|---|
| KeSetEvent | 2.38 | 2.38 | 0 / 0 both |
| KeResetEvent | 2.58 | 2.57 | 0 / 0 both |
| NtSetEvent | 2.38 | 2.42 | 0 / 0 both |
| NtClearEvent | 2.38 | 2.38 | 0 / 0 both |

The originals ran slower in the after runs (other sessions' games on the machine), the Any360 rows did not move.
The bench's events are not in a physical view:
the path a title's physical events take adds the hook call after the lock (the runtime's global lock, as the fault
took before). Outputs: `kernel_bench_events_before.txt`, `kernel_bench_events_after.txt`.
