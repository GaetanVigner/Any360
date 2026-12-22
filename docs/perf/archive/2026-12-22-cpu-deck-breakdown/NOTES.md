# Where a frame's CPU time goes on a Deck-sized CPU, and the limit of the translated code (2026-12-22)

## Setup

- Lane A (NVIDIA RTX 5070 Ti), the title held on 4 cores / 8 threads (`--any360_cpu_affinity=0xFF`, physical cores
  0-3 of the Zen 4 X3D host): the Steam Deck's core count, not its speed (the Deck's Zen 2 at 3.5 GHz is roughly 2x
  slower a core). Uncapped (`--any360_gpu_vblank_hz=1000`, immediate present), gameplay windows only, 40 s sampled.
- `tools/cpu_profile.ps1 -Raw -RawOnly` (new: raw samples, thread cycles and the first exe return address of every
  sample outside the exe, written before the symbols load), then `scripts/analyze.py` (shares) and
  `scripts/insn_split.py` (the translated code by host instruction). `scripts/deck_profile.ps1` is the launcher.
  The scripts point at this machine's folders.
- Builds: Crackdown 0.1.810 (city, `--any360_gpu=true`, launcher and intro skipped), Mirror's Edge build-rel-0865
  (route2 replay), The Simpsons Game 0.1.968 (Any360 route, uncapped), Split/Second 0.1.871 (race replay). Older
  than main (0.1.993): the shares are the method's, not today's exact numbers.
- Lane B (Radeon iGPU) was dropped for this: GPU-bound (ME 26-36 FPS at GPU 100%), its iGPU about 3x weaker than
  the Deck's and its CPU about 2x faster, so not Deck-shaped.

## Shares of the process's CPU time (all threads)

The profiler puts the cycles a thread used since its previous sample on the instruction where it finds it. A thread
found parked in a blocking wait (`ZwWaitForAlertByThreadId`, `ZwWaitFor*Object*`) carries the work it did before
parking: the raw "(c) waits" share (35-56%) is mostly that work. The table gives the parked cycles back to each
thread's own work, in its proportions. Spin waits (`ZwDelayExecution`: Sleep(0) and short delays, yields) are CPU
really burned waiting and stay in (c).

| Share | Crackdown (121 FPS) | Mirror's Edge (94 FPS) | Simpsons (475 FPS) |
|---|---|---|---|
| (a) translated title code (game, middleware, XDK libraries but D3D) | 31.5% 8.55 ms/f | 39.3% 11.08 ms/f | 34.5% 1.74 ms/f |
| (r) renderer + GPU driver | 33.9% 9.21 ms/f | 25.3% 7.12 ms/f | 26.1% 1.31 ms/f |
| (d) host (ReXGlue runtime, Any360 sys/host, CRT, ntdll) | 19.1% 5.18 ms/f | 16.4% 4.62 ms/f | 19.8% 0.99 ms/f |
| (c) spin waits (Sleep(0), yields) | 1.2% 0.32 ms/f | 9.7% 2.73 ms/f | 12.6% 0.63 ms/f |
| (b2) command processor | 10.0% 2.72 ms/f | 3.7% 1.05 ms/f | 2.9% 0.15 ms/f |
| (b1) D3D runtime (recompiled + Any360 natives) | 3.9% 1.07 ms/f | 5.3% 1.49 ms/f | 3.9% 0.20 ms/f |
| (c) blocking waits of threads never seen running | 0.3% | 0.3% | 0.2% |

ms/f: CPU ms a frame summed over threads. The frame is held by one thread: Crackdown the renderer's (85% busy, 58% of
it renderer), Mirror's Edge the game's main worker (77% busy, 78% title code), Simpsons the guest main thread (72%).
Mirror's Edge's guest thread 8 spends 27-38% of each second in zero delays (0.4-1.1 M calls a second; the pacer's
`0 slept`, idle back-off about 2 s in 10 s): on a 4-core / 8-thread machine that is a hardware thread spinning.
The Mirror's Edge row comes from a minimized run of build 0865 (before 0.1.956's timer fix); its rerun is pending.

Split/Second 0.1.871 is not in the table. In the race its command processor holds 32-100 ms a frame in one
WAIT_REG_MEM (`memory 1FC9A222 func 5`, greater or equal, the reference one more each frame, released by a CPU
write, no queued write), while its main thread loops in the D3D runtime's BlockOnFence (`sub_888E5A18` around the
GPU wait step `sub_888E0A70`, 68% of its time) on the fence word at device+10896. Unexplained so far: holds of
90-100 ms do not fit a 60 Hz counter, and the run did not check what writes the counter. Its first run, minimized,
also met the 15.6 ms timer of builds before 0.1.956 (`looks from 16 to 16 ms apart`, holds of 17/31/35 ms).

## The translated code, by host instruction (`*-p.insn.txt`)

Every sampled address in the exe's guest functions (PDB names), classed by its x86 instruction and by the one before
it (sampling skid: a load's latency lands on the next instruction, which in translated code is its bswap). ctx = the
function's most used base register with a displacement under 0x1000.

| Class | Mirror's Edge (-msse4.1) at / before | Simpsons (x86-64-v3) at / before |
|---|---|---|
| guest access (base + index load/store) | 6.2 / 44.5 | 6.7 / 34.1 |
| bswap | 27.6 / 4.0 | 20.1 / 5.6 |
| window check (0xE0000000 compare) | 1.4 / 0.7 | 1.4 / 0.9 |
| ctx load/store | 17.6 / 17.5 | 19.5 / 19.7 |
| integer ALU | 29.3 / 20.0 | 36.7 / 26.4 |
| vector / float | 7.4 / 7.1 | 5.2 / 5.7 |
| other memory | 8.0 / 4.8 | 7.4 / 6.0 |
| call / ret / jmp | 2.1 / 0.8 | 2.8 / 1.1 |

Inlined rex::ppc and simde code, apart (share of guest code + it): `CRRegister::compare` 10.0% / 12.2% (the CR
field bytes written to the context after a compare), simde 3.5% / 4.5%, `FPSCRRegister::disableFlushMode` 0.6% /
1.2%.

## What the translation could still gain (attributed shares, not a bound)

- Guest memory: 35-48% of the translated code's samples sit on the loads and stores of the game's own data (the load
  plus its bswap; the bswap carries the load's latency, the window check is 1-2%).
- Register file in memory: ctx loads/stores 18-20% plus the CR bytes 10-12%, about 30% of the samples.
- These are sample shares by instruction, not a ceiling. A ctx round trip also lengthens the dependency chain
  (store-to-load forwarding latency lands on the ALU instruction that waits for it), and the volatile guest loads
  keep the compiler from merging or moving loads. An earlier step measured about 3.2x on the XAudio reverb with the
  register context in host registers. So the gain from keeping registers in locals is not bounded by 1 / (1 - 0.30);
  it has to be measured.
- ReXGlue already has the options (`cr_as_local`, `ctr_as_local`, `xer_as_local`, `reserved_as_local`,
  `non_argument_as_local`, `non_volatile_as_local` in a title's codegen TOML, all off by default) and no title turns
  them on. That experiment (generated into scratch, compared on memory and ABI-live state, then an in-game A/B on
  Mirror's Edge, whose frame thread is 78% title code) is the next step for this share.
- 100x on the translated title code stays out of reach: the guest memory work alone is a third of it.
- fma: Mirror's Edge's hottest function calls the C runtime's `fma` 54 times (and `sqrt` 7), but ucrtbase is 0.3% of
  its cycles. Only The Simpsons Game builds its title code for x86-64-v3; Mirror's Edge, Split/Second, Crackdown and
  TDU still use -msse4.1 (owners told).

## Next levers, by share

1. Renderer + driver (25-34%, the frame's thread in Crackdown): gpu-opt-drawpath, owner of the per-draw cost, is on
   Draw, MarkWritten, GroupNewer, the system constants, the async renderer and the command processor's dispatch.
2. Register file in memory (~30% of the title code's samples): the `*_as_local` codegen options, with the CPU handler.
3. Spin waits (10-13% in Mirror's Edge and Simpsons): the guest's Sleep(0) loops.
4. Host (16-20%): diffuse; its largest items (VCRUNTIME memmove/memset, std::fill_n) are called from the renderer.
4. The GPU wait step bound generically (`tools/xdk_crt.py`, same step: less CPU burned waiting, not frame time).
