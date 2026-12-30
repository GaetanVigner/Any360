# GTA IV on 0.1.1533: the cache partition is kept, its files are still copied again

Any360 0.1.1533 (8c63bcb7), GTA4Rewrite 26285a7, run on 2026-12-26, RTX, minimized, untimed. No JOB LIMIT line for gta4.

- `cache-two-starts.txt`: 200 s each on the same user data. After the second start `Cache1.header` has the hash and the
  time the first gave it, and the start's log has no raw open of Cache1 for a format: the partition is kept. Every archive
  was still copied again (new last-write times from 19:45:09 to 19:46:35).
- `verify-docks-0.1.1533.txt`: docks verify, 960 s, any360_xdk_unchecked on: 702 million calls, 0 different; qsort 82990EC0: 16636 compared, 0 different.
  Time base check: 1,024,481 reads compared, 0 went back. No line for QueryPerformanceCounter 829A46E0.

Why the archives are copied again. Read in the title: 827F0E50 opens a file and stamps its last-write time through
829A3DF8 (NtSetInformationFile, FileBasicInformation, 40 bytes); 827F0F00 reads a file's attributes and times. At the
second start the title finds each cached archive, opens and closes it, then copies it. Read in Any360:
`FileSystem::SetInformation` (layer/sys/src/files.cpp) accepts FileBasicInformation and applies nothing, so a copy keeps
the time of the copy, not its source's. Not traced: the comparison itself.
