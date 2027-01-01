# Lua's collector step: what limits it

A collection of N objects, S of them surviving, cannot take less than:

1. **The sweep's chain.** Every object's mark and link are read, and the link gives the next address: N dependent loads,
   none started before the one before ends. Measured bare: the bench's `chase`, same heap, same order, same cache state.
2. **The marking's lines.** Every value of a surviving table, closure, prototype and thread is read: at least the bench's
   `mark lines` lines an object, over the host's measured bandwidth.
3. **What stays the title's**: markroot, atomic, the frees. Not the native's, and not in the bound.

The bound is the larger of 1 and 1 + 2 where the two phases cannot overlap (the marking ends before the sweep begins, so
they add). The title's code over that bound says whether 100x is reachable; the native over it says what is left.

Two rounds (`times/lua-forza2-*.txt`), ns an object, median:

| Objects | Title | Native | Title / native | Chase | Title / chase | Native / chase |
|---:|---:|---:|---:|---:|---:|---:|
| 1,000 | 69.7-77.7 | 23.9-26.5 | 2.63-3.25x | 3.6-4.3 | 18-19x | 6-7x |
| 10,000 | 91.1-91.4 | 50.1-51.0 | 1.79-1.82x | 8.9-9.0 | 10x | 5.6-5.7x |
| 100,000 | 153.2-162.1 | 87.0-88.0 | 1.76-1.84x | 64.7-64.9 | 2.4-2.5x | 1.34-1.36x |

The chase is the sweep's chain alone, without the marking: on the bench's heap no native gets past these "title / chase"
figures, if the chain of a collection is no warmer than the bench's. It is not a proof: the chase runs right after a
restore, and in a collection the marking has just read the surviving objects. The `least` figure the bench prints (0.80
to 4.66 ns, lines read in address order, no dependency) is a true but useless bound: 33x to 105x.

Prefetching the marked objects' next reads was tried and left out: 84.9-87.5 ns against 87.0-88.0 at 100,000 objects,
and slower at 1,000 and 10,000.

Open: the chase follows the order the sweep meets, but its cache state is the one right after a restore, not after a
marking; in a title the heap's layout is the allocator's. A sweep that predicts an object's address from the collection
before would break the chain: not written, not ruled out.
