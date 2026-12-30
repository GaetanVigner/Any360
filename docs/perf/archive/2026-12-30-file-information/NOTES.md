# File times, attributes, mode and allocation; NtOpenFile's options

## What was wrong

- `NtSetInformationFile` class 4 (`FileBasicInformation`) answered success and applied nothing. GTA IV stamps each cached
  archive with its source's last write time and reads it back at the next start; see `2026-12-30-gta4-0.1.1533`.
- Class 16 (mode) was accepted and forgotten; class 19 (allocation) moved the end of the file.
- `NtOpenFile` read the share access (fifth argument) as the open options (sixth).

## Evidence in title code

- GTA IV 829A3DF8, XAPI's `SetFileTime`: the 40-byte block is zeroed, only the times given are written, never the change
  time nor the attributes. So 0 leaves a field.
- GTA IV 829A3F10, XAPI's `SetFileAttributes`: `(a & 0x3127) | 0x80`, the times 0.
- `NtOpenFile`: r7 holds a share access and r8 the options in the 13 titles read (7 / 0x4020, 7 / 0x4040, 7 / 0x4021,
  3 / 0x4021, 1 / 0x60).
- GTA IV 827F0E50 writes the last write time, 827F0DE8 reads it with FindFirstFile, all 64 bits. The code that compares the
  two was not found: that the copies stop is expected, not proven. No game was run.

## What it does now

- Times that are not 0 are set on the host file, attributes (read-only, hidden, system, archive) are kept with it (a named
  stream on Windows, an extended attribute on POSIX, which holds a set creation time too). Handle, path and directory
  queries return them, after a new start as well. Reading the record leaves the last access time alone.
- Files are not left with a host handle open for writing, so no close puts another time back. A later write by the title
  moves the last write time.
- A read-only device refuses a change with STATUS_ACCESS_DENIED. What is not applied is logged (32 lines at most).

## Unknown for the console

No document on this PC settles these; each keeps the safer behaviour, the first two with a log line.

- Negative times. NT documents -1 and -2 as switches of the handle's own updates: left unapplied.
- A change time that is not 0. FATX's directory entry, as publicly described (free60), has no such field: left unapplied.
- FATX keeps times to 2 seconds as publicly described; Any360 keeps 100 ns.
- Whether the kernel refuses writes to a read-only file: Any360 does not.
- Mode bits: NT's documentation is followed.

## Results

- [red.txt](red.txt): before the change, 81 failures in `sys_file_information_tests`, 8 in `sys_adapter_tests`.
- After ([green.txt](green.txt)): 0 failures in both, and in the object, asynchronous I/O, I/O and runtime tests.
  `sys_file_information_tests` also passes on Ubuntu 20.04, ext4 ([green-linux.txt](green-linux.txt)).
- [sys_kernel_bench_run1.txt](sys_kernel_bench_run1.txt), [LIMITS.md](LIMITS.md): no freeze burst. The reference stores times and attributes in memory
  only, so its setters (23 to 34 ns) do not do the work and lose it at the next start.
- The host cost of setting a time is timed with Any360's own host function, which is an open, a set and a close: it shows
  the adapter adds nothing, not that no cheaper host call exists.
- Not at a limit: a file whose attributes a title set costs 109 us a query (its record is read) and 140 us a change;
  position and mode cost 17 to 19 ns against a floor of 2.5, where the ceiling is 11x at most.
