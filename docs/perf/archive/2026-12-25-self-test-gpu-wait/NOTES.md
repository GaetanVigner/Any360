# The D3D self-test's case that waited for a GPU (2026-12-25)

State: built and run out of game, every test below green. No in-game self-test yet: TDU needs a build whose d3d_layout.h holds
`l.allocator`.

## What happened

Test Drive Unlimited, Any360 0.1.1439, `--any360_d3d_selftest`: the case DrawVerticesUP (82676C48) started at 21:14:23 and
never ended; its thread ran about 900 GPU wait steps a second. No report was written for any case.

## The cause, in TDU's instructions

`BeginInputs` (d3d_cases.h) opens a segment in the scratch so that BeginVertices takes its room there. TDU's allocator,
sub_8267F9E8, never looks at the segment (+13160). It calls a function through a pair of words of the device:

    lwz r3,13168(r31)      the function's context, a device
    lwz r11,13164(r31)     the function
    li r4,1 ; mtctr r11 ; bctrl

sub_826871B0 (the device's creation) stores sub_8267F7E0 there, the ring's allocator; sub_82682C10 (a segment opened)
stores sub_82681958, which takes the room in the segment. Both store the device itself as the context.

The self-test runs on a copy of the title's device. The copy holds the title's pair, so each call of the case, the
original's as the native's, took room in the title's own ring, on the title's own device: nothing puts that back. The
ring's allocator then calls sub_8267F158, which waits until the GPU has passed the new end, or is on the same lap. The
D3D thread is the one that would give the GPU more work, and it is in that wait.

That the room came from the title's ring also means the case wrote vertices into it, and moved its top, before it hung.

## The fix

- `tools/d3d_allocator.py` reads the pair from the title's generated code when its d3d_layout.h is made (as the end of
  DrawVerticesUP): `l.allocator = {13164u, 0x82681958u};`. Nothing by hand.
- `BeginInputs` puts the segment's function and the case's device in the pair. sub_82681958 reads only words the inputs
  set already (+13160, its +152 and +156, +13524, +40, +44, +48).
- A pair found whose function is not read: the case is not run, and says why.

## The other titles and cases

The allocator BeginVertices reaches, in each title whose BeginVertices is known:

| Title | It takes the room in the segment | Pair |
|---|---|---|
| Crackdown | 826BA938, inline | none |
| Mirror's Edge | 82812F50, inline | none |
| The Simpsons Game | 82458E60, on the device it is given | none |
| Split/Second | 888EBC98, the same | none |
| Sonic 06 | 8253B850, the same | none |
| Forza 2 | 82374EB0, the same | none |
| GTA IV | 829D59A8, the same | none |
| Burnout Paradise | 88696078, the same | none |
| Test Drive Unlimited | 82681958, through the pair | +13164 |

They read the segment on the case's device, and its +152, which the inputs set to 1: no hole. CoD Black Ops, Far Cry 3,
NFS Most Wanted, Fable II and SvR 2009 have no `segment` in their layout: the case is refused there.

The cases on `BeginInputs`: DrawVerticesUP and the four DrawBegin ones (only Crackdown registers those). The cases on
`DrawIndexed::Setup` alone (the draws, SetPredication, Query Issue) reserve no room: the cursor has room, so they never
ask the allocator. In TDU the other cases whose function can reach sub_8267F9E8 or sub_82680408 (which calls through the
same pair) do so only when the command buffer or the release list is full: dirty words and constants,
GpuBeginShaderConstantF4, RingAlloc, SetVertexDeclaration. Their inputs always leave room. Resource Release reaches the
wait only at a last reference, which its inputs exclude.

## The guard

While the self-test runs a call, a bound wait step (`D3dGpuWaitStep`) that would go on returns 0. In the 14 titles every
one of the step's callers leaves its wait on 0 (read in their code: 90 calls), so the call returns. The case is stopped, its
memory put back, one line written, and the next case runs. A few functions (the tiles' replay, the device's suspend) can
come back to their wait: after 4096 steps in one call the report is written as it stands and the process ends. The same
when a call has not returned for 60 s, seen from another thread: that covers a title whose step is not bound.

Two limits. A stopped case may already have written outside of the self-test's memory: the guard ends the wait, it cannot
undo that. And a case whose calls waited a few steps and then ended well is now stopped too.

## Tests

- `host_d3d_selftest_waits_tests`: the case on models of TDU's own code (82676C48 and what it calls, both functions of the
  pair, the ring's wait). Without the pair: the wait is reached, the title's device is changed, the call is stopped. With
  it: 3000 calls the same, no wait, the title's device and ring unchanged. The title's device is set up by hand from what
  sub_8267F7E0 and sub_8267F158 read, not taken from a run.
- `host_d3d_selftest_tests`: TestWaits, TestAllocator.
- `tools/test_d3d_allocator.py`.

Results:

| Program | Result |
|---|---|
| host_d3d_selftest_waits_tests, without the pair | stopped at compared call 26 of the original; 91 calls through the pair, all 91 to the ring's function |
| host_d3d_selftest_waits_tests, with the pair | 3000 calls, 3000 the same, 0 declined, 0 waits; 2615 blocks given, 385 refused; 3044 checks, 0 failed |
| host_d3d_selftest_tests | 4002 checks, 0 failed |
| host_d3d_ring_tests | 170676 checks, 0 failed |
| host_d3d_layout_tests | 51399 checks, 0 failed |
| host_module_natives_tests native | 26 checks, 0 failures |
| host_d3d_limit_bench check, Crackdown and TDU | 110 and 65 rows proven, 0 failures; controls seen |

TestWaits failed on its first run: a compared call whose replacement reached the wait was already counted. `CompareCall`
now counts a call once both sides have run.
