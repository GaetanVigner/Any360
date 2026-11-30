# Overlapped file reads on the layer's I/O threads (2026-11-30)

The stream baseline found no read in flight (`../2026-11-30-bench-stream-baseline/`): any360::sys completed every
`NtReadFile` inside the call, even on a handle opened for overlapped reads (STATUS_PENDING answered, the bytes already
there), so a title's reads never overlapped its work.

## The change

- `FileSystem::ReadFileOverlapped` (called by the `NtReadFile` export): a read on a handle opened without
  FILE_SYNCHRONOUS_IO_*, given its offset, with something to tell the title it ended (an event, an APC routine, or a
  completion port the file is bound to), goes to the layer's I/O threads (two, started on the first such read) and
  answers STATUS_PENDING at once; its event is cleared when it is queued. On an I/O thread: the guest write hook told
  (`any360/sys/guest_writes.h`), the bytes read from the host file (the handle's host file shared: a close does not end
  a running read), then the I/O status block written, then the event set, the completion port's packet queued (the port
  referenced from queuing to completion) and the APC routine queued on the thread that asked.
- Completed in the call as before: synchronous handles; reads at the file's position (no offset, or the position's
  sentinel), which keep the order of the file's position; reads with nothing to tell the title they ended (it could
  only poll the status block); `NtReadFileScatter`; XAM's Win32 `ReadFile` (its OVERLAPPED is completed at once, as the
  reference does).
- `NtCancelIoFile` and the handle's close: its reads still queued complete with STATUS_CANCELLED (status block, event,
  port packet; no APC, as for any failed read); a read already started completes as it ends.
- `SetAsyncIo(false)` (the ReXGlue host's `any360_sys_async_io`, the bench's `--sync-io`): every read completes inside
  its call. `reads_in_flight()`, `reads_queued()`, `DrainIo()`; `HoldIo()` holds the I/O threads (tests).
- The bench's stream report gives the reads still in flight when the title starts to wait.

## Tests (`sys_async_io_tests`, registered with the suite)

- A read: STATUS_PENDING and queued; then its status block (success, 32 KB), its bytes, its event set, one port packet
  (the file's key, the APC context, the status and count) and no second one, one APC on the thread that asked, the
  guest write hook told once. Past the file's end: STATUS_END_OF_FILE, 0 bytes, event and packet.
- Left synchronous: a synchronous handle, a read at the file's position, a read with nothing to tell its end, the switch
  off.
- 64 reads of 16 KB in flight across four files, one event each: all complete, bytes right, events set, none left in
  flight, the queued count right.
- Cancelled, and closed, with four reads queued (I/O threads held): each completes once with STATUS_CANCELLED, the event
  set, four port packets, the buffers untouched.
- 10 runs beside 12 busy loops on 0x3F00 and 5 idle: all pass. ctest without the bench (40 tests) passes on 0x3F00,
  `host_system_tests` (the export through the ReXGlue host) included.

## Not measured yet

The stream scene with and without `--sync-io` (reads in flight at the wait, I/O wait ms a frame, title main ms, FPS and
lows, 0xC000 + Radeon and 0xFFFF + NVIDIA) and the in-game check wait for the owner to resume benchmark runs.
