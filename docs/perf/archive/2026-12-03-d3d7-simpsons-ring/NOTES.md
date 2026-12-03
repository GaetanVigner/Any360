# D7, The Simpsons Game: the ring group on D3dLayout

D6's segment and ring natives (`layer/host/rexglue/include/any360/host/d3d_draw.h`: RingSubmit, SegmentEnd,
SegmentSubmit, SegmentClose) had Crackdown's device offsets and flag bits written into their code. They now read them
from `D3dLayout`, and The Simpsons Game binds them on its own layout.

## The fields

Read in The Simpsons Game's code (`titles/simpsons/d3d_layout_read.json`, each with the instructions it comes from):

| field | Crackdown | Simpsons | read in |
|---|---|---|---|
| segment_counter | 10780 | 10908 | SegmentEnd sub_82457210 |
| segment_start | 14552 | 14904 | SegmentClose sub_82457B40 |
| segment_word | 14544 | 14896 | SegmentEnd |
| segment_saved (+4 the word) | 12952 | 13224 | SegmentEnd |
| tiled_recording | 12944 | 13216 | SegmentClose, the kick |
| pending_segments | 10872 | 11000 | KickOff sub_824572F8, BlockUntilIdle |
| segment_chain | 13000 | 13352 | SegmentClose |
| ring_write | 10824 | 10952 | AddCallsToPrimaryBuffer sub_82456E68 |
| capture_interface | 21156 | 21508 | AddCallsToPrimaryBuffer, SegmentEnd |
| ring_callback | 21296 | 21648 | AddCallsToPrimaryBuffer |
| direct_scratch_mask (query_flags) | 4 | 2 | AddCallsToPrimaryBuffer, SegmentEnd |
| no_segment_mask (query_flags) | 0x40 | 0x20 | SegmentClose, the allocator sub_82456D60 |
| top_round_mask | 4095 | 0 | Simpsons' SegmentClose does not round segment_top |
| segment_tag_mask | 0 | 0x81000000 | KickOff tags the dwords, AddCallsToPrimaryBuffer masks them back |

The flag bits moved as well as the offsets (Crackdown's bit 2 and bit 6 of +10813 are Simpsons' bit 1 and bit 5 of
+10941), so they are values of the layout (`_mask`), never paired by `tools/d3d_layout_map.py` and only read by hand.
The other titles' layouts leave them unknown: the natives decline there (`D3dRingExtent` 0).

Crackdown's generated code was gone from every checkout during this step (`generated/` empty), so the pairing tool
could not run: the four titles' `d3d_layout.json` got the new fields by the tool's own merge rule (Simpsons' read
values; unknown elsewhere), to be confirmed by the next `tools/d3d_layout_map.py` run.

## Changes beside the offsets

- RingSubmit declines more than one segment (r5 != 1): Simpsons' AddCallsToPrimaryBuffer loops over r5 segments, and a
  refusal of the command processor halfway could not fall back. Crackdown's callers pass 1.
- RingSubmit takes the dwords' low 24 bits when the layout tags them (Simpsons' KickOff hands 0x81000000 | dwords);
  Crackdown's untagged words are passed as before.
- SegmentClose rounds segment_top only when top_round_mask is non-zero (Simpsons' does not round it).
- SegmentClose leaves r3 the cursor, as D6's did. Simpsons' leaves the device when no segment is open; neither of its
  two callers reads r3 after it: the kick (sub_82457CC8 at 0x82457D58) reads the device through r31 and sets r3
  before its next call, and sub_8245C5F8 (0x8245C694) reads through r31 and sets r3 before its next call on every
  path.
- The device extent the four check (`D3dRingExtent`, 21300 for Crackdown, 21652 for Simpsons) is computed once a
  layout (`SetD3dLayout`). Computed each call, it made SegmentEnd 1.06x its original (run 1); once a layout, 1.59x.

Not done: the kick (RingMakeSpace sub_82457CC8: the port's hand patch guards its result; its callees are native),
BlockOnFence and BlockUntilIdle (GPU waits: Any360's GPU wait step is the native), Swap (16 runtime functions, no
Crackdown native beyond its packet), the vertex buffer lock and unlock (Simpsons' LockCpu reaches the current thread
and the pending range through its own functions sub_82432FF0 and sub_82456768, where Crackdown's ResourceLock does
both inline: its own native, not a layout change).

## Tests

`host_d3d_ring_tests` (registered with the suite): 6000 random calls a layout. On Crackdown's layout each native
against D6's version as it was (copied into the test): the same bytes, returns, r1, r3 and calls to the runtime and
the command processor. On Simpsons' layout against its four functions read line by line (stand-ins for the runtime's
callees and the command processor, logging their arguments): the same bytes, calls and r3, and the expected declines.
A layout with an unknown field: all four decline, nothing written. 53,468 checks, 0 failed (host_d3d_ring_tests.txt).
`xdk_d3d_state_tests`: Simpsons' binding layout has every ring field (extent 21652), Crackdown's default 21300.

## Measures

In game, The Simpsons Game minimized on cores 8-13, behind `simpsons_ready_natives` and `simpsons_ring_natives`:

| function | original ns | Any360 ns | speed | bytes / allocs a call | how |
|---|---|---|---|---|---|
| SegmentEnd (PM4) | 33.8 | 21.3 | 1.59x | 0 / 0 | self-test, 3000 calls, 0 different (selftest-run2.txt) |
| SegmentEnd (records) | 25.0 | 17.5 | 1.43x | 0 / 0 | self-test, 3000 calls, 0 different |
| SegmentClose | 370 | 290 | 1.28x | 0 / 0 | in game, 33,840 / 33,743 calls (ring_bench.txt), its submit included |
| KickOff | 490 | 240 | 2.0x | 0 / 0 | in game, 67,510 / 67,658 calls, its AddCallsToPrimaryBuffer included |
| AddCallsToPrimaryBuffer | 420 | 210 | 2.0x | 0 / 0 | in game, 67,510 / 67,658 calls |

The last three call the title's code and submit to the GPU, so the self-test's device copy cannot run them:
`simpsons_ring_bench` draws the side of each outermost call of the four at random (the native or the title's
code) and runs the calls it makes to the four on the same side, so each time includes its callees on its own side;
each is timed with the TSC (4.2 GHz) less the bench's own bookkeeping inside it, 150 s in the menus, medians. A first
bench alternated sides on each function's call count with steady_clock (100 ns steps) and gave 1.25x / 11x / 21x: the
nested calls shared the parity and ran on the other side, so it is replaced. SegmentEnd has no in-game figure: the
native SegmentClose ends its segment inline, so only the original side calls it (its self-test above is the measure).
Their bytes are checked by the unit tests against the title's code. The
original's AddCallsToPrimaryBuffer writes the ring, waits for its room and writes CP_RB_WPTR; Any360's hands the
segment to the command processor's queue (D6). In the menus: 5.9 command buffers a frame handed over directly, none
through the title's ring (the frame report). The natives allocate nothing; the command processor's queue is D6's.
selftest-run1.txt: the first run, with the extent computed each call (SegmentEnd 1.06x / 1.05x).

No frame-rate A/B: the menus run at the title's 30 FPS limiter; the per-call measures above are the comparison.
