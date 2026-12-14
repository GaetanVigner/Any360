# Overlapped reads: completion order and the APC's thread

A title crashed (guest access violation on its main thread, about a minute into its menus) on 0.1.785 with overlapped
reads on, and not on 0.1.726; overlapped reads went off by default in 0.1.800 while this was open. Review of
`FileSystem::ReadFileOverlapped` / `IoThread` / `Complete` found two faults new with them:

- Order: two I/O threads took the queue, so back-to-back reads could complete out of order. A title that waits for its
  last read and then reads the earlier buffers found them half filled. Now one I/O thread takes the reads in the order
  asked, as a device's queue completes them.
- The APC's thread: a read with an APC routine kept only the KTHREAD's address. A thread that ended with its read in
  flight could be freed and its block handed to a new object, and the late APC would then run on whatever thread took
  that address. The read now holds a reference on the thread until its APC is queued (as the kernel's IRP does).

`sys_async_io_tests` checks both: eight reads queued while the I/O thread is held (a 192 KB one first, then seven of
256 bytes) on a file bound to a completion port must come out of the port in the order asked; and a stand-in thread
dropping its own reference with a read in flight must keep its address (the test first checks the heap does give a
freed block's address back).

- `ctest-old-code.txt`: the new tests on the old `files.cpp` (two I/O threads, no reference), 5 runs: 5-8 failing
  checks each, the order check (line 243) in every run and `next != thread` (line 267).
- `ctest-fix.txt`: with the fix, 5 runs, 0 failing checks each.
- `proof.ps1`: how both were built and run (machine lock, old file restored after).

Overlapped reads stay off by default in this change; they come back on in a separate commit once the title that
crashed runs clean with them on.
