# Win32 file calls and thread base priorities as the titles' own code has them; the RSA private side timed

Calls already marked native whose answers were the reference's, not the console's. XAPI's copies linked into the titles
are the evidence. The display and RSA calls of `2026-12-25-f95-display-rsa` land with this step.

## The Win32 file calls XAM exports

No known title imports them from XAM: nothing changes in a game today.

| Call | Was | The titles' code | Now |
|---|---|---|---|
| SetFilePointerEx | distance in r4 and r5, result low word first | Crackdown 82743E50: distance in r4 (64 bits), result pointer r5, method r6, `std` | the same; a position before the start is refused, a method over 2 moves from the current position |
| SetFilePointer | any position taken | Crackdown 827438F8 | before the start, or over 4 GB with no high word to return, refused and the position kept |
| GetFileAttributesExA | name in r4 | Crackdown 82AD6B70: name r3, result r5, times by `std` | the same, and the register the host binding routes by |
| GetDiskFreeSpaceExA | low word first | GTA IV 829E8BA0, Crackdown 82AD6868: `std` | 64-bit, big-endian |
| CompareFileTime, FindFirstFileA, FindNextFileA, XamContentGetAttributesInternal | FILETIMEs low word first | GTA IV 829A3DF8 and 82AD6B70 copy a FILETIME as the kernel's 64-bit time | 64-bit, big-endian |
| SetFileTime, SetFileAttributesA | success, nothing done | GTA IV 829A3DF8, 829A3F10 | applied as `NtSetInformationFile` class 4 |

CompareFileTime and the content call have no copy of their own in the code read: their order follows the FILETIME's.
XAPI sets the last error where these calls fail; Any360's do not.

## KeQueryBasePriorityThread, KeSetBasePriorityThread

- The value is the signed increment over the process's base priority. XAPI's SetThreadPriority passes 15 as 16 and -15 as
  -16 (GTA IV 829A0A48, Crackdown 82743040); GetThreadPriority gives 16 back as 15 and -16 as -15 (NFS Most Wanted
  8262F400, TDU 82694C88, Split/Second 980D6CE8 and 888FAE50). Any360 answered the priority itself: 8 for a new thread,
  0 after a negative one.
- Now 0 for a new thread, a set returns the previous increment, 16 and over or -16 and under are kept as 16 and -16.
  KTHREAD + 0x70 holds 8 plus the increment, in 1 to 15. KeSetPriorityThread sets that byte alone.
- Not shown by title code, taken from the public description of the NT kernel: the clamp to 1 to 15 (an increment of 10
  reads back as 7) and the process's base of 8. The titles also pass 15 and 17 to the kernel directly (GTA IV 82169578,
  829DE110; Crackdown 82A51368, 826CE5A0), so the console may tell 15, 16 and 17 apart. Unknown: whether a title thread can reach the
  real-time range, and where the KTHREAD keeps the base priority and the saturation (0xB8 to 0xBA are unnamed); Any360
  keeps them in its own thread record.
- Effect in a game: only the values. No host thread's priority, and nothing else in any360::sys, reads them. The seven
  titles that import the query (codbo, farcry3, forza2, nfsmw, simpsons, splitsecond, tdu) get other numbers from
  GetThreadPriority; a title that saves and restores a priority now restores the right one.

## The ducker calls

XAudioGetDuckerLevel, Threshold, AttackTime, ReleaseTime and HoldTime (Far Cry 3) stay unwritten: the console's default
values are in no document here. The XDK's xaudio header would settle them.

## sys_abi_bench ended with a heap corruption

Since cd189ff2 the bench ended with 0xC0000374 and, its output redirected, printed nothing. `g_sockets`, a global, was
destroyed after `Net()`, the object its destructor resets. Found by ending `main` early at 93 points: the exit is clean up
to the line that makes the sockets, not after. The sockets now go before `main` returns. The bench alone was concerned.

## Measured, 2026-12-30 (lane A, cores 8 to 11)

The first run showed three defects, fixed before the run archived here:

- RSA's private operation and key generation worked on heap vectors of 32-bit limbs: 930 us and 3103 allocations a
  1024-bit operation, 60 ms a key. Now 64-bit limbs on the stack, the reduction of the input by Montgomery's, four-bit
  windows: 89 us and 6.8 ms, 0 allocations. Against CNG: 0.88x and 0.97x at 1024 bits, 0.42x and 0.58x at 2048 bits,
  where CNG's assembly squaring is ahead: open. A modulus above 4096 bits is now refused (0). CNG itself was not used
  for the operation: its private key blob takes no D mod (P - 1) nor Q^-1 mod P, so a key whose parts disagree would
  not give what the console computes from them.
- `LogLineOnce` built a string at every call of a stub (96 bytes, 36 ns): it takes a view now.
- GetFileAttributesExA asked the host three times about one file (17.5 us): it uses the walk's own answer (5.4 us).

Still open: the two base priority calls (9.1 and 10.1 ns, a lock and a walk of the thread list; no original to
measure against); GetFileAttributesExA and NtQueryFullAttributesFile allocate 646 bytes in 7 allocations a call (the path);
SetFilePointerEx at 12 ns for a 2.7 ns floor (the handle lookup); XamUserCreatePlayerEnumerator (a stub) at 23 ns for
its once-a-run log. The reference stubs RSA, so 100x against it has no meaning there.
RSA at 2048 bits, left open: a dedicated Montgomery squaring is the next thing to try.
