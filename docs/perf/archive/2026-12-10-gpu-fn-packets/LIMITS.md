| Function | Measure | Any360 before (ns) | Any360 now (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---:|---|
| NOP (type-3 dispatch floor) | gfx_cp_packet_tests micro-bench, timers off, lane A, min of 3 | 4.81 | 4.35 | 1.3 | serial parse chain: header load, byte swap, count, next offset, ~6-7 cycles a packet on Zen 4; the rest itemised in NOTES (two frames, two indirect jumps, counter) |
| type-0 run, 4 dwords | same | 6.21 | 6.95 | 1.6 | parse floor + 16 payload bytes + one dirty-block OR |
| SET_CONSTANT, 4 dwords | same | 17.2 | 9.72 | 2.6 | parse floor + offset word + 16 payload bytes + one dirty-block OR; the 7.1 ns gap itemised in NOTES |
| SET_CONSTANT, 64 dwords | same | 140.2 | 14.20 | 6.5 | parse floor + 256 payload bytes swapped at 32 B a cycle + one dirty-block OR |
| LOAD_ALU_CONSTANT, 64 dwords | same | 45.3 | 15.57 | 12 | guest source read from L2/L3 (not the ring): 256 bytes at ~32 B / 1.5 ns, plus the parse floor |
| IM_LOAD, 256 dwords (cache hit) | same | 41.1 | 35.88 | 33 | a hit must compare the 1 KB guest microcode with the copy (no generic write-watch on guest memory) |
| DRAW_INDX DMA, asynchronous renderer | same | 81.0 | 55.19 | 30-40 | the hand-off to the renderer thread: ~3 cache lines (queue slot, register run, published index) come back from the renderer core; the 15-25 ns above it itemised in NOTES |

SET_CONSTANT and DRAW_INDX are not at their bound yet: the removable costs are listed in NOTES.md (follow-up).
"Before" is ede8ba5 (lane A, timers off, min of 9 passes); "now" is 76fcfa24 (new5/mb.new5.*.txt).
