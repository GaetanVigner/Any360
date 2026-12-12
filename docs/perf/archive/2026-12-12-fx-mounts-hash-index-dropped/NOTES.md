# Dropped: a hash index for the mount table

This branch is kept for later and not merged.

## What it does

The mount entries are indexed by a key made of the device path's length and its last eight bytes, in an open-addressing table that is rebuilt on every mount and unmount. A lookup:
- lowers the path with SSE2;
- walks back from its end;
- probes the table only where a device could end: the end of the path or a separator.

## Why it was dropped

Before = origin/main ad8d937a, which scans the 17 device prefixes, folding case in place. After = this branch. Lane A, cores 8-11. The step12 runs (3 per side) are in `*_step12_bench_*.txt` and the sys_abi_bench runs (5 per side) in `*_abi_bench_*.txt`. The `hashes.txt` heads are tree hashes of each build's sources. The base tree also carried the bench file with the `part:` and `bound:` rows.

All values are medians, in ns:

| Row | Scan (main) | Hash index |
|---|---:|---:|
| Files Knows (link + 17 mounts) | 53.4 | 59.7 |
| Knows, device path, 17 mounts | 34.6 | 39.9 |
| Knows, unknown link (no mount lookup) | 21.1 | 21.4 |
| XamProfileOpen + XamProfileClose | 140.5 | 158.2 |

- **The lookup is slower.** The prefix scan was not the bulk of the cost. Lowering the whole path and hashing at each separator costs more than comparing 17 short prefixes that mostly differ early, and a deeper path costs the index more.
- **Mount and unmount are slower.** Rebuilding the index on each one moves XamProfileOpen+Close from parity with the reference (136 ns) to 0.8x.
- **Where the time is:** the unknown-link row shows that about 20 ns of each lookup is fixed cost at the head of the link step. The locks are about 8 ns. The work went to that fixed cost instead (2026-12-11-fx-mounts and after).
