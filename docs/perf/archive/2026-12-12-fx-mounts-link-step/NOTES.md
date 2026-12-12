# fx-mounts, step 2: the link step in one pass; where the lookup's time goes

**Setup**
- Base: origin/main ad8d937a (worktree `any360-fx-mounts-base`, `out/fx-mounts`), against this branch at c52b7804.
- Both sides were built with `Invoke-Build`, and `Assert-FreshBuild` passed before the runs.
- The `head=` in `hashes.txt` is the build's tree hash (machine-lock's `Get-BuildHead`), not a commit. The base tree also carried this branch's bench file, uncommitted, so its runs print the parts rows.
- The exes differ (SHA-256 in `hashes.txt`).
- Lane A, cores 8-11, five runs of each side alternated. Top level: `sys_step12_bench 5 Files` after. `before/`: the same on the base. `diag/`: XamProfile rows of `sys_abi_bench`, and the lookup taken apart (`ANY360_BENCH_PARTS=1`, from the previous build of the same code).

## Change

`CanonicalView` scans for the first `:`, `\` or `/` in one loop. It used to call `find(':')`, which walks the whole path of a device path, and then `find_first_of`. The predicate is the same: the path names a link only when its first such character is a colon.

**Results (medians, ns)**

| Row | Before | After | Gain |
|---|---:|---:|---:|
| Files Knows (link + 17 mounts) | 51.8 | 44.3 | 1.17x |
| NtCreateFile + NtClose | 22,914 | 22,712 | unchanged |
| XamProfileOpen + XamProfileClose | 135.4 | 134.7 | unchanged |

## Correctness

sys_object_tests `MountLookups`:
- 40000 random paths against a model, now with 412 mounts and unmounts made among them.
- Then three readers calling `Knows` and `Resolve` on devices that stay mounted and names never mounted, while a writer mounts, unmounts, links and unlinks others: 30003 reads, 0 wrong.

sys_io_tests (131 calls) and sys_adapter_tests pass.

## Where the time goes (diag/parts_*)

| Part | ns |
|---|---:|
| Link + 17 mounts | 43.4 |
| Device path, 17 mounts (no link) | 28.3 |
| Unknown link (link step only) | 16.0 |
| One shared lock pair | 3.8 |
| The same lookups on plain tables, no locks | 32.6 |
| The same, with two shared lock pairs | 39.7 |
| Thread-local generation check | 0.3 |
| `std::atomic<std::shared_ptr>` load + release | 6.5 |

- **The locks** are about 8 ns of the 44. A lock-free reader through an atomic `shared_ptr` would cost more than the lock it replaces. A generation check is the only cheaper read, and a snapshot read that way has to be rebuilt on every mount and link.
- **The prefix scan** is not the bulk. A hash index probed at the path's separators was tried and dropped: Knows 53 -> 60 ns, XamProfileOpen+Close 140 -> 158 ns. It is kept on the branch `fx-mounts-hash-index-dropped`, with its runs under `docs/perf/archive/2026-12-12-fx-mounts-hash-index-dropped` there.

## Status: open

The row has no reference: ReXGlue has no equivalent call, so there is no 100x to reach. The work this lookup needs is one link compare and one device-prefix compare, a few ns, so 44 ns is not near a limit. No LIMITS entry is filed.

What is left is fixed cost spread over the call:
- lowering into stack buffers;
- the heterogeneous map compare;
- two `std::string` spills;
- `Resolve`'s copies on the open path.

The open path (NtCreateFile, 0.49x of the host's open+read+close) is the next target, and its own cost is in microseconds, not in this lookup.
