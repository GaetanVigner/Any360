# The hard drive's Partition0 keeps its first 4 KB

**Correction (2026-12-26, after 0.1.1533).** The change does nothing for SmackDown vs. Raw 2009, and the lost block was
not why it rewrites its cache. Read in its code: it starts its file cache with flags 0xC0000020, for which 8259A658 calls
825A2AC8 with r4 = 1, a clean format asked for by the title at every start whatever the block holds. The null device did
lose the block, which the tests show; the title it can matter to is Grand Theft Auto IV: 827DB988 passes flags 0 or 15
from a field of its own, and with 0 it formats only when the block is missing, unsigned or another title's (829A3560).
Its two starts on 0.1.1533 are still to be made: the effect is confirmed in no game yet.

As written for 0.1.1533:


- Seen: SmackDown vs. Raw 2009 on 0.1.1503 formats its cache partition again at each start (two starts in a row:
  Cache1.header rewritten 4 s into the second, every cache file made again, 170 MB for m.pac alone).
- Cause, read in the title's code (sub_825A2AC8, sub_825A1D10): XAPI's cache code keeps a signed 1024-byte block at
  offset 2048 of `\Device\Harddisk0\Partition0` (magic 0x4A6F7368, the signature at +4, the two titles whose data the
  cache partitions hold at +0x27C). The host mounted that device as a null device, so the block was lost and the check
  failed at the next start.
- Change: `FileSystem::MountKept`, a raw device whose first 4096 bytes are kept in a host file, one per title
  (`<user data>/<title id>/cache/Partition0.sectors`), since the cache partitions are per title here too. A write past
  them is accepted, not kept, and logged.
- Reads and writes now answer the length asked for instead of 0 bytes moved.
- Test: `sys_object_tests`, 17 checks failed with the null device, 0 with the change.
- Titles that import the check: Burnout Paradise, Black Ops, Crackdown, Far Cry 3, Forza 2, Grand Theft Auto IV,
  Mirror's Edge, SmackDown vs. Raw 2009. The rewriting was seen in the last one, for the reason given in the correction.
- To confirm in game: two starts of Grand Theft Auto IV, the second keeping Cache1.header and the cache files.
