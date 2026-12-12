# 2026-12-12: D3DVertexBuffer_Unlock native, at its limit

## What it is

D3DVertexBuffer_Unlock (The Simpsons Game sub_824419A0, Test Drive Unlimited sub_82679470, SmackDown vs. Raw 2009
sub_82252818) is a tail call into the resource unlock with r5 = 0: no mip tail. The resource unlock is Simpsons
sub_82441470, TDU sub_82678F30, SvR sub_82252378 and Crackdown sub_826ACB80; the four are the same apart from
registers. SvR rounds the write-back's base down to 128 bytes.

The unlock does the following:

- It lowers the lock count by one, atomically: bits 8-11 of the first word, 256 a lock.
- On the last unlock (the field was 1), it resets the head's locked lines at +20 to 0xFFFF0000. With a tail, it then
  does the same for the tail's lines at +24.
- It writes their range back with dcbf and sync. Recompiled code emits nothing for dcbf, so the write-back is a
  no-op, as D3dFlushCpuRange already is.

Model: `any360::xdk::D3dResourceUnlock` / `D3dVertexBufferUnlock` (layer/xdk/include/any360/xdk/d3d.h). It shares
the CAS loop with AddRef and Release (`detail::AddToWord`) and reads no device field. Lock stays "todo": it needs
ResourceLock on the per-title D3dLayout, which waits on D7.

## Tests

xdk_d3d_tests `VertexBufferUnlocks` checks the model against the code read line by line (d3d_reference.h,
namespace unlock):

- 20000 random buffers, lock field 0-15 (mostly 1-2), lines none or a range, bit 21 on and off, with and without a
  tail. The memory is the same and the write-back is reached exactly where the lines reset, with their length.
- Declined inputs leave memory untouched.
- 8 threads locking and unlocking one buffer: the count comes back exactly.

The run had 1376844 checks, 0 failing. The suite (both GPUs) exited 0; see suite-excerpt.txt.

## The 100x-or-limit rule

Host, Ryzen 7 7800X3D, clang -O3, 10^6 calls, 0 bytes and 0 allocations a call:

| measure | ns a call |
|---|---:|
| lock (plain +256, lines set) + native unlock, not the last lock | 3.90 |
| the same, the last unlock (lines reset) | 3.92 |
| floor: the same plain lock + one CAS on the word, nothing else | 3.87 |

The unlock's semantics need one atomic read-modify-write of the count, because other threads lock and unlock the
same resource. The native costs that CAS and nothing measurable beyond it (3.90 against 3.87 ns): it sits at its
floor.

The title's own code costs more. Around the same CAS it takes ReXGlue's global lock (`REX_ENTER_GLOBAL_LOCK` /
`REX_LEAVE_GLOBAL_LOCK`, from mtmsrd) and 4 seq_cst fences (mfmsr/mtmsrd), and it calls the flush function on the
last unlock. Its time is bounded by those locked operations, tens of ns: under 100 call floors (100.6 ns, see
2026-12-10-xdk-limits-fields). So 100x cannot be reached, whatever the code: the most is about the title's ns divided
by 3.87.

In game (TDU, Any360 636a3a5c, D3DVertexBuffer_Unlock bound at 0x82679470; the bind lines were removed from the
TDU checkout afterwards, nothing pushed there):
- Self-test "VertexBuffer Unlock": 3000 calls, 0 declined, 0 different; median 41.3 ns for the title's code against
  5.0 ns native (8.21x); 0 B allocated per call on both sides (tdu-d3d_selftest.txt).
- Short run, 240 s parked, `--any360_xdk_bench=true`: 0 errors. That bench doesn't time D3dState bindings (its
  lines cover memcpy, str*, D3D dirty words, set shader constants and XAudio only), so the self-test is the only
  timing in game.
- 8.21x is within the bound above (title ns / 3.87 = 10.7x at most for 41.3 ns): about 77% of it; native 5.0 ns in
  game against 4.4 ns on the host.
