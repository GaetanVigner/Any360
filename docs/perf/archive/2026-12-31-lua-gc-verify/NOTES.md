# Lua's collector step: verify, long test, where the time goes (31 December 2026)

Written before any build or run of this change. Nothing is bound.

## Verify

A step calls thirteen functions of the title (allocator, finalisers), so it cannot run twice. The native runs first,
on a copy of the pages it reaches, and stops at each of those calls; the title's code runs the same stretch on the real
heap; arguments and bytes are compared; the title's function runs; the copy is taken again. This needs the thirteen
bound (`ANY360_XDK_BIND_LUA_STEP_511_VERIFIABLE`).

- A thread, not a fiber: the titles' fibers are left alone.
- Pages are copied when the native first reaches them, so no page fault handler is added beside the runtime's.
- Not compared: a page the title writes and the native never reaches. A byte another thread wrote between the copy and
  the comparison is reported as written by the title only: a step cannot be run again to settle it.
- One step in `any360_lua_gc_verify_step`.
- Cost: not measured. Each call of the title is two thread hand-offs and a copy of the pages reached so far.

## Where the time goes

From `../2026-12-30-library-own-code/times/lua-*.txt` (ns an object, native): 28 to 55 at 1,000 objects (130 KB), 62 to
78 at 10,000 (1.3 MB), 89 to 98 at 100,000 (13 MB). The heap that fits a cache costs a third to a half of the large one,
so both count, and the part that grows with the heap is memory. The two rounds differ by up to 2x at 1,000 objects: these
figures do not separate computation from memory finely. The bench's heap is shuffled, not a title's layout.

- The sweep is a chain of dependent loads: an object's address is in the one before. No prefetch of the list itself is
  possible. The string buckets are independent chains, and their heads are known ahead.
- The gray list is last in, first out: what a traversal will read is known when the object is pushed.

The bench also times `chase` (the lists followed in their order) and counts the lines a collection must touch. Figures and
what they bound: `LIMITS.md`; raw output: `times/`.
