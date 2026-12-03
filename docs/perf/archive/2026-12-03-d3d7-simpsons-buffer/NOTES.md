# D7, The Simpsons Game: the 17 D3D entries left red on the XDK chart

The 17 names came from The Simpsons Game port's signature match (`re/native_renderer_plan.md`), with no counterpart
named in Crackdown. Each was read in Simpsons' generated code and compared with Crackdown's and CoD's runtimes
(instructions with addresses and numbers masked, `difflib`):

| Simpsons | name | closest | outcome |
|---|---|---|---|
| 0x82457F50 | D3D_RingAlloc | Crackdown sub_826BA458 100% | native, bound |
| 0x8244EEA8 | D3D_BeginVizQuery | none (Crackdown has no viz queries) | native, bound |
| 0x8244EF78 | D3D_EndVizQuery | none | native, bound |
| 0x82444BD8 | D3DDevice_GpuBeginShaderConstantF4 | none in Crackdown | native, bound |
| 0x82452018 | D3D_PollGpuProgress | Crackdown sub_826BBEE0 100% | already native: the same address as "D3D GPU wait step"; duplicate seed entry removed |
| 0x8244CEA0 | D3DDevice_EndVertices | Crackdown sub_826B9678 (3 instructions, no tail call) | native exact, 0.60-0.67x: not bound |
| 0x82448178 / 0x82448308 | CreateShaderA / B | Crackdown sub_826B3338 95% / sub_826B3748 94% | not native: title heap |
| 0x82440578 | D3DDevice_CreateTexture | CoD D3DDevice_CreateTexture 94% | not native: title heap |
| 0x824418A0 / 0x824419A0 | D3DVertexBuffer_Lock / Unlock | Crackdown sub_826ACE40 / sub_826ACE90 100% | not native: wrappers of LockCpu / the unlock |
| 0x824572F8 | D3D_KickOff | Crackdown SegmentSubmit sub_826BB348 72% | not native: ring |
| 0x82457CC8 | D3D_RingMakeSpace | Crackdown kick sub_826BB408 88% | not native: ring |
| 0x82456E68 | D3D_AddCallsToPrimaryBuffer | Crackdown RingSubmit sub_826BAD58 64% | not native: ring |
| 0x824574B8 | D3D_BlockOnFence | Crackdown sub_826BB4F0 75% (not the fence sub_826BB5C8) | not native: GPU wait |
| 0x82458080 | D3D_BlockUntilIdle | CoD D3D_BlockUntilIdle 88% | not native: follows BlockOnFence and the kick |
| 0x824544F0 | D3DDevice_Swap | Crackdown sub_826BCA98 79% (not the packet sub_826BC568) | not native: ring, last |

The plan's names are kept although two do not match the reference names' roles (its "RingMakeSpace" is the kick,
its "KickOff" the segment submit): the seed keys on them.

## What was done

- `any360/xdk/d3d_buffer.h`: D3dReserve, D3dEndVertices, D3dBeginVizQuery, D3dEndVizQuery,
  D3dGpuBeginShaderConstantF4 on D3dLayout; each declines where the runtime makes room or a field is outside the
  device. Models instruction by instruction in `d3d_reference.h` (namespace buffer).
- D3dLayout: `command_limit` (+52, RingAlloc's check; read by the pairings in every title) and the visibility queries'
  `viz_ids`, `viz_depth`, `viz_used`, `viz_control` (0xFFFFFFFF by default: Crackdown's runtime has none).
- `tools/d3d_layout_map.py` takes hand-read fields (`titles/<title>/d3d_layout_read.json`). The Simpsons Game's:
  the viz fields, and `float_constant_base` 120/376: the pairings gave 112/368 from one pairing with sub_82459960,
  which does not read the constants; GpuBeginShaderConstantF4's `addi r8,r8,120` gives 120.
  The other natives bound in The Simpsons Game do not read float_constant_base.
- `tools/d3d_names_map.py` keeps hand-read names (third field "read ..."); `tools/d3d_roles.py` reads three-field
  names; `titles/simpsons/d3d.json` written.
- The Simpsons Game (branch simpsons-d3d7): the four bound behind `simpsons_ready_natives` (off by default), the five
  self-test cases, the self-test counting from the shader setters.

## Tests

`xdk_d3d_state_tests` TestBufferWriters: 4000 calls a layout (Crackdown's, shifted, every title's test layout, and
The Simpsons Game's binding layout), cursors with and without room, ids, depths, flags, counts, the out pointers in the
words written and in the device: a call taken leaves the model's bytes and r3, a declined one leaves memory as it was.
1,764,789 checks, 0 failing.

## Measures

In game (`--any360_d3d_selftest`, minimized, cores 8-13, 3000 calls a case, on a copy of the device): see
selftest-run*.txt and D3D_PERF.md (run 3, after EndVertices was unbound): 0 different in all three runs, run 3 RingAlloc 2.00x, BeginVizQuery 1.44x, EndVizQuery 1.59x, GpuBeginShaderConstantF4 1.90x, EndVertices 0.69x. Runs 1 and 2 (the second with the machine shared):

| function | original ns | Any360 ns | speed | bytes / allocs a call |
|---|---|---|---|---|
| RingAlloc | 12.5 / 18.8 | 5.0 / 10.0 | 2.49x / 1.87x | 0 / 0 |
| BeginVizQuery | 16.3 / 33.8 | 12.5 / 22.5 | 1.30x / 1.50x | 0 / 0 |
| EndVizQuery | 18.8 / 32.5 | 13.8 / 21.3 | 1.36x / 1.53x | 0 / 0 |
| GpuBeginShaderConstantF4 | 23.8 / 46.3 | 13.8 / 25.0 | 1.73x / 1.85x | 0 / 0 |
| EndVertices | 3.8 / 10.0 | 6.3 / 15.0 | 0.60x / 0.67x | 0 / 0 |

EndVertices: the first version checked each field against the device (three plain-memory checks); one check of the
device and one of the largest offset brought it from 0.60x to 0.67x, still slower than the original's six instructions
(two loads, a store, a byte test). Not bound.

Host (`xdk_d3d_bench`, model -> native, xdk_d3d_bench.txt): 0 bytes and 0 allocations over 24 M timed calls.

No frame-rate A/B: these functions are a few calls a frame in the menus (the self-test runs from the 2000th shader
set); their in-game check is the self-test.
