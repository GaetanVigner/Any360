# Backlog, parked: what three in-game profiles left for any360::sys

Parked by the owner's decision (optimization paused, 2026-12-19). Nothing here is measured beyond the profiles
below; each item says what to measure first when optimization resumes.

## The profiles

60 s in game each, the Any360 profiler sampling every 2 ms, frame rate not capped, no verify, CRT natives bound.
Ranked by library family with the profiler's own time per function (a function's own code, host callees apart).

| Title | Any360 | Scene | FPS | CPU | D3D | XAPI | audio | CRT |
|---|---|---|---|---|---|---|---|---|
| Fable II | 0.1.936 | Bowerstone Old Town, walking (Radeon, cores 0xF000) | 9.8-12.8 | 2.06 cores | 39.7% | 1.1% | 1.1% | 0.5% |
| Forza Motorsport 2 | 0.1.938 | Nissan Speedway race, 7 AI cars (mask 0xFF) | 13.5 | 2.48 cores | 57.5% | 0.0% | 0.0% | 0.2% |
| Far Cry 3 | 0.1.938 | open world after New Game (lane A, NVIDIA) | 5.4-7 | 1.53 cores | 14.0% (see below) | 0.1% | 1.2% | 0.4% |

Shares are of the title functions' own time. All three are bound by the GPU side: in Fable II the D3D GPU wait step
takes 26.2 s, in Forza 2 the wait step 30.4 s and D3D_BlockOnFence 10.6 s. Far Cry 3's top function, sub_83657888
(12.1 s, 13% of its title-function time), is the D3D GPU wait step in a newer XDK's form (the same eight db16cyc; its
loop counts on ctr and raises the thread's priority with cctpl / cctpm where the older form keeps a count in
memory). That form is matched nowhere yet, so the table's 14% D3D undercounts it (about 40% with it). The C runtime
and XAPI leave nothing to port: the largest CRT function is 0.18% of a core (Fable II), and the CRT's heavy entries
(memcpy, pow) already run native.

## 1. Critical sections spin while their owner runs

`RtlEnterCriticalSection` (layer/sys/src/threading.cpp) takes a free section with one compare-exchange, and
otherwise loops on `std::this_thread::yield()` until the section is free: it never blocks.

- Far Cry 3: 500 ms of samples in `RtlEnterCriticalSection`, all of them under one D3D runtime caller
  (sub_8366B9F0), against 20 ms in `RtlLeaveCriticalSection` (the largest Leave caller). Uncontended, Enter and
  Leave cost about the same, so the gap is the yield loop: about 0.8% of a core spent waiting for another thread.
- Fable II: 8.6 s in `NtYieldExecution` under sub_82CBD098 (the title's SwitchToThread: one NtYieldExecution, then
  TRUE unless STATUS_NO_YIELD_PERFORMED). Its callers are not read yet: it may be the same family (a title-side
  spin) or a wait on the GPU.
- The 2-core angle: on two cores a yielding waiter keeps one of them busy while the owner may need it, so the loop
  costs the most where cores are fewest. The profiles above ran on 4 or 8 cores.

To measure first: the contention count and hold time of the FC3 section (which section, how often contended, how
long held), and the Fable II callers of sub_82CBD098. A change (spin a bounded number of times, then block on a
waiter count with a host wait) is judged on sys_abi_bench's uncontended Enter / Leave (it must not slow down), on a
contended host test, and in game on the 2-core + Radeon set-up with 1% lows.

## 2. XMA kicks: count them before calling them bound

The XMA decoder runs on the thread that kicks (`XmaDecoder::ContextEnabled` from `XMAEnableContext` or a kick
register write in `AudioKernel::XmaWriteRegister`), FFmpeg decoding inside the call.

- Forza 2: 2.7 s under `XMAEnableContext` (4.5% of a core).
- Far Cry 3: 0.30 s under `XmaWriteRegister` and 0.10 s under `XMAEnableContext`.

Its archived cost is 5.3 us a decoded frame (2026-12-13-xma-ffmpeg-heap). The profiles do not count kicks or frames,
so whether these titles' time is frames x 5.3 us or overhead on the kick path (context lookups, empty kicks, the
loop's own work) is not known. To measure first: kicks, frames decoded and empty kicks a second in each title
(counters on `XmaDecoder::Context::Work`), then time a kick against its frames. Work on the kick path only if time a
kick is well above its frames' decode time.

## 3. The D3D GPU wait step found by its body, parked with the renderer work

Parked on 2026-12-19: binding the step has no effect until a title draws through the Any360 renderer
(`D3dGpuWaitStep` runs the title's own step and sleeps on GPU progress only when `GraphicsBound()`), and Forza 2,
Far Cry 3 and Fable II still draw through the reference. It goes with those titles' move to the Any360 renderer.

Today the step is bound by an address written by hand in four ports (Test Drive Unlimited, The Simpsons Game, Call
of Duty: Black Ops, Mirror's Edge: `db/xdk_seed.json`). Nothing finds it in a new title: Forza 2's sub_82369340 has the
older form's exact body and is not bound, and Far Cry 3's sub_83657888 has a newer form no list names.

The two forms, as the recompilation shows them:
- older (Forza 2 0x82369340, 53 instructions; the four ports above): eight db16cyc, a spin count kept in memory
  (load, add, store, compare), the device's stop flag, the ring's read pointer, the hang check after about five
  seconds;
- newer (Far Cry 3 0x83657888, 56 instructions): the same eight db16cyc and checks, the spin count in ctr (mtctr ...
  bdnz) with the thread's priority lowered and raised around it (cctpl / cctpm), and one more load and compare
  before the hang check.

The work: a recognizer of both forms in the XDK binder (instructions normalized as `tools/xdk_crt.py` does, with the
form's fixed points checked, not one hash), emitting the step's binding the way `any360_bind_xdk_crt` emits the C
runtime's. It replaces the four hand-written addresses, and its tests run on Forza 2's and Far Cry 3's bytes, plus
one byte changed in each fixed point, which must not match. Each title's binding still needs its in-game check on
the Any360 renderer before it is counted.
