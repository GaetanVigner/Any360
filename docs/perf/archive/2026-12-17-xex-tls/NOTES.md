# Thread-local storage from the XEX TLS header (2026-12-17)

## The bug

any360::sys gave every thread one zeroed 4 KB block and pointed both the PCR's TLS pointer (PCR+0, where a title's
`__declspec(thread)` variables live) and the KTHREAD's TLS address (KeTlsGetValue/KeTlsSetValue's slots) at it, and
ignored the XEX TLS header. Forza Motorsport 2's header asks for 64 slots after 0x180C bytes of static data, initialised
from 0x82A79200. Its thread variables were never initialised, ran past the 4 KB block, and shared their bytes with the
dynamic slots.

A second defect made the crash: KeTlsAlloc takes its slot from the bitmap of the current thread's KPROCESS
(KTHREAD+0x84), as the console's kernel does. The title's main thread is made by the reference runtime and names the
runtime's title KPROCESS; every other thread is any360::sys's and named a KPROCESS any360::sys allocated, because the
host never gave the scheduler the runtime's (`Scheduler::SetProcess` existed, unused). Two bitmaps handed out the
same slots: the CRT's
allocator (on the main thread at startup) and SQLite (on the game's thread) both got slot 1. SQLite then took the
allocator's per-thread block for its own per-thread data and read a value of the allocator's as its shared-cache list
(`pBtree` = 2 or 0x16): the game's thread faulted reading guest 0x00000002 when it opened `PlayerDatabase`. Found with
a hardware write watch on SQLite's block (the allocator's code wrote it) and a trace of the TLS calls (slot 1 read
by both, with one value).

## The fix

`Scheduler::SetTls(slots, image, image_size, data_size)`, set by the host from the XEX TLS header next to the default
stack size. A thread's TLS block holds the static data (the image copied, the rest zero) and then the slots: PCR+0
points at the static data, the KTHREAD's TLS address at the slots, as the console's kernel lays them out.
KeTlsAlloc hands out only the slots there are; KeTlsGetValue and KeTlsSetValue check the same bound (KeTlsGetValue
read past the slots; both now bound by the whole block, static data and slots, as the console's kernel and the
reference do). The host gives the scheduler the runtime's title KPROCESS (`SetProcess(GetTitleProcess())`), so every
thread of the title names one KPROCESS and one bitmap. KeTlsAlloc and KeTlsFree take or give back a slot with an
atomic operation on the bitmap word (two threads allocating at once could take one slot). A XEX with no TLS header keeps 1024 slots and no static data.

## Test

`sys_object_tests` TlsTests (ctest-fix.txt): two contexts with Forza Motorsport 2's header, the image at PCR+0, the
slots right after it, every slot written without touching the image of either thread, KeTlsAlloc stopping at 64;
then no header; then the host's KPROCESS: a scheduler thread names it, and allocations from it and from a thread the
runtime made never share a slot. The old layout fails 4 checks. `sys_runtime_tests` compares KeTlsAlloc, KeTlsFree,
KeTlsGetValue and KeTlsSetValue with the reference: 64 trials equal each. The host's missing SetProcess has no unit
test of its own (it needs the runtime's kernel): Forza Motorsport 2 opening `PlayerDatabase` is its check.

No benchmark: no system call changes cost (one more memcpy of the image when a thread is created, as the console
does; KeTlsGetValue's bound is a load of the scheduler's slot count).
