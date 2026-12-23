# memcpy in Call of Duty: Black Ops and SvR 2009: the differences of the in-game verify

Black Ops binds CrtMemcpy at 825F8A40. Its in-game verify (`--any360_xdk_verify`, log
`codbo_001.log` of the build-ready-after run) counted 1,328 calls different out of 120.3 million. All 20 logged calls
are 14,864-byte copies from 0x83F00200 or 0x83EF19C0 into thread stacks (0x300D84E0, 0x300FD750). Another 8,776
calls differed at first and agreed when both sides were run again. The suspected cause: another thread rewrites the
source while the two sides run.

## What the existing tests cover

- `xdk_crt_limit_bench_check` runs Crackdown's memcpy (82ABDF90) through the ABI: 14 sizes from 1 byte to 1 MB, with
  the first 64 of 1,024 random alignments for each size.
- Black Ops' memcpy is a different build: 290 instructions against Crackdown's 264. It adds a 4-byte head when the
  source is 4 bytes from alignment, and a 12-byte tail with a word store when the destination is word-aligned.
- Fable II, GTA IV, Far Cry 3, Mirror's Edge, Burnout Paradise, SVR 2009 and one of Split/Second's three copies have
  the same instructions (compared with the address fields masked).
- No test ran this build through the ABI before this change.

SvR 2009's memcpy (8257B820, same instructions) differed 2 times in 14.7 M calls during a match on 0.1.1184. Both were
on thread t3144: r3 0xA3A3E0A0, 262,160 bytes, sources 0xADD8D120 and 0xADD8EB00, 50 s apart. The stack slot matched,
only the copied bytes differed, and nothing settled on a rerun. So "0 different in the other titles with this build"
holds for Fable II, Burnout Paradise, GTA IV and Far Cry 3 only, and even there with a limit: those titles may simply
never copy from a source another thread is writing.

## 1. The builds test (`xdk_memcpy_builds_tests_codbo`)

- The native against the title's recompiled 825F8A40, modelled by `tools/ppc_model.py` at build time.
- Compared on every call: r3, the doubleword at r1-8, every byte of the destination with 256 bytes on each side, the
  source with 256 bytes on each side, and 64 bytes on each side of r1.
- The calls:
  - the logged 14,864-byte copies, at the logged offsets within a 4 KB page;
  - every size from 0 to 512 at every pair of alignments mod 16;
  - every size from 0 to 512 at every destination alignment mod 128, against 7 source alignments;
  - 9 large sizes (513 to 65,539, 14,864 among them) at every destination alignment mod 128, against 9 source
    alignments (fixed, the same as the destination, and the destination +4 and +8);
  - 262,149 and 1 MB at a few alignments;
  - forward overlaps;
  - r3 with its upper word set.
- SvR 2009's build is a second target (`xdk_memcpy_builds_tests_svr2009`). The logged calls of both titles run in each
  target: the sizes 14,856 / 14,863 / 14,864 / 14,865 / 14,872 and 262,152 / 262,159 / 262,160 / 262,161 / 262,168, at
  both titles' destinations and sources (their addresses' low 24 bits, so the same offsets in a page and in 16 MB).
- Stack destinations: copies into the caller's frame just above r1 (r1 + 0, 8, 16, 80), and copies ending right below
  the doubleword at r1-8 (1 to 262,160 bytes).
- **Results, lot R, single-threaded: 601,587 calls in each target, 0 declined, 0 failing**
  (`xdk_memcpy_builds_tests_codbo.txt`, `xdk_memcpy_builds_tests_svr2009.txt`).
- What this excludes: a difference between the native and either build on these inputs when the memory does not change
  during the call. That covers both logged inputs at their page and 16 MB offsets, the large sizes, the heads and tails,
  and the stack slot.
- What it does not exclude: concurrent writes to the source, and anything that depends on timing.

## 2. Verify: a source rewritten meanwhile

- `RunSlow`'s verify takes a snapshot of the source before the first side runs. This applies to the copies of `size`
  bytes: memcpy, the forward copy, memmove and XMemCpy, when their source does not overlap what they write.
- After the last side (and after the retries), it compares the source with the snapshot.
- When the sides still differ and the source changed, the call is counted as "different with their source rewritten
  meanwhile". It gets its own total and per-function counts in the report line, and its own warning (the first 20).
  It is not added to "different".
- A difference with an unchanged source stays "different".
- `host_xdk_crt_tests` (SourceRewritten) checks:
  - a wrong side with a stable source counts as different;
  - a side that rewrites the source before it copies counts apart, not as different;
  - a right side counts as neither;
  - with a second thread rewriting the source during the calls, no call counts as different and some count apart.

Blind spots:

- **A source that changes and changes back** between the first side and the last looks unchanged. A real difference
  then counts as "different", and a race can count as "different" too: this check can turn a race into "different",
  never hide a real difference.
- **The string functions** (strncpy, wcsncpy, wcscpy, strncat, mbtowc) read up to a terminator, so their read range is
  not known before they run. They take no snapshot.
- **Overlapping copies** take no snapshot, because they rewrite their own source.

- The error line now prints the stack slot values only when they differ. When the bytes differ, it prints where they
  first differ, how many bytes differ, both sides' 8 bytes there, and the source's 8 bytes at that offset now. A torn
  copy matches one side or the source; a wrong one matches neither.
- `host_xdk_crt_tests` (lot R): 833,861 checks, 0 failing (`host_xdk_crt_tests.txt`), with the verify counter cases
  (SourceRewritten, a real second thread included) and the error line's text (DifferenceText).

## Mirrors of physical memory

- The runtime's map (`layer/sys/src/memory.cpp`) has three physical windows on one physical space:
  - 0xA0000000 (64 KB pages);
  - 0xC0000000 (16 MB pages);
  - 0xE0000000, offset by 0x1000.
- An address in one of them reaches the same bytes as the same physical offset in the others.
- SvR's destination 0xA3A3E0A0 is physical 0x03A3E0A0. Its sources 0xADD8D120 and 0xADD8EB00 are physical 0x0DD8D120
  and 0x0DD8EB00. They are in the same window, more than 160 MB apart, so the 262,160-byte ranges do not overlap there
  or through a mirror.
- Black Ops' sources are in the image (0x83EF19C0 and 0x83F00200), its destinations in the 4 KB virtual heap
  (0x300D84E0, 0x300FD750). Neither is physical, so they have no mirrors.
- Aliasing between source and destination is therefore excluded for the logged calls.

## The host copy racing a writer: can it tear an aligned 8-byte word?

What the native does for these sizes: `detail::Move` hands anything over 128 bytes to the host's `memmove`
(vcruntime140, read from its disassembly):

- If the CPU has ERMS (CPUID 7, EBX bit 9), vcruntime sets `__favor` bit 2. The 7800X3D has it. Then every copy of
  more than 8 KB and at most 1.5 MB is `rep movsb`, provided its ranges are at least 64 bytes apart. Both logged sizes
  (14,864 and 262,160) take this path.
  - `rep movsb`'s element is a byte. The architecture lets a fast string copy move its bytes in pieces of any size and
    order.
  - Nothing guarantees that an aligned 8-byte word of the source is read whole. Our copy may therefore tear inside such
    a word.
  - It is not proved that this CPU's microcode does so.
- Otherwise (AVX2, at most 8 KB or more than 1.5 MB), it uses 32-byte vectors:
  - It loads the **first and last 32 bytes before anything else** and stores them last. The loop in between runs on a
    32-byte-aligned destination, with non-temporal stores above 1.5 MB.
  - When the source's 8-byte grid and the tail's start do not line up, a word straddling the tail's start gets bytes
    from two different times. That happens when the size is not a multiple of 8, or when source and destination differ
    mod 8. The original reads every aligned source doubleword with one `ld` once it has aligned the source.
- `detail::Move` itself, at 128 bytes or less, uses overlapping loads (`s + n - 8`, `s + n - 32`...). These split
  words in the same cases.
- Apart from granularity, the order differs. The original reads ascending, so the source's last bytes are read last.
  The host's AVX path reads the first and last 32 bytes first. A title that checks a sequence word at both ends of a
  record (written first and last by the writer) would see consistent ends around a torn middle with our copy. With
  the original, the end word is read after the middle.

Answer to the question:

- **Yes, possible in principle.** With a writer racing the copy, our copy can show values the original cannot: a word
  torn inside an aligned doubleword, and a different order.
- It is not observed. The in-game difference counts cannot tell it apart from an ordinary race, which makes the two
  sides differ whatever the granularity.

The fix to measure:

- A copy that reads the source in whole aligned doublewords, in ascending order, with no re-stored overlaps and no
  `rep movsb`.
- For example: bytes up to the source's 8-byte alignment, then aligned 16- or 32-byte vector loads, or 8-byte scalar
  loads when the destination is not mutually aligned. Aligned 16-byte loads are atomic on CPUs with AVX, so an aligned
  doubleword inside one is read whole.
- Then the remaining tail with no overlap.
- Its cost against today's copy and against the original is to be measured. It would apply to every bound memcpy
  build, not only these two titles.

## 3. What Black Ops does with the two sources

- 0x83EF19C0 is the first of 8 consecutive 14,864-byte slots. `sub_826111F0` constructs them with `sub_825983F0`.
  0x83F00200 is 0x83EF19C0 + 4 x 14,864, which is slot 4. The two logged sources are slots 0 and 4 of that ring.
- The copy is in `sub_825DF470`, called from `sub_825BBFD0`. It copies slot `job[4]` into a 21,760-byte frame
  (`addi r3,r1,80`, `li r5,14864`), then works on the copy.
- Before copying, it checks the job's sequence number (`job[8]`) against a global counter at 0x83FD52B4. It returns 2
  when they are not equal, then increments the counter, which wraps after 7. That orders the consumers. Around the
  copy itself there is no lock and no sequence re-check, so nothing rules out a writer filling the same slot meanwhile.
- The slot writers are `sub_82595F68`, `sub_82595FB0`, `sub_825AF810`, `sub_825B1648` and `sub_8258B6C0`, which index
  the slots by `mulli 14864`. Whether they hold a lock that the consumer's caller also takes (`sub_8238F5E8` and
  `sub_8238F608` around the call) has not been read.
- What our memcpy guarantees differs from the original when the source is not stable:
  - The original copies ascending: bytes up to alignment, then 8-byte `ld`/`std` pieces.
  - The native hands 14,864 bytes to the host's `memmove`, which may copy in 32-byte or larger pieces, out of order.
  - So a torn read can tear differently on the two sides. A title that relied on the order of the pieces, or on
    8-byte atomicity, would see a different torn copy.
  - Nothing found so far shows Black Ops relies on either.

**Verdict on 3: not established.** The evidence fits a writer racing the copy:

- every logged difference is one of the ring's slots;
- 8,776 calls settled on a second run;
- the consumer's code has no lock or re-check around the copy.

Steps 1 and 2 decide it once they run: 0 different in the builds test, then the in-game verify with the source counter.
