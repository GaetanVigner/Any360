# Overlapped reads: a close no longer cancels them

A title crashed at boot with overlapped reads on, in about 1 launch out of 3 (0.1.785, and again on 0.1.810 after the
order fix): its parser read an element count from a buffer that still held its placeholder text and walked guest memory
until it hit an unmapped page.

The file log of 5 boots with overlapped reads on (`boot-file-log.txt`) shows how the title loads its startup packs: it
opens the file, asks for an overlapped read, closes the handle, then waits for the read's event. `FileSystem::OnClose`
cancelled every read still queued on the file. When the close came before the I/O thread took the read, the read
completed with STATUS_CANCELLED and 0 bytes, the event was still set, and the title parsed the untouched buffer.

On the console a close does not cancel a read already asked for; CancelIo does. Now a queued read goes on after its
handle is closed: it holds its own host file, so a new handle (even one with the closed one's value) cannot take it
from under the read. CancelIo still cancels with STATUS_CANCELLED.

`sys_async_io_tests` covers it: reads queued while the I/O thread is held, then the handle closed: each completes with
STATUS_SUCCESS and its bytes, its event set and its port packet queued; and a read queued, its handle closed, a new file
opened and read: each read has its own file's bytes. The CancelIo case is unchanged.

- `ctest-old-code.txt`: the tests on the old `files.cpp`, 3 runs: 10 failing checks each.
- `ctest-fix.txt`: with the fix, 3 runs, 0 failing checks each.
- `proof.ps1`: how both were built and run (machine lock, old file restored after).

Overlapped reads stay off by default in this change; they come back on in a separate commit after 10 or more clean
boots of that title with them on, on this build.
