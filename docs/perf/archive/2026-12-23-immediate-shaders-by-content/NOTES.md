# Immediate shader loads known by their content (2026-12-23): not landed

**Not landed: worth at most about 90 us of CPU a frame, within the noise, and some loads get slightly slower.** No frame
time was measured with and without it. The code is kept on `origin/immediate-shaders-by-content` (e2159cf4).

`IM_LOAD_IMMEDIATE` carries the microcode inside the ring. `LoadShader` looked loaded shaders up by address, and an
immediate load lands at another address each time, so the same few shaders were swapped and hashed again and again. An
immediate load's key is now a hash of its words with bit 63 set, which no address key has. The bytes are still compared
in full on a hit, so a hash collision costs a reload, not a wrong shader. Taken up again from the patch dropped at the
2026-12-14 freeze (`origin/gpu-fn-packets-followup-dropped`), with the `shader_load_misses()` counter it lacked.

## Micro-bench

`gfx_cp_packet_tests --bench --case IM_LOAD --timers off`, medians of 3 runs, old and new alternating, Radeon busy
with other replays. ns a load:

| load | by address | by content |
|---|---:|---:|
| 64 dwords, 6 shaders | 505.8 | 50.1 |
| 128 dwords, 6 shaders | 781.1 | 88.6 |
| 64 dwords, all different (worst case) | 508.0 | 524.2 |
| 128 dwords, all different (worst case) | 788.6 | 825.7 |
| IM_LOAD, 64 dwords (not changed) | 20.1 | 19.8 |
| IM_LOAD, 256 dwords (not changed) | 38.1 | 40.4 |

A shader never seen before costs 3 to 5% more.

## The 25 captures on disk

`gfx_cp_packet_tests --profile` with both keys (`raw/census.txt`). The counts are exact; the times are one run each on
a shared machine, so an order of size only. "Swapped and hashed" counts IM_LOAD misses too.

| capture | kicks | immediate loads | swapped and hashed | ns an immediate load | saved, us | us a frame |
|---|---:|---:|---:|---:|---:|---:|
| ref_black | 4 | 96 | 205 -> 129 | 312 -> 198 | 11 |  |
| ref_debris | 4 | 117 | 228 -> 135 | 265 -> 133 | 15 |  |
| ref_lamp | 4 | 123 | 228 -> 129 | 461 -> 95 | 45 |  |
| ref_spawn3 | 3 | 109 | 344 -> 257 | 265 -> 143 | 13 |  |
| city | 60 | 506 | 2625 -> 137 | 34 -> 45 | -6 | -0.3 |
| interior | 200 | 1682 | 6506 -> 148 | 37 -> 42 | -9 | -0.1 |
| ss_carselect_0.1.761 | 60 | 520 | 532 -> 17 | 349 -> 70 | 145 | 3.5 |
| ss_mainmenu | 32 | 1944 | 1377 -> 77 | 211 -> 37 | 338 |  |
| ss_mainmenu_0.1.761_natives_off | 60 | 4243 | 3050 -> 87 | 221 -> 38 | 775 |  |
| ss_menu | 40 | 216 | 221 -> 14 | 308 -> 72 | 51 |  |
| ss_race | 30 | 2041 | 1412 -> 441 | 194 -> 37 | 320 | 64.1 |
| drive | 9 | 202 | 430 -> 258 | 254 -> 75 | 36 |  |
| t1 | 14 | 222 | 175 -> 19 | 191 -> 29 | 36 |  |
| coop | 2 | 868 | 755 -> 58 | 638 -> 83 | 481 |  |
| homer | 32 | 3865 | 1744 -> 53 | 363 -> 89 | 1058 |  |
| street | 3 | 1196 | 793 -> 57 | 569 -> 136 | 518 |  |
| bowerstone | 60 | 2025 | 1254 -> 132 | 394 -> 136 | 523 | 37.3 |
| me_full | 231 | 1493 | 1149 -> 56 | 393 -> 125 | 399 |  |
| me_grid | 60 | 1306 | 1833 -> 683 | 283 -> 58 | 295 |  |
| me_grid_ref | 9 | 157 | 642 -> 507 | 384 -> 97 | 45 |  |
| me_live2 | 10 | 159 | 165 -> 38 | 264 -> 136 | 20 |  |
| me_live3 | 10 | 127 | 143 -> 38 | 397 -> 159 | 30 |  |
| me_prompt | 60 | 1110 | 942 -> 44 | 284 -> 44 | 265 |  |
| me_ref | 8 | 133 | 638 -> 527 | 230 -> 129 | 13 |  |
| elev_s1_multi | 40 | 757 | 1220 -> 585 | 251 -> 47 | 155 | 12.9 |

Fewer shaders are swapped and hashed in all 25. The table's times cover `IM_LOAD_IMMEDIATE` packets only: shaders that
come in the natives' own records (opcode 7E, `record::kShader`) use the same path and are timed under 7E, so
Crackdown's lines, whose misses are nearly all there, do not show their saving.

## Worth of a frame

A repeated 64-dword load costs 456 ns less when it used to be swapped and hashed again. Such loads a frame (the exact
drop in "swapped and hashed", records included, over the capture's swaps):

| capture | swaps | reloads avoided a frame | x 456 ns |
|---|---:|---:|---:|
| Split/Second, race | 5 | 194 | 89 us |
| Crackdown, city | 21 | 118 | 54 us |
| Crackdown, interior | 70 | 91 | 41 us |
| Fable II, Bowerstone | 14 | 80 | 37 us |
| Mirror's Edge, elevator | 12 | 53 | 24 us |
| Split/Second, car select | 41 | 13 | 6 us |

An upper estimate: it leaves out the hash that every immediate load now pays, about 30 ns at 64 dwords and 60 at 128
(an unchanged IM_LOAD hit costs 20 ns at 64), also when the shader was already found at its address. The race's
packets, hash included, come to 64 us. Bigger shaders save more a load.
**This is within the noise**: a replayed frame's CPU time moves by more than 1 ms between runs.

**It is not never slower**: a shader never seen costs 3-5% more, and Crackdown's immediate packets, already found at
their address, went from 34-37 to 42-45 ns (one run each; under 0.3 us a frame). How many record loads were already
found at their address is not counted, so Crackdown's net is not known.

## Verdict: archived, off

What would reopen it: looking up by address first and by content only when the bytes differ. A load found at its
address would then cost what it does today. Then a count of the record loads, and a CPU-only bench of the command
processor.

## Checks

- `ImmediateLoads()` in `gfx_cp_packet_tests`: 0 failing checks for the program. `gfx_cp_tests`, `gfx_shader_tests`: 0.
- Not run: replay digests with this change, the full suite, a game.
