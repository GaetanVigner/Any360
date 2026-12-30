# D3D self-test: each slice runs with its own thread's r13

Found by the Burnout Paradise port on 0.1.1529: its self-test case CreateTexture crashed in 2 of 12 launches with every
native bound and in 1 of 12 with the memory and string natives skipped, in the title's own heap (RtlFreeHeap's merge
88683298), and the heap was seen changing under another thread in 6 of 24 launches.

The self-test takes the registers of the first call that names the device and builds every later call from them. Its
slices run on whichever of the title's threads makes a D3D call: r13 then named the first thread's PCR. The title's
critical sections know their owner by it, so a section the first thread was inside let the slice in as a recursion, and
two threads changed the heap at once.

Each slice now takes r13 from the thread it runs on; r1 stays the self-test's own stack.

- `host_d3d_selftest_tests`, TestSliceThread: a section held by the first thread refuses the slice of the second.
- A case whose original takes one of the title's locks, in a title that calls D3D from several threads, may have crashed
  or differed for this reason before this version. A result of 0 different stands.
- Not shown yet: the launches again on Burnout with this change.
