# 2026-12-09: sys-todo (four any360::sys system calls)

**Change:**

- `RmcDeviceRequest` (xam, a media remote receiver request) becomes native. There is no receiver. Without a request
  it returns STATUS_INVALID_PARAMETER. With one, the state at +4 is set to not connected; a status request (type 0)
  succeeds and every other type answers STATUS_DEVICE_NOT_CONNECTED. Split/Second (splitsecond1.dll) sends its
  0x50000000 device class here (four call sites): request 0 is the status, request 9 reads a byte at +10, a negative
  return goes through RtlNtStatusToDosError and a state at or below 0 takes its not-connected path.
- `CurlOpenTitleBackingFile` (xam) becomes native: there is no title backing file. It returns
  STATUS_OBJECT_NAME_NOT_FOUND and writes nothing. It was SvR2009's last non-native import, and is never called in the
  logged runs. Its one call site (sub_826050E8, under sub_825FB0B0) passes a handle out (obj+16) and a 64-bit size out
  (obj+8), and propagates a nonzero return as its error.
- `RtlCompareMemoryUlong` returns bytes, as the kernel does: the bytes of the leading ULONGs equal to the pattern, up
  to the first that differs, over Length/4 words. The reference runtime counted words, so its result was a quarter of
  the kernel's. It now compares 32 bytes at a time before the word loop that finds the mismatch.
- `NtCancelTimer` writes the timer's current state as a BOOLEAN (one byte) when CurrentState is given, and returns
  STATUS_OBJECT_TYPE_MISMATCH for a handle that is not a timer (STATUS_INVALID_HANDLE for none). It used to write
  nothing, and to cancel any object. Every title seen (CoD, Crackdown, Mirror's Edge, The Simpsons, SvR2009) passes
  r4 = 0, so the width of the out-parameter is not visible from them: it follows the kernel.

**Build measured:** Any360 0.1.624 (07edc0b, sys-todo rebased on abfe41c). Cores 8-13 (mask 3F00), under the machine lock. Whole suite green on that build.

**Tests:** `sys_object_tests` (cancel of a signalled and an armed timer: the state byte, the three bytes after it
untouched; a non-timer handle; handle 0), `sys_adapter_tests` (Rmc status, request 9, null request; Curl returns and
memory untouched), `sys_io_tests` (RtlCompareMemoryUlong against a kernel model in the test file, a new `MODEL` case:
random alignment, lengths with a tail that is no multiple of four, a leading run of 0..65 pattern words and an
optional word one bit off after it). 131 system calls, 0 failing.

## sys_abi_bench (ns a call, fastest of 5, 3 runs: `sys_abi_bench_run*.txt`; the word-loop row and the first runs in `results.txt`)

| call | original | Any360 | B/call | allocs | speed |
|---|---:|---:|---:|---:|---:|
| RmcDeviceRequest (status) | 68.6-72.0 | 2.2-2.3 | 0 | 0 | 31-32x |
| CurlOpenTitleBackingFile | 68.9-71.0 | 1.8-2.0 | 0 | 0 | 34-38x |
| RtlCompareMemoryUlong (256 bytes equal), word loop | 6.1-7.2 | 16.5-16.8 | 0 | 0 | 0.4x |
| RtlCompareMemoryUlong (256 bytes equal), 32-byte blocks | 6.0-6.7 | 6.4-6.6 | 0 | 0 | 0.9-1.0x |
| NtCancelTimer (idle timer; original: no handle) | 5.3-5.4 | 20.8-22.0 | 0 | 0 | 0.2-0.3x |

The original's Rmc and Curl are the reference runtime's stubs: they log and return. The original's NtCancelTimer is
not on a timer: the reference's NtCreateTimer returns 0 outside its runtime without writing a handle (calling it in the bench made the process crash at random, 5 runs of 8, so the row passes handle 0), and its
NtCancelTimer on handle 0 returns STATUS_INVALID_HANDLE (0xC0000008) at once. The Any360 time is a real cancel: the
handle lookup, the type check and the dispatcher lock around the armed-timer list. No host call does the same work for
these four; the RtlCompareMemoryUlong row is on par with the original after the block compare.
