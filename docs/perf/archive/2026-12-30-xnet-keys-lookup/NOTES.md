# Thread lookup: the caller's own KTHREAD, and a cheaper hash

`Scheduler::Find` answers the calling thread's own KTHREAD from its `thread_local` pointer, with no lock or table. The
table's hash is now the product's high bits instead of the standard library's default.

The pointer is cleared when the thread ends (`Run`) and when its own host thread frees the object (`OnFree`).
`sys_object_tests` frees an ended thread from its host thread, reads 0 for the dead KTHREAD, then reads the values of a
new thread that reuses the address.

ns a call, `sys_abi_bench 9 BasePriority`, one run a side under lot G:

| row | caller | walk (before the table) | table, default hash | now |
|---|---|---|---|---|
| Query, first thread | not a guest thread | 14.9 | 19.1 | 10.5 |
| Set, first thread | not a guest thread | 17.5 | 22.0 | 11.2 |
| Query, last of 66 threads | not a guest thread | 40.1 | 11.2 | 10.8 |
| Query, own thread | the thread itself | - | - | 5.4 |

The three first rows call from the bench's main thread, so only the hash moves them; the last row is the shortcut.

The runs are not of the same conditions: the loop's empty-function floor was 2.0 to 2.2 ns in the two earlier runs and
1.4 ns in this one. Taken off each row, the three rows are still under the walk's.

The line in `OnFree` that clears the pointer when a thread frees its own object is defensive: no test reaches it.
