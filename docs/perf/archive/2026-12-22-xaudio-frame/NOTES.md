# XAudio frame: the I3DL2 process, the XMA submit and the mix ramp's second form

The three XAudio functions in Fable II's profile after its mix and reverb were bound (90 s profile, own time):
82CD7788 3,711 ms, 82CD42B8 791 ms, 82CD8E38 338 ms. Each one is XAudio library code, found in the other titles by
masked fingerprint (`xaudio_bindings.fingerprint`) and by its loads, stores and calls, and given one native with the
build's differences as parameters. On top of libs' I3DL2 rewrite (xaudio-limits-dropped) and Any360 0.1.1120.

## What each function is

- **XAudio I3DL2 process** (Fable II 82CD7788): the per-frame process of an I3DL2 reverb effect. Under XAudio's lock
  (the mix's lock, a build's global), the changes pending are applied and cleared: the wet level (+188, the call
  82CDDB68 with f1 = [+184]), the I3DL2 parameters (+189, 82CDDB80 on this + 52), a reset (+190, 82CDF788); then the
  reverb's frame (XAudio I3DL2 reverb, bound) on the state at the effect plus its virtual base offset
  ([[effect] + 4]), 256 samples, a 144-byte frame. Same logic in SvR 2009 8275F548, Crackdown 82A4F410, Forza 2
  823F1588, The Simpsons Game 82C51D90, TDU 826B39C0, Sonic 82564590, Mirror's Edge 82825B98 and GTA IV 8216E1B0
  (both inline the wet level's step), Burnout Paradise 886A5C30.
- **XAudio XMA submit** (Fable II 82CD42B8): the submit of XAudio's XMA contexts to the decoder. The list at r3 has a
  count (+0), flags (+4) and 96-byte entries (+8). Each entry's buffer is flushed (dcbf); with the flag 0x20000 each
  entry's 48 bytes are copied to its context (entry + 64, both 16-byte aligned), the count and table read again each
  entry; each context is kicked, 1 << (index & 31) to the XMA register 0x7FEA1940 + 4 * (index >> 5), index the
  halfword at entry + 80; the flags 0x30000 are cleared; r3 = 0. Twelve titles, a second copy in Burnout Paradise's
  update module (886B0530). Three stack forms: none; The Simpsons Game keeps its flush loop's locals at r1-16..-4;
  TDU and Sonic spill r3 to r1+20 and the last context to r1-16 (`XAudioXmaSubmitStack`).
- **XAudio mix ramp, form B** (Fable II 82CD8E38, SvR 2009 82760860): the same arithmetic as the native ramp in the
  same order (the gains' running sums, the four vmaddfp a group), other registers left: r3-r8 and v0-v13, v61-v63
  (`XAudioMixRampForm::kB`). Only the mix 82CD8F58 calls it, and the mix is bound in Fable II: 338 ms of own time
  means the mix declines calls in game (sent to port-fable-2).

## Natives

- `xdk::XAudioI3dl2Process` (xaudio_effect.h): the lock (`XAudioMixLock` / `Unlock`, the mix's kernel imports), the
  state's address, then the bound reverb. A change pending (+188..+190) declines before the lock, and again under
  it, to the title's own code: the setters are title-specific and run only on a change. It does not write the three
  pending bytes (they are 0 on the path it takes). The host handler moves r1 by the 144-byte frame around the
  reverb's call so the reverb's frame lands where the title's would.
- `xdk::XAudioXmaSubmit` (xaudio_xma.h): checks first (`XAudioXmaSubmitAccepts`: plain memory, at most 4,096
  entries, no context over the list, the table or the stack slots), then the stack slots, the copies, the register
  writes through `Registers::Store32` (the host's MMIO handler, `MMIOHandler::CheckStore`) and the flags. The leftover
  volatile registers are not written: no caller in the twelve titles reads a volatile GPR, CR or vector register
  after the call (tools/callee_registers.py and a vector scan of every call site).
- `xdk::XAudioMixRamp(..., XAudioMixRampForm)`: the ramp kernels (SSE and AVX2) templated on the form; form B only
  changes the registers left.
- Guest modules: `any360_module_natives` exports "XAudioXmaSubmit" (form kNone), for Burnout's update module and
  Split/Second's DLL (`ANY360_MODULE_XDK_BIND(<address>, XAudioXmaSubmit)`).

## Tests (end to end, through the PowerPC ABI, against each title's recompiled code)

- `xdk_xaudio_xma_builds_tests_<title>_<address>` (13 builds): 4,000 random lists (0-40 entries, copy flag or not,
  contexts anywhere, indexes over the 16 bits); every byte of the work memory (the stack below r1 included), r3 and
  the register writes in order; declined calls write nothing. 0 failing in each.
- `xdk_xaudio_effect_builds_tests_<title>` (9 builds): sequences of frames on the I3DL2 tests' states, the lock free,
  held by the thread, held by another; every byte outside the frame, the lock, the kernel calls in order and the
  flush mode; pending changes declined with no write and no kernel call. 0 failing in each (Mirror's Edge: 216
  frames, 55 changes declined).
- `xdk_xaudio_mix_builds_tests_fable2` / `_svr2009`: the mix (2,900 calls) and form B ramps (2,000, memory and every
  register the form leaves), 0 different (1,888 differ with the split vmaddfp in Fable II, now fused).

## Benchmarks (bench_table.md, LIMITS.md)

Lane B (lot R; lot G was held by Fable's bench), 2026-12-23 02:30:16-02:30:20 (the first run, at 02:15, overlapped
Fable II's in-game bench and was replaced; its numbers were within 3% of these), five runs each, batches of 32 calls (the timer's 100 ns steps),
the full process frame one call a sample. 0 bytes and 0 allocations a call on every row. The CPU% column of the
batched rows is unreliable at these call lengths (0 or over 100 in some runs).

| Native | Title | Recompiled (ns) | Any360 (ns) | Speed |
|---|---|---:|---:|---:|
| XAudio XMA submit (16 entries, copies) | crackdown | 246.9 | 65.6 | 3.76x |
| XAudio XMA submit | fable2 | 262.5 | 68.8 | 3.82x |
| XAudio XMA submit | simpsons (flush locals) | 743.8 | 78.1 | 9.52x |
| XAudio XMA submit | tdu (spills) | 265.6 | 87.5 | 3.04x |
| XAudio I3DL2 process (a frame) | crackdown | 84,200 | 15,200 | 5.54x |
| XAudio I3DL2 process | fable2 | 86,300 | 15,000 | 5.75x |
| XAudio I3DL2 process | mirrorsedge | 87,600 | 15,100 | 5.80x |
| XAudio I3DL2 process alone | crackdown, fable2, mirrorsedge | 46.9 | 15.6 | 3.00x |
| XAudio mix ramp, form B (256 samples) | fable2 | 265.6 | 34.4 | 7.73x |
| XAudio mix ramp, form B | svr2009 | 262.5 | 34.4 | 7.64x |

No row reaches 100x and none can (LIMITS.md: 6.8-98x left by the floors); every native is open against its floor.

## Fixes made on the way

- tools/ppc_model.py drops a title's `HandPatchEnsureWritable<N>(...)` calls (The Simpsons Game's memset 82A3CD80
  calls one; it does nothing, the runtime handles the pages); test in tools/test_ppc_model_index.py.
- The XMA and effect model headers depend on the title's generated sources, as the other model rules do since
  0.1.1120.

## Left open

- Burnout Paradise's I3DL2 process 886A5C30 is not bound: its reverb (886A4538) is not proven against a build, yet
  its port binds that reverb with the default build kA.
- Fable II's mix declines in game (its ramp's own time); the in-game verify of the mix is the next check
  (--any360_xdk_verify).
- Crackdown's 82A4FB20 (a 12-byte state getter), 82A54768 (an atomic counter add under the global lock) and 82A4FCC0
  (= Simpsons 82C40AB0, a rate and buffer check that calls memset): the next step.
