# Hot PM4 packet handlers: DRAW_INDX, SET_CONSTANT, IM_LOAD / LOAD_ALU_CONSTANT (rows 4, 7, 9 of gpu-functions.md)

Branch gpu-fn-packets, from main ede8ba5 (0.1.628). Machine: Ryzen 7 7800X3D (Zen 4), RTX 5070 Ti (lane A), Radeon
iGPU (lane B). Target: each handler 100x faster, or a proof that it sits near its limit.

Result: no handler can reach 100x (the bound below is above the 100x target for every one of them); each was made
faster toward its bound, SET_CONSTANT the most (up to 8.5x on a long run, 4.4x on Split/Second's mix). The register
hand-off to the renderer thread (row 8, `AsyncRenderer::SendRegisters`) was changed with it, because the draw's cost
is mostly that hand-off.

## What changed

- **Byte swap**: `SwapWords` (SSSE3 `pshufb`, chosen at start-up by cpuid; scalar below 32 words, where the call and
  the tail cost more than they save) for type-0 runs, SET_CONSTANT, LOAD_ALU_CONSTANT / LOAD_CONSTANT_CONTEXT and
  shader microcode.
- **SET_CONSTANT** reads its words straight from the ring when they do not wrap (was one `Next()` a word through the
  reader) and stores them with one swap; LOAD_ALU_CONSTANT and LOAD_CONSTANT_CONTEXT swap straight from guest memory
  (was one `LoadBig` a word). The plain-run test (`PlainRun`: no DC_LUT, SCRATCH or COHER_STATUS_HOST register in the
  run) is shared by type 0 and the constants.
- **Dirty blocks**: a summary word of the 41 dirty words; `TakeDirtyBlocks` returns it and `SendRegisters` walks only
  the words set (was all 41 words, a 21 KB stack array and `__chkstk` a draw: now a member array).
- **IM_LOAD**: the loaded shader is found through a 64-entry direct-mapped table in front of the unordered_map; a hit
  compares the guest's words with SSE2 (`SameWords`) and lends the known microcode to the slot by swapping vectors
  instead of copying it (`Show` / `ReturnMicrocode`; the other slot copies when both slots show the same shader).
  `AsyncRenderer::Stable` remembers its last 32 shaders by hash, so a reloaded shader is not copied into the queue
  again.
- **Draw**: `StartDraw` / `SetDrawIndices` write their registers directly (they are not special registers: a
  static_assert says so); the timers' per-opcode `fetch_add` became a plain load and store (one writer); the
  rarely-taken type-3 cases (INTERRUPT, REG_TO_MEM, COND_WRITE, MEM_WRITE) moved to noinline members so
  `ExecuteType3` has no exception-handling frame; the recent-packet ring has no division.
- `VulkanRenderer::GetModule`: the `shaders` timer starts after the cache-hit return, so the `shaders` counter now
  times translations only (it timed every lookup). Told opt1 (owner of renderer.cpp).

The translated shader cache key (FNV-1a of the swapped microcode) is unchanged, so pipeline and shader caches on disk
stay valid.

## Tests

- `gfx_cp_packet_tests` (new, run by `layer/sys/test.ps1`): a reference model of the command processor's register file,
  draws and shader slots, against the real one on random PM4 streams (type 0 runs across the special registers,
  SET_CONSTANT across the ring's end, LOAD_ALU_CONSTANT / LOAD_CONSTANT_CONTEXT, IM_LOAD and IM_LOAD_IMMEDIATE reloads
  and changes, DRAW_INDX / DRAW_INDX_2, indirect buffers), synchronous and asynchronous renderer: 0 differences on
  every draw (seeds 1-6, 2,800 kicks). Its `--digest` mode hashes, per draw and copy, the whole register file, the
  draw and both shaders on a recorded capture; its `--bench` mode times each handler.
- Capture digests, base vs new (null renderer, every event's full state): identical on all five captures, Crackdown
  city (85,429 draws), Simpsons street (2,050), TDU drive (8,949), CoD Black Ops ref_spawn3 (14,324), Split/Second
  ss_race (20,307); the captures are title data and stay outside the repository.
- `gfx_cp_tests` 0 failing; `layer/sys/test.ps1 -Gpus NVIDIA,Radeon` green.

## Micro-benches (lane A, cores 8 and 10, ns a packet, minimum of 9 passes, timers off; mb-base-*.txt, mb-new-*.txt)

| packet | base | new | speedup | 100x target | bound (below) |
|---|---|---|---|---|---|
| NOP | 4.78 | 4.77 | 1.0x | 0.05 | 1.3 |
| type 0, 4 dwords | 6.2 | 7.5 | 0.83x | 0.06 | 1.3 |
| type 0, 16 dwords | 7.7 | 8.3 | 0.93x | 0.08 | 1.3 |
| type 0, 64 dwords | 16.0 | 12.5 | 1.28x | 0.16 | 2.6 |
| SET_CONSTANT 4 | 17.2 | 12.1 | 1.42x | 0.17 | 1.3 |
| SET_CONSTANT 16 | 42.0 | 15.1 | 2.79x | 0.42 | 1.5 |
| SET_CONSTANT 64 | 141.4 | 16.8 | 8.42x | 1.41 | 2.6 |
| LOAD_ALU_CONSTANT 16 | 20.9 | 16.6 | 1.26x | 0.21 | 1.5 + guest read |
| LOAD_ALU_CONSTANT 64 | 45.5 | 18.8 | 2.42x | 0.46 | 2.6 + guest read |
| IM_LOAD 64, reloaded | 24.6 | 23.5 | 1.05x | 0.25 | 1.3 + compare 256 B |
| IM_LOAD 256, reloaded | 39.4 | 40.6 | 0.97x | 0.39 | 1.3 + compare 1 KB |
| DRAW_INDX_2 auto, no-op renderer | 9.55 | 9.87 | 0.97x | 0.10 | 1.3 |
| DRAW_INDX DMA, no-op renderer | 11.8 | 11.8 | 1.0x | 0.12 | 1.3 |
| DRAW_INDX DMA, asynchronous renderer | 79.4 | 58.7 | 1.35x | 0.79 | hand-off, below |
| SET_CONSTANT 16 + DRAW_INDX, asynchronous | 121.9 | 77.5 | 1.57x | 1.22 | hand-off, below |

Type-0 runs under 32 words lost 0.6-1.3 ns: the dirty summary word is written with each run, and it is what lets
each draw's register hand-off skip the empty words (20 ns a draw saved, above). On the title captures type 0 is
equal or faster (below).

## Title captures (null renderer, cores 8 and 10, timers on, ns a packet, minimum of 3; profiles/)

| capture | SET_CONSTANT | LOAD_ALU_CONSTANT | IM_LOAD | IM_LOAD_IMMEDIATE | DRAW_INDX | DRAW_INDX_2 | type 0/1 | kicks ms (timers off) |
|---|---|---|---|---|---|---|---|---|
| crackdown-city-720p | 21.2 -> 19.3 (1.10x) | 26.7 -> 17.4 (1.53x) | 36.6 -> 31.8 (1.15x) | 48.6 -> 39.6 (1.23x) | 15.0 -> 11.0 (1.36x) | 10.1 -> 9.6 (1.05x) | 241.4 -> 208.6 (1.16x) | 39.13 -> 37.81 (1.03x) |
| street | - | 29.3 -> 20.3 (1.44x) | 79.7 -> 76.0 (1.05x) | 534.9 -> 553.6 (0.97x) | 14.1 -> 10.6 (1.33x) | 43.5 -> 42.6 (1.02x) | 30.0 -> 19.7 (1.52x) | 2.13 -> 1.91 (1.12x) |
| drive | 29.9 -> 22.9 (1.31x) | - | 183.3 -> 177.8 (1.03x) | 273.4 -> 320.9 (0.85x) | 14.5 -> 11.2 (1.29x) | 19.5 -> 21.1 (0.92x) | 9.9 -> 9.5 (1.04x) | 1.34 -> 1.47 (0.91x) |
| ref_spawn3 | 36.4 -> 14.2 (2.56x) | 27.0 -> 23.7 (1.14x) | 219.7 -> 205.9 (1.07x) | 297.3 -> 334.4 (0.89x) | 14.4 -> 10.4 (1.38x) | 10.4 -> 10.1 (1.03x) | 9.0 -> 8.9 (1.01x) | 1.89 -> 1.47 (1.29x) |
| ss_race | 79.3 -> 18.0 (4.41x) | 28.3 -> 19.2 (1.47x) | 79.3 -> 65.3 (1.21x) | 174.6 -> 152.2 (1.15x) | 15.4 -> 12.0 (1.28x) | 9.9 -> 9.3 (1.06x) | 8.6 -> 8.7 (0.99x) | 7.95 -> 5.39 (1.47x) |

The replay's total (timers off) is the whole packet loop with a null renderer. TDU drive is slower: over 10 alternating
replays its median is 1.435 ms against 1.395 ms (+3%, ~0.45 ns a packet). Its stream is mostly small type-0 runs
(43,000 of 88,000 packets, median 16 dwords), which lost 0.6-0.9 ns each in the micro-bench. With the asynchronous renderer
that titles use, the same thread hands each draw over 23 ns faster (58.7 vs 79.4 ns, ~1,000 draws a frame in TDU):
about 23 us saved against 4.4 us lost a frame. TDU in game (596c476, small profile + Radeon): 0 errors, the same draws,
median 25.7 vs 25.1 FPS, 10% low 18.9 vs 18.6 (one launch a side). An attempt to drop the dirty summary's store
from each run (the summary computed at the draw instead) left the 4-dword run at 7.08 ns and made the asynchronous draw
13 ns slower, so it was not kept.

## Limit proof

Every handler runs inside the packet loop, whose cost a packet has a floor no handler can go under:

1. **The parse chain.** The next packet's header is at `offset + 1 + count`, and `count` is in the current header: each
   header load depends on the previous one. On Zen 4 that is an L1 load-to-use (4-5 cycles), the count's extract and
   add (1-2 cycles): 6-7 cycles, 1.2-1.4 ns at 5 GHz, a packet, whatever the handler does. A 100x target under
   1.3 ns cannot be met: NOP (4.8 ns), every type-0 run, SET_CONSTANT under ~130 ns, LOAD_ALU_CONSTANT, IM_LOAD and
   DRAW_INDX (all under 130 ns on the captures) are below that line. The loop measured 4.8 ns a NOP; the rest of it
   (the ring's bounds, the depth and diagnostics flags, the opcode's dispatch) is the reader's, shared with every
   packet, and not in these rows.
2. **The payload.** A run of n register words is read, swapped and stored: n x 4 bytes at L1's 64 bytes a cycle for
   loads and stores (32 B with `pshufb` a cycle on 128-bit lanes): SET_CONSTANT 64 (256 B) is 8 cycles, 1.6 ns,
   plus the chain, 2.6 ns; measured 16.8 ns, of which ~12 ns are the reader and the dirty marking shared with a
   4-word run (12.1 ns). The words must reach the register file because draws read it.
3. **LOAD_ALU_CONSTANT** reads guest memory the CPU just wrote (the title's constant buffers): its 64 bytes (16
   dwords) come from L2 or L3, 14-50 cycles a line on Zen 4, not L1; measured 16.6 ns for 16 dwords.
4. **IM_LOAD reloaded** must prove the guest's microcode is unchanged: without a write-watch on shader memory (none
   is generic: the titles write microcode with plain stores) the words are compared. 256 dwords are 1 KB, 16 lines:
   from L2 at 32 B a cycle, 32 cycles + the chain, ~8 ns; measured 40.6 ns because the guest lines are cold in the
   bench (it reloads after other loads) as they are in titles. A 100x target (0.39 ns) would not read the 1 KB.
5. **DRAW_INDX** hands the draw to the renderer thread: a queue slot written and published (release store), the
   registers changed since the last draw copied in (the dirty words), and the slot's line taken back from the
   renderer core: a cache-to-cache transfer on the same CCD is ~50-70 cycles each way, and the slot, the queue index
   and the register runs are at least 3 lines: 150-200 cycles, 30-40 ns. Measured 58.7 ns (79.4 before); with the
   no-op renderer (no hand-off) a draw is 11.8 ns, at the chain's bound plus its registers' stores. A 100x target
   (0.79 ns) is below one cache-line transfer.

## Second round: what the disassembly showed (76fcfa24)

The objects (clang -O2, x86-64 baseline) were read with llvm-objdump, and the timers-off line profile
(`--bench --case X --timers off`, lineprof-off/) gave each line's share. It showed four costs that no bound explains:

- `Next()` (the ring reader) was never inlined: about 70 out-of-line calls in ExecuteType3 and Draw, each spilling
  the reader to memory. It is now forced inline; the object has 0 calls left.
- ExecutePacket pushed 8 registers and spilled xmm6 on every packet, because the type-0 run path (SSE swap) was
  inlined into it. Type-0 runs now have their own frame (ExecuteType0), and ExecutePacket pushes 6 and spills nothing.
- `MarkDirty(first, count)` was out of line. It is now forced inline.
- TakeDirtyBlocks did a memset of the whole 41-word summary (328 B) on every draw. Now it writes only the words its
  result names, which is all its callers read. The register runs then went through a library memcpy; whole-block
  runs (up to 4 blocks) are now copied with fixed 32-byte copies.

Micro-benches, 3138ece code (new2) against 76fcfa24 (new5), lane A, cores 8 and 10, timers off, minimum of 3
runs of 9 passes (new5/mb.*.txt):

| case | new2 | new5 | ratio |
|---|---:|---:|---:|
| NOP (1 dword) | 4.77 | 4.35 | 1.10x |
| type-0 run (4 dwords) | 7.10 | 6.95 | 1.02x |
| type-0 run (16 dwords) | 8.01 | 8.76 | 0.91x |
| type-0 run (64 dwords) | 12.37 | 11.91 | 1.04x |
| SET_CONSTANT (4 dwords) | 12.01 | 9.72 | 1.24x |
| SET_CONSTANT (16 dwords) | 14.93 | 10.47 | 1.43x |
| SET_CONSTANT (64 dwords) | 16.51 | 14.20 | 1.16x |
| LOAD_ALU_CONSTANT (16 dwords) | 16.40 | 12.08 | 1.36x |
| LOAD_ALU_CONSTANT (64 dwords) | 18.75 | 15.57 | 1.20x |
| IM_LOAD (64 dwords, reloaded) | 23.45 | 17.90 | 1.31x |
| IM_LOAD (256 dwords, reloaded) | 39.33 | 35.88 | 1.10x |
| DRAW_INDX_2 auto (no-op renderer) | 9.48 | 9.12 | 1.04x |
| DRAW_INDX DMA (no-op renderer) | 12.14 | 11.60 | 1.05x |
| DRAW_INDX DMA (asynchronous renderer) | 58.75 | 55.19 | 1.06x |
| SET_CONSTANT 16 + DRAW_INDX (asynchronous renderer) | 76.95 | 68.04 | 1.13x |

Title captures, kicks without the timers, minimum of 3 (new5/prof.*.txt):

| capture | new2 ms (timers off, min of 3) | new5 ms (timers off, min of 3) | ratio |
|---|---:|---:|---:|
| cd-city | 38.220 | 33.240 | 1.15x |
| cd-interior | 127.090 | 112.600 | 1.13x |
| drive | 1.370 | 1.270 | 1.08x |
| ref_spawn3 | 1.430 | 1.380 | 1.04x |
| ss_race | 5.220 | 4.560 | 1.14x |
| street | 1.730 | 1.710 | 1.01x |

The model test and the 6 capture digests are unchanged (new5/model.txt, new5/digest.*.txt). type-0 16 is 0.75 ns
slower: it now pays the call into ExecuteType0. type-0 runs of 4 and 64 dwords and every capture are faster.

### Where each ns between the bound and the measurement goes (76fcfa24, Zen 4 at ~5 GHz)

**The dispatch floor every packet pays (NOP, 4.35 ns; bound 1.3 ns).** The 1.3 ns is the serial chain (header
load, byte swap, count, next offset). The other ~3 ns, from the disassembly:
- two function frames: ExecutePacket (6 pushes, 6 pops) and ExecuteType3 (8 and 8). That is 14 stores on Zen 4's 2
  store ports: ~7 cycles, 1.4 ns;
- two indirect jumps (packet type, opcode), predicted in the bench and in titles: ~0.4 ns for their issue slots;
- the opcode counter's read-modify-write, the diagnostics flag, the predication test and the ExecuteIndirect loop's
  `stopping_` load: ~1 ns.
Folding ExecuteType3 into ExecutePacket for the hot opcodes would save one frame (~0.7 ns). That is a third of a
NOP and under 10% of SET_CONSTANT, so it is a follow-up, not a gap to the limit.

**SET_CONSTANT 4 (9.72 ns; bound 2.6 ns).** The dispatch floor above (4.35 ns) plus 5.4 ns of handler:
- the offset word read (inlined now): ~0.3 ns;
- the call into WriteConstantWords and its frame: ~1.2 ns;
- PlainRun, three range tests against the special registers, on the dependency path: ~0.6 ns;
- 4 scalar loads, byte swaps and stores (SSSE3 starts at 32 words): ~1 ns;
- MarkDirty's two read-modify-writes, `dirty_[w]` then `dirty_words_`, chained: ~1.5 ns;
- skip_rest and the return through both frames: ~0.8 ns.
The bound counts only the chain, the payload and one OR. The payload swaps and the dirty marking stay (draws read them); the frames, the call and most of the special-register
check can go (below).
SET_CONSTANT 64 (14.2 ns, bound 6.5) is the same 9.7 ns plus 4.5 ns for 240 more bytes swapped with `pshufb`.

**DRAW_INDX DMA through the asynchronous renderer (55.2 ns; bound 30-40 ns).** The same draw with the no-op renderer
takes 11.6 ns: the parse, StartDraw, the index registers and the virtual call. The async renderer adds 43.6 ns
(timers-off profile shares, lineprof-off/drawasync.prof.txt):
- the queue lines the producer writes were last read by the renderer core, so Reserve, the header store in Publish
  and the first register-run store each wait for a line to come back: ~30-35 ns. This is the bound;
- the dirty-summary walk and run building in SendRegisters: ~4 ns;
- the two Stable() lookups (the 32-entry recent-shader table): ~2.5 ns;
- the DrawPayload stores and Publish's announce test: ~2 ns.
The ~15-25 ns between the measurement and the bound is therefore the 10 ns the parse and draw-call build cost above
the serial chain, plus ~8 ns of producer bookkeeping that tells the renderer what changed. Removing the hand-off
would remove the bound itself: that is the renderer's thread design, not this handler.

### What can still go (follow-up, rows 4 and 7 stay open until it lands)

- SET_CONSTANT: a flat dispatch loop with the reader in registers and the hot opcodes inline (no ExecuteType3
  frame, ~1-1.4 ns); WriteConstantWords inlined (~1 ns); the opcode counter under the diagnostics flag and
  `stopping_` read once an indirect buffer (~0.5 ns); for constant types 0-3, a bank-bounds check instead of PlainRun's
  three ranges (~0.4 ns). What stays: the opcode jump, the payload swaps, the dirty marking (computing it at take time
  moved the cost to the draw: 57 -> 70 ns).
- DRAW_INDX: one Reserve/Publish a draw for the register runs and the payload (~3 ns, on rthread's rewrite of
  async_renderer.cpp); Stable() skipped when the shaders are those of the last draw (~2 ns); a pointer and count for
  immediate indices instead of a std::vector in DrawCall (~2-3 ns, agreed with opt1 first: VulkanRenderer reads it);
  flat dispatch (~1 ns). What stays: the queue lines coming back from the renderer core, the payload stores.

## Full bench

Lane A: cores 8-11 (`--any360_cpu_affinity=0x0F00`) + RTX 5070 Ti, --scale 2, uncapped, 600 frames, alternating
runs (10 a variant on the scenes whose lows moved, 5 on the others); p is Mann-Whitney's. Lane B: the small profile
(cores 0x5000) + Radeon, 5 alternating runs. The checked scenes' "FAIL" is the expected-file checks (made at 240
frames, scale 1), failing the same way on base and new; their probes are 0 wrong on both.


### Lane A

| scene | variant | FPS | median ms | 10% low | 1% low | CPU % | GPU % | MB | checks |
|---|---|---|---|---|---|---|---|---|---|
| city | base (5) | 551.8 | 1.8 | 517.0 | 499.7 | 313.8 | 12.6 | 1066.0 | 0 wrong |
| city | new (5) | 568.9 | 1.7 | 533.9 | 505.9 | 295.7 | 12.9 | 1066.3 | 0 wrong |
| city | delta | +3.1% (p 0.09) | -2.8% (p 0.14) | +3.3% (p 0.09) | +1.3% (p 0.53) | -5.8% (p 0.53) | +2.7% (p 0.04) | +0.0% (p 1.00) | |
| exports | base (5) | 145.1 | 6.8 | 133.9 | 113.0 | 203.8 | 36.7 | 1132.7 | 0 wrong FAIL |
| exports | new (5) | 148.6 | 6.6 | 137.4 | 112.9 | 196.0 | 37.0 | 1133.2 | 0 wrong FAIL |
| exports | delta | +2.4% (p 0.40) | -2.5% (p 0.40) | +2.6% (p 0.40) | -0.1% (p 0.68) | -3.8% (p 0.01) | +1.0% (p 0.83) | +0.0% (p 0.68) | |
| exports-stream | base (5) | 199.8 | 4.8 | 170.8 | 141.3 | 208.3 | 32.6 | 1094.2 | 0 wrong |
| exports-stream | new (5) | 202.5 | 4.8 | 176.4 | 143.0 | 202.3 | 33.3 | 1094.2 | 0 wrong |
| exports-stream | delta | +1.4% (p 0.09) | -0.9% (p 0.21) | +3.3% (p 0.40) | +1.2% (p 0.68) | -2.9% (p 0.30) | +2.1% (p 0.06) | -0.0% (p 0.83) | |
| gpu | base (5) | 382.7 | 2.6 | 365.1 | 298.8 | 364.7 | 18.2 | 1147.0 | 0 wrong FAIL |
| gpu | new (5) | 393.4 | 2.5 | 374.3 | 284.0 | 358.9 | 18.6 | 1146.3 | 0 wrong FAIL |
| gpu | delta | +2.8% (p 0.02) | -3.8% (p 0.02) | +2.5% (p 0.09) | -5.0% (p 0.01) | -1.6% (p 0.40) | +2.6% (p 0.02) | -0.1% (p 0.14) | |
| hdr | base (5) | 522.4 | 1.9 | 487.0 | 453.8 | 307.3 | 30.0 | 1367.3 | 0 wrong |
| hdr | new (5) | 536.5 | 1.9 | 500.4 | 467.5 | 294.8 | 30.6 | 1366.1 | 0 wrong |
| hdr | delta | +2.7% (p 0.04) | -2.4% (p 0.09) | +2.8% (p 0.06) | +3.0% (p 0.53) | -4.1% (p 0.09) | +2.0% (p 0.21) | -0.1% (p 0.14) | |
| jobs | base (5) | 556.6 | 1.8 | 525.5 | 489.9 | 291.9 | 10.9 | 1069.5 | 0 wrong |
| jobs | new (5) | 556.3 | 1.8 | 521.6 | 485.5 | 286.8 | 11.3 | 1069.4 | 0 wrong |
| jobs | delta | -0.1% (p 1.00) | +0.2% (p 1.00) | -0.7% (p 0.68) | -0.9% (p 1.00) | -1.7% (p 0.53) | +2.8% (p 0.40) | -0.0% (p 1.00) | |
| kernel | base (5) | 552.5 | 1.8 | 518.1 | 499.8 | 309.0 | 12.8 | 1060.0 | 0 wrong FAIL |
| kernel | new (5) | 564.5 | 1.8 | 528.7 | 497.4 | 310.3 | 13.2 | 1060.1 | 0 wrong FAIL |
| kernel | delta | +2.2% (p 0.14) | -1.7% (p 0.21) | +2.0% (p 0.21) | -0.5% (p 0.68) | +0.4% (p 1.00) | +3.3% (p 0.01) | +0.0% (p 0.83) | |
| load | base (5) | 565.5 | 1.7 | 529.6 | 515.4 | 312.5 | 13.0 | 1066.0 | 0 wrong |
| load | new (5) | 571.2 | 1.7 | 535.8 | 519.3 | 315.2 | 13.2 | 1065.9 | 0 wrong |
| load | delta | +1.0% (p 0.21) | +0.1% (p 0.68) | +1.2% (p 0.09) | +0.8% (p 0.53) | +0.9% (p 0.83) | +1.3% (p 0.09) | -0.0% (p 0.68) | |
| msaa | base (5) | 367.4 | 2.6 | 332.3 | 228.7 | 284.7 | 31.1 | 1102.9 | 0 wrong |
| msaa | new (5) | 368.7 | 2.6 | 331.5 | 224.8 | 276.9 | 31.1 | 1107.6 | 0 wrong |
| msaa | delta | +0.4% (p 0.68) | -0.9% (p 0.09) | -0.2% (p 0.83) | -1.7% (p 0.68) | -2.7% (p 0.40) | -0.0% (p 1.00) | +0.4% (p 0.30) | |
| records | base (5) | 562.3 | 1.8 | 532.1 | 509.1 | 307.9 | 13.2 | 1066.8 | 0 wrong |
| records | new (5) | 569.7 | 1.7 | 533.1 | 522.9 | 302.3 | 12.9 | 1065.8 | 0 wrong |
| records | delta | +1.3% (p 0.21) | -1.6% (p 0.04) | +0.2% (p 0.83) | +2.7% (p 0.04) | -1.8% (p 0.83) | -2.2% (p 0.04) | -0.1% (p 0.68) | |
| stream | base (5) | 533.8 | 1.9 | 499.0 | 470.5 | 305.4 | 13.4 | 1068.4 | 0 wrong |
| stream | new (5) | 533.1 | 1.9 | 499.1 | 450.4 | 297.7 | 13.6 | 1068.3 | 0 wrong |
| stream | delta | -0.1% (p 0.83) | +0.9% (p 0.83) | +0.0% (p 0.83) | -4.3% (p 1.00) | -2.5% (p 0.40) | +0.8% (p 1.00) | -0.0% (p 0.53) | |
| xdk | base (5) | 542.2 | 1.8 | 509.9 | 480.2 | 308.1 | 12.8 | 1062.2 | 0 wrong FAIL |
| xdk | new (5) | 561.2 | 1.8 | 526.2 | 502.4 | 303.1 | 13.0 | 1061.8 | 0 wrong FAIL |
| xdk | delta | +3.5% (p 0.01) | -2.9% (p 0.02) | +3.2% (p 0.02) | +4.6% (p 0.06) | -1.6% (p 0.21) | +1.3% (p 0.30) | -0.0% (p 0.68) | |
| xma | base (5) | 541.0 | 1.8 | 506.5 | 456.9 | 271.1 | 10.1 | 1072.0 | 0 wrong |
| xma | new (5) | 541.1 | 1.8 | 506.9 | 450.6 | 256.4 | 10.6 | 1072.6 | 0 wrong |
| xma | delta | +0.0% (p 1.00) | +0.5% (p 1.00) | +0.1% (p 1.00) | -1.4% (p 0.83) | -5.4% (p 0.02) | +5.0% (p 0.09) | +0.1% (p 0.53) | |

The gpu scene's 1% low read -5.0% over 5 runs and -3.6% over 10 (single slow runs on either side); over 20 alternating runs a variant (ab-gpu20):


| scene | variant | FPS | median ms | 10% low | 1% low | CPU % | GPU % | MB | checks |
|---|---|---|---|---|---|---|---|---|---|
| gpu | base (20) | 394.5 | 2.5 | 380.2 | 362.9 | 367.2 | 18.0 | 1145.5 | 0 wrong FAIL |
| gpu | new (20) | 401.8 | 2.5 | 386.6 | 370.2 | 366.8 | 18.3 | 1145.6 | 0 wrong FAIL |
| gpu | delta | +1.8% (p 0.00) | -1.9% (p 0.00) | +1.7% (p 0.00) | +2.0% (p 0.06) | -0.1% (p 0.97) | +1.8% (p 0.00) | +0.0% (p 0.69) | |

The FAIL marks are the run checks of exports, gpu, kernel and xdk, whose expected files are for 1x scale and 240 frames (the A/B runs --scale 2, 600 frames): the same on both variants, and 0 wrong data. The checks themselves run in test.ps1 at their own settings.

Lane B (Radeon, cores 0x5000), 13 scenes x 5 runs: [round2/ab/laneB.md](round2/ab/laneB.md). FPS flat on every scene; no 1% low worse once rechecked:

- jobs 1% low -7.0% (5 runs, p 0.21) -> -2.1% over 10 runs (p 0.85): [laneB-jobs10.md](round2/ab/laneB-jobs10.md).
- load 1% low -15.4% (5 runs, p 0.21), then -11.0% over 20 runs (p 0.06), slowest frame +38% (p 0.03): [laneB-load20.md](round2/ab/laneB-load20.md). The producer waited for room in the renderer queue with `sleep_for(50us)`, a whole Windows timer tick; with the queue fuller since the faster command processor, those waits showed as hitches. The producer now sleeps on a condition the worker signals once it has freed the room asked for (full-queue ctest: 60 draws of 2 ms through 512 bytes, 120.2 ms with it, 260.1 ms before).
- 4 variants interleaved on load, 20 runs each: [laneB-load-4way.md](round2/ab/laneB-load-4way.md). 1% low base 165.4, 3138ece +1.6%, 76fcfa24 -0.5%, with the wait fix +0.6% (p 0.37); slowest frame +38% / +49% without the fix, -0.2% with it.
- The fix leaves the hand-off cost unchanged: asynchronous DRAW 55.0-55.9 ns against 55.8-59.7 ([round2/mb-fix](round2/mb-fix/)).

In game: TDU merged build dc0779c7 (with this branch's fix) equal or better than a7aa8445 (steady FPS 26.8 -> 27.2, 1% low 16.5 -> 16.2 noise, CPU 70 -> 68% of a core, 0 errors). Simpsons, same merged build, lane B 1440p: PASS (FPS 19.7 -> 19.6, 1% low 14.4 -> 13.8 within one launch's noise, CPU 29 -> 28%, 2560 -> 2531 MB, 0 errors, images match).

## Follow-ups

- The bench runs with diagnostics on (`g_diagnostics` defaults to true): every packet pays two `rdtsc` (~10 ns, the
  timers-on column). Turning them off outside `--packet-stats` would save more than these handlers' changes on the
  CPU side; it belongs to the bench's owner.
- IM_LOAD_IMMEDIATE (and the records' immediate loads) misses every time: its key is the ring address its words sit
  at, which moves with each load. Keying it by content (a 64-bit multiply-rotate hash of the guest words, then the
  same compare) makes reloads hits: unpinned profile, ns a load, TDU drive 321 -> 130, CoD ref_spawn3 334 -> 148,
  Simpsons street 554 -> 143, Split/Second 152 -> 58, with all four digests identical and the model test at 0
  differences. It is kept for a follow-up push with its own in-game check (out of this one, whose in-game check ran on
  3138ece). The Crackdown city capture was no longer on disk to re-check it.
- IM_LOAD hits still compare the microcode; a generic write-watch on the pages holding loaded shaders would let a hit
  skip the compare (row 9, a later step).
