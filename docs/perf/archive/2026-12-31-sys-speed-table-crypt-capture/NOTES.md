# XeCryptAesKey on the AES instructions, RtlCaptureContext 16 bytes at a time (2026-12-31)

Both were slower than the reference through the PowerPC ABI (2026-12-31 table of the system calls the titles use).

## Raw outputs

- `sys_abi_bench_run1.txt` to `run3.txt`: `sys_abi_bench 9 RtlCaptureContext`, after.
- `sys_abi_bench_run1_crypt_sched.txt` to `run3_crypt_sched.txt`: `sys_crypt_sched_bench 9`, after. Its header says the
  reference stubs these calls; it computes XeCryptAesKey.
- `before_abi_run1.txt` to `run3.txt`, `before_crypt_sched_run1.txt` to `run3.txt`: the same two commands on the code
  before the change (not indexed).

Both benches ran under the machine lock (lot G), built at -O2 without debug information.

## XeCryptAesKey

- With the processor's AES instructions (CPUID leaf 1, ECX bit 25, the detection the AES schedule calls already use,
  `AesAccelerated`): `aeskeygenassist` for the ten round keys, `aesimc` for the decryption ones. The portable code is
  kept unchanged for a processor without them.
- Writes 0x160 bytes: the 11 encryption round keys (+0x000), then round 10's key, InvMixColumns of rounds 9 to 1 and
  round 0's key (+0x0B0).
- Checks: `sys_crypt_sched_tests` (FIPS 197 appendix A.1 schedule and appendix C.1 ciphers on both paths; all of guest
  memory equal between the two paths for 4000 random keys, unaligned addresses, a key inside the state);
  `sys_io_tests` (equal to the reference's export).
- The portable path, without the instructions, stays slower than the reference (the line "without the AES
  instructions" in the crypt_sched outputs).

## RtlCaptureContext

The reference's export is a stub: it logs a warning and writes nothing (`xboxkrnl_rtl.cpp`, ReXGlue). The bench fills
the record and 16 bytes around it with two patterns and prints the bytes each side changes.

| CONTEXT offset | Field | Any360 writes | Reference writes |
|---|---|---|---|
| +0x000 | ContextFlags (4) | no (value not known) | no |
| +0x004 | MSR (4) | no (value not known) | no |
| +0x008 | IAR (4) | LR, the caller's return address (inferred) | no |
| +0x00C | LR (4) | LR | no |
| +0x010 | CTR (8) | CTR | no |
| +0x018 | r0 to r31 (32 x 8) | the registers | no |
| +0x118 | CR (4) | cr0 to cr7 | no |
| +0x11C | XER (4) | SO, OV, CA | no |
| +0x120 | FPSCR (8) | the rounding mode read from the host | no |
| +0x128 | f0 to f31 (32 x 8) | the registers | no |
| +0x228 | vector status and padding (0x18) | no (value not known) | no |
| +0x240 | v0 to v127 (128 x 16) | the registers | no |

2592 bytes against 0. What the console writes into the fields left alone is not known here: no kernel code or public
document of the console's call was read. What is known about its callers is in
[2026-12-25-syscall-answers](../2026-12-25-syscall-answers/NOTES.md).

No write was added or removed. The general registers r4 to r31, the floating-point and the vector registers are now
moved 16 bytes at a time with a byte shuffle; `any360_sys_ppc` builds with SSE4.1 on x86-64, as the titles'
recompiled code does (simde gives the shuffle elsewhere).

The reference's time is that of its log call, so it is no bound for a call that writes the record. The "host:" lines
give the cost of the 2592 bytes alone: a plain copy (no byte order change, a floor the call cannot reach) and a copy
that swaps each 8 bytes with the same shuffle. The call measures close to the second and to the reference's time.

Checks: `sys_adapter_tests` (`CapturedContext`, and `CapturedContextRandom`: every byte of the record and around it for
64 sets of random registers, at aligned and unaligned addresses).
