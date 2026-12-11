# xam system calls through the PowerPC ABI (2026-12-10)

Bench: `layer/sys/tests/xam_abi_bench.cpp`, run as `xam_abi_bench 9 - 0x0F00` (fastest of 9 runs a row, physical
cores 4-5, machine lock lane A), three times: `xam_abi_bench_run1-3.txt`. Tables below use the median of the three.
`before_xam_abi_bench.txt`: the same bench before this step's two changes (3 runs a row, cores 8-13), one run.

## Method

- The reference runtime (ReXGlue) runs in tool mode: memory and kernel state, no GPU or audio. A guest thread runs
  every row, so the reference's implemented calls find their kernel state. Its stubs log to no sink, which makes the
  original a little faster than it is in a title (conservative for the speedups).
- Any360's side is `any360::sys::kExports`, called with the same registers and guest memory.
- Every row goes through one loop: registers set, the function called through a pointer. The `(ABI floor)` row calls
  an empty function through that loop: 1.45 ns, the least any system call costs here (fx-abi measured the same floor at 1.40 ns in sys_abi_bench's loop: [2026-12-10-fx-abi-glue](../2026-12-10-fx-abi-glue/LIMITS.md)).
- Bound rows, measured the same way: `(bound: clock read)` is steady_clock::now, 17.4 ns. `(bound: lock + unlock)`
  is an uncontended std::mutex, 7.2 ns. `(bound: zero 4 KB)` is a memset of one page, 27.9 ns.
- Rows are the xam calls the titles import, most static call sites first (db/system_calls.json). No measured
  per-call profile of titles exists, so the order is by call sites, not by calls a frame.
- The check column compares r3 and 256 output bytes of one call of each side, from the same inputs:
  - `=`: equal.
  - `-`: the sides hold different objects (handles each side made itself), so they are not compared.
  - `r3` or `out`: they differ (see below).
- Rows with `-` as the original have no reference in tool mode: the reference call stops the guest thread there.
  These are XamLoaderSetLaunchData, XamInput*, XamGetExecutionId, and XamContentCreateEnumerator, whose enumerator
  XamEnumerate and XamGetPrivateEnumStructureFromHandle need. They have Any360 timings and a bound, but no speedup.
- Left out: the calls that end or relaunch the title (XamLoaderTerminateTitle, XamLoaderLaunchTitle).

## Changes measured

| Function | Before (ns) | After (ns) | Change |
|---|---:|---:|---|
| XamContentGetDeviceData | 17,489.77 | 33.52 | the host volume's sizes are kept for one second instead of being queried every call |
| XGetVideoMode | 4.14 | 2.98 | X_VIDEO_MODE built in registers and written in one copy (one guest-address translation instead of one per field) |

Both after times are the median of the three after runs; the before times come from the single before run.

Tests: `sys_object_tests` gets a case for the device data (the content root's volume capacity; 100 later calls give the
same 80 bytes). `sys_adapter_tests` and `sys_object_tests` pass.

## Checks that differ

- **XMsgStartIORequest(Ex), XMsgInProcessCall, XMsgSystemProcessCall:** the reference returns 0x80070057 or
  0x80070490 for app 0xFB/0xFE message 0x58001; Any360 handles the message. This is likely a tool-mode gap (no
  registered XMsg apps in the reference here), not verified. The reference's ~100 ns is then an error path.
- **XamUserCreateStatsEnumerator:** the reference returns 0 for all-zero arguments; Any360 returns 0x65B
  (ERROR_FUNCTION_FAILED). Open: to settle against the reference's own rules.
- **XamUserGetXUID, XamUserCheckPrivilege, XamUserGetName, XamUserGetSigninInfo:** the output bytes are Any360's
  profile (its XUID, name and privileges), defined by Any360, not the reference's fixed profile.
- **XamContentGetDeviceData:** the reference writes fixed sizes; Any360 reports the content root's host volume.

## Open

- **Handle lookups:** XamSessionRefObjByHandle, XNotifyGetNext, XamEnumerate and XamGetPrivateEnumStructureFromHandle
  cost 13-16 ns, mostly the object table lock. fx-kernel is making that lookup lock-free (its objects and handles
  batch). They are re-measured after its push.
- **XamNotifyCreateListener + NtClose (82.6 ns, 1 allocation of 8 bytes):** create and close path, not looked into
  yet.
- **XamInputGetState (43.9 ns) and XamInputGetKeystrokeEx (37.4 ns):** clock read + pad lock + input queue; they sit at
  59% and 70% of the clock + lock bound.
- **The remaining used xam calls:** UI, the rest of content, and the 69 NetDll_* calls, whose bound is the bare host
  socket call. Then the unused xam calls and xbdm.
- **Rows a little slower than the reference:** XamGetSystemVersion, XGetGameRegion, XGetLanguage, XamUserGetSigninState,
  XamUserCheckPrivilege, XamUserAreUsersFriends, XamContentGetDeviceState and XMsgCancelIORequest run 0.4-1.4 ns slower
  than the reference. Their bound (the ABI floor) is under 100x the reference, so they are limits by the rule. Still,
  the out-of-line accessor each one calls is the lever.

## Build check (2026-12-11)
Recheck for a stale object reused across the two builds, done from the archived files. The rows the change touched moved far: XamContentGetDeviceData 17,489.8 -> 33.5 ns and XGetVideoMode 4.14 -> 2.98 ns (median of the 3 runs). The reference column, which is the same DLL in both builds, stayed within noise: XGetVideoMode 212.4 -> 210.5-216.5 ns. So the before and after binaries differed. Their hashes were not recorded at the time.
