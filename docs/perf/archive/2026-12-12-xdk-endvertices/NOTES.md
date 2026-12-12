# 2026-12-12: D3DDevice_EndVertices at its limit (2.2x faster than its first version)

EndVertices (The Simpsons Game sub_8244CEA0; Crackdown sub_826B9678) sets the command buffer's cursor to begin_end.
When bit 7 of tiling_flags is clear, the runtime then calls the title's end-of-vertices function. The original is
six instructions: two loads, a store and a byte test. In game (2026-12-03-d3d7-simpsons-buffer) the native was exact
but ran at 0.60-0.67x, so it was not bound.

## The cost, and the change

The first version checked the layout on every call:

- the largest of three field offsets against device_bytes;
- the device's span as plain memory, including the physical view's offset;
- the tail's flag returned through a reference.

Those checks don't change while a title runs. Now (any360/xdk/d3d_buffer.h):

- `EndVerticesPlan(layout)` makes the checks once: span 0 means the layout's fields are not all inside its device,
  so every call declines. The host makes it in SetD3dLayout (`g_end_vertices`), beside the ring extent.
- `D3dEndVertices(memory, plan, device)` returns declined / done / done-with-tail, with no out parameter.
  `detail::EndVerticesDevice` makes one compare for a device in the heap below the GPU's register window
  (device + span <= 0x7F000000), and the full plain-memory check otherwise.
- The bound wrapper (xdk_natives.h) tail-calls the title's function, and the self-test case uses the plan.
- `D3dEndVertices(memory, layout, device, callback)` stays, for the model tests.

## Tests

- xdk_d3d_state_tests TestBufferWriters: unchanged, still exact against the model on both layouts.
- New TestEndVerticesDevice: devices around every edge of plain memory (0x7F000000, 0x80000000, 0xE0000000, 2^32),
  on the standard, shifted and an overrunning layout. Each decides as the first version did and gives the same host
  address; no memory is touched. The fast, full and declined paths are each reached over 1000 times.
- The run had 1852787 checks, 0 failing; 0 bytes and 0 allocations over 24 M timed calls (xdk_d3d_bench).
- Suite (both GPUs): suite-excerpt.txt.

## The 100x-or-limit rule

xdk_limit_bench (xdk_limit_bench.txt): Ryzen 7 7800X3D, clang -O3, the call shape of the field natives, 2^21 calls a
run, best of 7, three runs:

| version | ns a call |
|---|---:|
| first version | 4.45-4.58 |
| model (the code read line by line, compiled for the host) | 3.89-3.91 |
| now | 1.75-2.04 |
| call floor (an empty function, same call) | 1.004-1.009 |
| work: 2 loads, 1 store, 11 ops over 3 load / 2 store ports, 6 a cycle | 0.37 |

Bound = max(call floor, work) = 1.0 ns. The title's own code was 3.8-10.0 ns in game, so the most any rewrite could
reach is 4-10x: 100x cannot be reached. The native is now within 1 ns of the floor and 2.2x faster than its first
version, and 2x faster than the model on the host.

In game: binding it in The Simpsons Game again and re-running the self-test (the "EndVertices" row, title ns
against native ns) is the next bench-batch check. Its result goes here.

## In game (the Simpsons, Any360 0.1.700 a419690f, EndVertices bound locally in fork simpsons-d3d7)

Lane A, cores 0xFF, NVIDIA, `--simpsons_ready_natives=true` (simpsons-d3d_selftest.txt):
- EndVertices: 3000 calls, 0 declined, 0 different; median title 5.0 ns against native 5.0 ns (1.00x), both at the
  self-test's timer floor (it reads in 1.25 ns steps); 0 B allocated. The in-game timer can't tell them apart; the
  host limit bench (LIMITS.md: 1.752 ns against a 1.004 ns floor) is the measure.
- The other six cases in the same run, all 0 different: SegmentEnd PM4 23.8/11.3 ns (2.11x), SegmentEnd records
  22.5/11.3 (2.00x), RingAlloc 11.3/5.0 (2.24x), BeginVizQuery 17.5/11.3 (1.55x), EndVizQuery 18.8/12.5 (1.50x),
  GpuBeginShaderConstantF4 22.5/12.5 (1.80x).
