# fx-mounts: the link and mount-table lookup

Base: origin/main da7c6cf5 (worktree `any360-fx-mounts-base`, `out/fx-mounts`) against this branch at 1e055e55. Both builds were made with `Invoke-Build`, and `Assert-FreshBuild` passed on both just before the runs. Their `sys_step12_bench` exes differ (`hashes.txt`: SHA-256, with each build's status line). Lane A, cores 8-11 (0x0F00), five runs of each side alternated, `sys_step12_bench 5 Files`. Medians are in `summary.txt`.

## Change

- `Canonical` builds its result in a stack buffer: the link name is lowered into a buffer and looked up through the map's transparent comparator, and target + "\" + rest is copied in. It spills to a string only past 512 bytes.
- `MountOf` / `Knows` compare each device prefix against the path, folding case byte by byte in place, instead of lowering a copy of the whole path.
- `Knows` takes no reference on the entry it finds.
- Files Knows (link + 17 mounts): 200 -> 53.2 ns, 64 bytes and 2 allocations -> none (3.8x).
- NtCreateFile + NtClose: 14 -> 12 allocations, 1422 -> 1358 bytes (the same two copies on its path).

## Correctness

sys_object_tests `MountLookups` checks 40000 random paths against a plain model of the old lookup. Of those, 20181 fall on a mount, and 7880 are resolved to the model's host path. The paths mix:

- random case;
- "\??\" prefixes;
- both separators and doubled separators;
- a device mounted inside another;
- names that only begin like a device ("\Device\Cdrom01");
- unknown links;
- paths of 300 and 700+ bytes, which take the spill path.

sys_io_tests (131 calls) and sys_adapter_tests pass.

## Where the row stands

The row has no reference: ReXGlue's file layer has no equivalent call, and step12 times it alone. The remaining 53 ns are two shared-lock pairs (the links, then the mounts), the link map lookup, and the scan of 17 device prefixes. The next step takes one lock for both tables, followed by a bound row and a limit entry.
