# 2026-12-03: CoD's D3D natives under the self-test; the shaders' link early return

Call of Duty: Black Ops with `--codbo_xdk_natives_unchecked=true --any360_d3d_selftest=true`, lane B (cores 8-13,
AMD Radeon), route1 replay; 10 D3D cases, 3000 calls each, on a copy of the device.

Before: every case 0 different except the shaders' link, 319 of 3000 different at the program word (r5 + 1). CoD's
sub_824B2D88, like Test Drive Unlimited's sub_8268E7C0, returns untouched when the vertex shader part's byte 8 has its
low 3 bits at 7; `detail::LinkShaders` had no such return and rewrote the program word's interpolator bits (20-23).
The self-test's scratch is random, so one call in 8 had that byte.

Change: `detail::LinkShaders` returns at once for that byte (its plain-memory check now starts at +8); the self-test case
sets the byte explicitly, 7 one call in 8.

After: 10 cases, 0 different, 0 allocations a call.

| case | original | native | speed |
|---|---|---|---|
| D3DResource GetType | 12.5 ns | 11.3 ns | 1.11x |
| Format block | 13.8 | 8.8 | 1.57x |
| Texture dimensions | 16.3 | 13.8 | 1.18x |
| ViewportEnable | 11.3 | 10.0 | 1.12x |
| blend enable | 15.0 | 8.8 | 1.71x |
| separate alpha blend | 15.0 | 8.8 | 1.71x |
| HiZControlByte1 field | 6.3 | 6.3 | 1.00x (0.83x in the run before: one 1.25 ns timer step) |
| Resource AddRef | 295.0 | 12.5 | 23.6x |
| Resource Release | 235.0 | 15.0 | 15.6x |
| shader link | 250.0 | 106.3 | 2.35x |

Raw reports: d3d_selftest-before.txt, d3d_selftest-after.txt.
