# The C runtime binder learns memcpy, memset, memmove, the forward copy, _stricmp, strncmp, strstr (2026-12-18)

`tools/xdk_crt.py` now finds, by their instructions, the C runtime's copy, fill and compare functions that Any360
already has natives for (`any360/host/xdk_natives.h`: CrtMemcpy, CrtCopyForward, CrtMemset, CrtMemmove, CrtStricmp,
CrtStrncmp, CrtStrstr) and writes their bindings beside the ctype, strtol and `_wcsicmp` ones. Until now these were
bound by address in each title's repository; a title that calls `any360_bind_xdk_crt` gets them with no address list.

Signatures (`tools/xdk_crt_signatures.json`): the builds already checked against those natives, read from the titles
whose databases name them (Crackdown, The Simpsons Game, Test Drive Unlimited): 3 memcpy, 3 forward copies, 3 memset,
3 memmove, 2 `_stricmp`, 1 strncmp, 3 strstr. The same digests are found in Mirror's Edge, Black Ops, SVR 2009 and
Split/Second. `_stricmp` has no instruction the finder's prefilter looked for: `ori r6,r6,32` (its lowering) is now one
of its keys.

Found in the ports in progress (generated code of each, 2026-12-18):

| Title | Found |
|---|---|
| Far Cry 3 | `_stricmp`, forward copy, memmove, memset, strncmp (+ ctype 8) |
| Forza Motorsport 2 | memcpy (Crackdown's build), memmove, strncmp, strstr (+ strtol, `_strtoi64`, `_wcsicmp`, ctype 4) |
| Fable II | `_stricmp`, forward copy, memmove, memset, strncmp, strstr (+ ctype 3) |

## The memcpy build no signature holds yet (290 instructions, Black Ops, Fable II, Far Cry 3)

The most called CRT function of Far Cry 3 and Fable II (1980 and 1310 call sites) is a memcpy build none of the
validated titles has. Its contract is the one CrtMemcpy keeps (it saves r3 at -8(r1) and returns the destination).
`memcpy_18a0_harness.cpp` compiles the title's recompiled function (from the port's generated code, not kept here)
beside CrtMemcpy: 181,436 random calls (sizes 0-8191, overlapping and not, the register's upper half set or not):
0 differences in memory, r3 and the 8 bytes below the stack pointer (`memcpy_18a0_run.txt`). A second run adds 300 copies of
8 KiB to 256 KiB (the build has no dcbz, a 128-byte block loop past 128 bytes): 181,700 calls, 0 differences
(`memcpy_18a0_run2.txt`). Its signature was added
once a title's in-game check ran it (Any360 0.1.914): Fable II with `--any360_xdk_verify=true`, 0 different over 44M
verified calls, 40.1M of them this memcpy (the port's run on 0.1.911).

Time a call (fastest of 7, cores 8-11, MSVC clang -O2 -march=x86-64-v3), host memory 0 bytes and 0 allocations a call:

| Size | Source | Original ns | Native ns | Speed | Host memcpy ns | Original / host memcpy |
|---:|---|---:|---:|---:|---:|---:|
| 16 | aligned | 6.77 | 2.63 | 2.6x | 1.05 | 6.5x |
| 16 | +3 | 20.07 | 2.64 | 7.6x | 1.02 | 19.6x |
| 64 | aligned | 11.88 | 3.29 | 3.6x | 2.05 | 5.8x |
| 64 | +3 | 72.41 | 3.02 | 24.0x | 2.22 | 32.6x |
| 256 | aligned | 30.23 | 4.93 | 6.1x | 2.67 | 11.3x |
| 256 | +3 | 413.54 | 5.40 | 76.6x | 2.52 | 164.2x |
| 1024 | aligned | 75.13 | 8.26 | 9.1x | 6.83 | 11.0x |
| 1024 | +3 | 1448.06 | 9.44 | 153.4x | 6.94 | 208.7x |
| 4096 | aligned | 281.10 | 27.00 | 10.4x | 26.20 | 10.7x |
| 4096 | +3 | 5734.85 | 29.25 | 196.1x | 25.55 | 224.5x |
| 65536 | aligned | 4436.95 | 865.60 | 5.1x | 835.20 | 5.3x |
| 65536 | +3 | 92685.15 | 903.95 | 102.5x | 952.20 | 97.3x |

The 100x rule: a misaligned source from 1 KiB up passes it (102-196x). Elsewhere it cannot be met. This build's own
aligned path runs within 5.3-11.3x of the host's memcpy, the fastest copy the host has (the last column). No native
that copies the bytes can be 100x faster than an original that is itself under 12x from that copy. From 1 KiB the
native is at 73-105% of that bound (within 1.5x). Below 1 KiB the host memcpy column is not the native's bound: it is
inlined into the timing loop with no call, no range test and no store of r3, which the contract needs. The native's
bound with those included (call floor plus bandwidth floor) is in `2026-12-18-crt-batch1/xdk_crt_limit_bench_run*.txt`:
the same CrtMemcpy at 85-95% of it from 1 to 64 bytes.

## In-game checks (the ports' runs with --any360_xdk_verify=true --any360_xdk_unchecked=true)

- Fable II (Any360 0.1.911): "44000000 calls verified against the functions' own code (memcpy 40113988, forward copy
  1155074, memset 2139102, memmove 176050, strncmp 46014, _stricmp 332236, strstr 37483, character class 57),
  0 different". 3499 forward copies were left to their own code (declined); bytes next to a destination changed by
  other threads during a call, not a difference.
- Forza Motorsport 2 (menus, then an Exhibition race): 46,000,000 calls, 0 different (memcpy 34.9M, character class
  6.8M, strstr 3.8M, strtol 142k, memmove 116k, _wcsicmp 90k, strncmp 46k).

- Far Cry 3 (Any360 0.1.917, the binder's 14 bindings with this memcpy build found by its signature, New Game then
  about 3.5 minutes of open world): "33000000 calls verified against the functions' own code (memcpy 16831479, forward
  copy 55513, memset 9247738, memmove 1255083, strncmp 25559, _stricmp 2672265, character class 2912364),
  0 different". 39678 forward copies were left to their own code (declined).

From Any360 0.1.917, `_wcsicmp`, the character classes and strtol (its core and entries) run as host routines by
default. `_strtoi64`, floor, ceil, unsigned 64-bit to double, memcpy_s and memmove_s still need
--any360_xdk_unchecked=true: no title's run has counted them yet.
