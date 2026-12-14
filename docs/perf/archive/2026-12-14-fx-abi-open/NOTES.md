# System calls through the PowerPC ABI: the generic call path (2026-12-14)

## Method
- A/B against main (`ab-main/`): old = main 41d6beb6, new = this branch rebased on it. Two rounds a side of `sys_abi_bench 9` and
  `xam_abi_bench 9 - 0xF00`, each process started pinned to cores 0xF00 (`start /affinity F00`) under
  `Invoke-WithMachineLock -Lane A -Cores 0x0F00`; each file starts with the binary's SHA-256 (old 00249B4F / F7F0FC11, new
  EB4EAD0F / AD170F46) and ends with its exit code. Main moved to 32591b8b before the push without touching layer/sys sources.
- Timed runs: `sys_abi_bench_run1-3.txt`, `xam_abi_bench_run1-3.txt` on the new binaries, built fresh, same pinning and lock.
- LIMITS.md: `tools/abi_limits.py` for the sys_abi_bench rows, then `xam_limits.py` (this folder) for the xam_abi_bench rows:
  their medians against the latest earlier bound of each row; bounds on the ABI floor take this run's floor (1.39 ns).
- `ab-before-rebase/`: the same A/B against main 0.1.699, before the rebase. That branch also moved the trivial Xam bodies
  inline and gave XamState()/Net() a published pointer; a parallel branch landed the same on main first (2026-12-11-xam-open,
  2026-12-13-xam-batch4), and the rebase keeps main's bodies.

## Changes (over main)
- `Instance<T>` (instance.h): every any360::sys singleton (Xam, Files, Objects, Net, Audio, Threads, Memory, Ldi, Console,
  Graphics) reached through one load of a published pointer, inline in its header; main had it written by hand for Xam and Net
  and a function-local static (a thread-safe init guard, a TLS epoch compare) for the other eight. Construction stays lazy and
  once; sys_object_tests `Instances` races 8 threads on a type whose constructor sleeps 20 ms (built once, one address).
  any360_sys is a static library linked only into the executable, so a process has one instance of each, as before.
- NtCancelTimer on an idle timer: the Inserted byte (+3) is set and cleared under the dispatcher lock together with the armed
  list, so a 0 there answers "not armed" without the lock, as the kernel's KeCancelTimer reads Inserted.
- KeInitializeTimerEx on an armed timer takes it off the armed list (it zeroes Inserted; the list kept it, to fire at once
  with its due time reset to 0). sys_object_tests: cancel, re-arm, a periodic timer cancelled after it fired, the
  re-initialised armed timer.
- XexLoadExecutable / XexLoadImage: lowercases the file name only, not a copy of the whole path.
- XNetGetTitleXnAddr inline in net.h (the Ethernet address constant shared from there).

## Results against main (ns a call, fastest of 2 rounds; ab-main)

| Call | Original | Main | Branch |
|---|---:|---:|---:|
| NtCancelTimer (idle) | 6.1 | 13.2 | 5.0 |
| XamSessionCreateHandle + NtClose | 21.3 | 59.5 | 47.2 |
| XamSessionRefObjByHandle | 2.3 | 4.7 | 3.6 |
| XamNotifyCreateListener + NtClose | 561 | 89.5 | 79.6 |
| NetDll_WSACreateEvent + WSACloseEvent | 6,799 | 98.0 | 87.8 |
| ObCreateObject (unnamed / named) | 74 | 10.4 / 18.7 | 9.2 / 17.8 |
| NtCancelIoFile (not a file) | 70 | 12.6 | 10.9 |
| XexLoadExecutable / XexLoadImageFromMemory | 72-73 | 26.0-26.6 | 24.9-25.5 |
| NetDll_XNetGetTitleXnAddr | 3.5 | 3.1 | 2.8 |

0 bytes and 0 allocations a call on both sides. Over the 337 rows: 61 faster by more than 5%, 216 within 5%, 60 slower by more
than 5%. Most of the 60 are stub rows of 1.8-3.3 ns moving by 0.2 ns, as many others move by 0.2 ns the other way (the layout
of the rebuilt executable). Slower by more: ExReadModifyWriteXConfigSettingUlong 3.1 -> 4.0, ExSetXConfigSetting 3.3 -> 3.9,
NetDll_WSAStartupEx 7.3 -> 8.6, XNotifyBroadcast (no listener) 3.3 -> 3.9, XamGetLanguageLocaleFallbackString 3.5 -> 4.3,
XamProfileFindAccount 12.0 -> 13.9, all with stub originals (69-75 ns) and their own code unchanged. Not explained in this
step; left with the rows' owners (fx-xam, fx-kernel).

Index against main: open 372 -> 374. NetDll_WSAResetEvent and NetDll_shutdown reach their limit; NetDll_ioctlsocket (391 vs
387 ns, the host's ioctlsocket on both sides) and XMsgCancelIORequest, XMsgStartIORequest, XMsgSystemProcessCall go from
`limit < 100x` to `open`. The XMsg rows' fastest timed run here is 2.2 ns; in the A/B on the same binary they are 1.8-2.1 ns
(main 2.2-2.4): from one process to the next these sub-3 ns rows move by about 0.4 ns, more than the 1.5x cutoff leaves
above a 1.39 ns floor.

## Left open
The xam rows now belong to fx-xam and the xboxkrnl rows (NtCancelTimer, RtlCompareMemoryUlong, Xex*) to fx-kernel; this
folder's LIMITS.md lists them with their bounds. The generic path's own cost: a call through the ABI is 1.39-1.45 ns here.

## Tests
sys_object_tests: 0 failing checks (new: `Instances`, the timer cases above). sys_io_tests: 131 system calls, 0 failing.
Full suite: see the commit.
