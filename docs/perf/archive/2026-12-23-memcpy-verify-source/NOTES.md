# memcpy in Call of Duty: Black Ops: the differences of the in-game verify (in progress, not built yet)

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
- Status: only syntax-checked so far. It has not been built or run.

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
