# GTA IV on 0.1.1502: self-test, docks verify and two starts in a row

Any360 0.1.1502 (e3448e23), GTA4Rewrite 810a7cd (on its main since 26285a7), 2026-12-26, RTX, minimized, untimed. No run
reached the machine's memory cap (no JOB LIMIT line).

- `selftest-0.1.1502.txt`: D3D and C runtime self-test, 105 cases, 0 different, none stopped at a GPU wait.
  D3D_LinkShaders 829DA8D0 (`ShaderLinkWith<4, 8, 20, 9>`): 3,000 calls, 0 declined, 0 different, 3.18x.
- `verify-docks-0.1.1502.txt`: the last report of the docks verify (960 s, any360_xdk_unchecked on): 562 million calls,
  0 different. qsort 82990EC0: 15,409 compared, 0 different. The report has no count for QueryPerformanceCounter
  829A46E0: not verified in this title by this run.
- The resource locks 829D8F78 and 829D9480 are proven by Any360's own-code test (0.1.1476), not by these runs: neither the
  self-test nor the verify compares them. The game ran with them bound.

## The cache partition is formatted at every start

`cache-two-starts.txt`: 200 s each on the same user data folder. The second start wrote `Cache1.header` again and copied
every archive again, as the first did.

Read in the title: 829A29A8 signs the header (XeCryptSha of 88 bytes, XeKeysConsolePrivateKeySign), then reads and
writes 1,024 bytes at offset 2,048 of `\Device\Harddisk0\Partition0`. 829A2928 checks the signature. Read in Any360:
Partition0 is a null device (`FileSystem::MountNull`, layer/host/rexglue/src/system.cpp), whose writes move nothing. The
signed header is therefore lost; the signature pair of 0.1.1492 is never given anything to accept. Inferred, not traced
call by call: that this alone makes the title format again.
