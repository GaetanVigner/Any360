# A title's own functions: one binding and one proof for every port

The library functions have a verify (`--any360_xdk_verify`); the functions a port rewrites in its title's own code had
none, and each port would have written its own. Asked by the Simpsons port (8269EB80, a list erase that moves the tail
once an element) and by the ports' rule: bit-exact natives of the title's code, each with its proof.

`any360/host/title_natives.h`: `ANY360_TITLE_BIND(address, native, writes)`. The port gives the native and the memory it
may write; Any360 gives the settings, the verify, the counts by address and the report's line.

- Compared: the memory named, r3 and f1 (not with `ANY360_TITLE_BIND_VOID`), the registers a call keeps, the
  floating-point control bits. Also reported as different: a write by either side within 256 bytes of a named range (in
  the same 4 KB page), so ranges that miss what the function writes nearby do not pass for a proof, and a decline that
  changed something.
- Not seen: a write far from every named range, and memory another thread reads between the two sides. The port reads the
  function's stores for the first.
- `--any360_title_skip=<addresses>` leaves functions to their own code for an A/B, with the others still on the native
  path (any360_xdk_skip sends every library function through the slow path, which weighs on one side of an A/B).
- `host_title_natives_tests`: the native path, its declines and settings, and the verify against natives wrong in eight
  ways. `--bench` times the binding.

The function and its native both run on the verify's calls, so it fits only a function whose whole effect is memory.

## Cost of the binding

`host_title_natives_tests --bench`, three runs, 2026-12-30, the PC's processors no longer stopped every 594 ms: a native
that does nothing takes 1.14 to 1.20 ns called straight and 1.61 to 1.62 ns through its binding, 0 allocations. The test
itself: 257 checks, 0 failing.
