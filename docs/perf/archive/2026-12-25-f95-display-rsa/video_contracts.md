# Vd* / XGetVideoMode contracts, from the titles' own PowerPC

Source: the recompiled titles' generated code (the PowerPC instructions are the `//` comments). No emulator source used.
Line numbers point at the `__imp__X(ctx, base);` line (or the instruction comment named).

Path prefixes:

- CD = `F:/Crackdown/crackdown-any360-sys/generated/default/crackdown_recomp.N.cpp`
- G4 = `F:/GTA4/GTA4Rewrite/generated/default/gta4_recomp.N.cpp`
- F2 = `F:/Fable2/Fable2Rewrite/generated/default/fable2_recomp.N.cpp`
- TDU = `F:/TDU/TDURewrite/generated/default/tdu_recomp.N.cpp`
- NFS = `F:/NFSMW/NFSMostWantedRewrite/generated/default/nfsmw_recomp.N.cpp` (older XDK than the others, inferred from code shape: it gates EDRAM init on the ASIC ID)
- COD = `F:/COD BO/CoDBoRewrite/generated/default/codbo_recomp.N.cpp`
- SVR = `F:/WWE SmackDown vs. Raw 2009/SvR2009Rewrite/generated/default/svr2009_recomp.N.cpp`

Written as `CD.168:19691` = crackdown_recomp.168.cpp line 19691.

Any360 answers compared: `F:/Any360/any360-fn-f95/layer/sys/src/video.cpp`, `src/graphics.cpp` (PersistDisplay),
`ppc/exports.cpp` lines 74-120 and 958/996/997.

Almost every call site is in the XDK D3D runtime linked into each title: device creation, the device reset / display-mode path,
the scaler set-up and gamma ramp code. The D3D code is the same in all 7 titles. Only the device-struct offsets change, plus
two older-XDK differences (TDU and NFS, noted below). The XGetVideoMode calls are in title code.

---

## 1. VdQueryVideoMode (X_VIDEO_MODE, 0x30 bytes)

Call sites (all D3D):

| site | buffer | fields read afterwards |
|---|---|---|
| CD.112:19384, G4.130:33476, F2.70:21546, COD.78:26518, SVR.47:8431, TDU.5:10486, NFS.113:22986 (device init) | r3 = r1+80 | lwz +0x0 width, lwz +0x4 height, lfs +0x14 refresh (not read by TDU/NFS) |
| CD.106:19338, G4.143:31097, F2.278:20744, TDU.27:11035, NFS.93:22454, COD.65:23498, SVR.13:8416 (scaler/present-rect set-up) | r3 = r1+112 | lwz +0x8 interlaced, lwz +0x1C |
| F2.175:21130, SVR.30:8684 (r3 = device+21704), COD.36:25697 (r3 = device+21920) | cached in the device | device copy is read later: +0x0, +0x4, +0xC (F2.233:21893-21899, F2.44:21453; SVR.6:8839-8845, SVR dev+21704/21708/21716; CoD dev+21920/21924/21932). In SvR, +0xC chooses between two pairs of aspect constants in the scaler code (SVR.6:8880-8895) |

What the D3D code does with them:

- Device init (CD.112:19385-19410): width -> dev[21164] and dev[21172], height -> dev[21168],
  `fctidz(refresh + const)` -> dev[21176] (the refresh rate rounded to an integer).
  The older XDK (TDU.5:10487-10499, NFS.113:22987-22999) also stores D3DPRESENT_PARAMETERS+0x44 (FrontBufferColorSpace) next to them.
- Scaler set-up (CD.106:19339-19349): `r10 = (interlaced != 0) + 1`, a vertical factor of 2 for interlaced.
  At CD.106:19564-19596 (same in G4.143:31349) it computes `lwz r9,+0x1C; twllei r9,0; r10 = *(u32*)*(0x82000808); r11 = r10 / r9`,
  then `r25 = min(2*r11, 10)`. **`twllei r9,0` traps when +0x1C is 0**, so the field must be non-zero.
  The import variable at 0x82000808 (CD; 0x820007C0 in G4) is probably VdGpuClockInMHz (500), which makes +0x1C a pixel clock in MHz.
  0x4A = 74 is the 720p/1080i pixel clock (74.25 MHz); 500/74*2 = 12, clamped to 10.
  **Unverified:** the variable's name is inferred. Its address is not adjacent to VdGlobalDevice (0x82000798) or to the likely VdHSIOCalibrationLock (0x82000818),
  and the import table was not read. Any360 exports VdGpuClockInMHz = 500 (src/variables.cpp:162).
- **XDK difference:** CD (CD.106:19570-19588), TDU (TDU.27:11269-11283) and NFS (NFS.93:22698-22712) also convert `clock / [+0x1C]` to float and
  compare it with the product of the two scale ratios; `blt` returns 0, so the scaler/present set-up fails. G4, F2, CoD and SvR have no such test.
  With 500 / 0x4A = 6 the test passes for ordinary scale ratios. It depends on both +0x1C and the 0x82000808 variable.
- Fields no D3D site reads from the stack buffer: +0x10, +0x18, +0x20..+0x2F. The cached-copy XDKs (F2/CoD/SvR) do read +0xC.
  The title code reads +0xC/+0x10/+0x18 through XGetVideoMode. The buffer address is never passed on to another function or taken at an inner offset
  (checked: no `addi rN,r1,<inside buffer>` at any site).

Any360 (video.cpp:26-42): {w, h, 0, w*3>=h*4, w>=1280||h>=720, refresh, 1, 0x4A, 1, 0,0,0}.
**OK for every field read.** +0x1C = 0x4A is non-zero, so no trap. One latent issue: the widescreen test `w*3 >= h*4` is true for 4:3 (640x480)
as well, so a 4:3 mode would be reported as widescreen (see VdQueryVideoFlags). It does not matter at the 1280x720 default.

## 2. XGetVideoMode (same X_VIDEO_MODE; title code)

| site | fields read | use |
|---|---|---|
| CD.61:26644, CD.100:27421 | +0x4, +0x8 | `if h==1080 && interlaced` -> 1920x1080; `else if h==720 && !interlaced` -> 1280x720; `else` -> 640x480 (CD.61:26645-26721, CD.100:27422-27493) |
| CD.106:16701, CD.158:14624, CD.166:15375 | +0xC | widescreen -> picks one of two aspect floats |
| CD.130:6512 | +0x14 | refresh + const -> int |
| G4.43:26533 | +0x0, +0x4 | `min(w,1280)`, `min(h,720)` (G4.43:26588-26615) |
| G4.45:26120 | +0x10 | returns `hidef != 0` |
| G4.68:26610 | +0xC | returns `widescreen != 0` |
| F2.137:20515 (r3 = caller struct) | +0xC | if 0, sets a 4:3 flag bit |
| F2.218:17618 | +0x14 | refresh -> int |
| F2.73:28728 | +0xC | -> float 0/1 |
| TDU.84:32318 | +0x4, +0xC, +0x14, +0x18 | `h >= 720` -> HD byte; refresh > const ? 60 : 50 Hz; switch on standard (1, 2, ...) |
| TDU.87:15681 | – | wrapper that fills a caller struct, returns 1 |
| NFS.35:15731 | +0xC, +0x0 | `widescreen && w >= 1280` -> 1280x720 mode |
| NFS.80:28194 | +0xC | aspect float |
| COD.58:29317 | +0x10, +0xC, +0x14, +0x18 | hidef byte, widescreen byte, refresh float, `standard == 3` (PAL) flag |
| SVR.14:21013 | +0x18, +0x4, +0x8, +0x10, +0x0, +0xC | `standard==3 && h==576 && interlaced` -> PAL path |
| SVR.4:17551 | +0xC, +0x10, +0x8, +0x4, +0x18 | `interlaced && h>=1080` -> 1080i class; `h>=720` -> 720 class; `standard==3 && h==576` -> PAL |
| SVR.96:17384 | +0x0, +0x4 | sizes |

Expected values: width, height, interlaced, widescreen, hidef, refresh, standard (1 = NTSC-M, 2 = NTSC-J, 3 = PAL are the values tested).
+0x1C/+0x20 are not read by the title code.

Any360: matches at 1280x720p60 NTSC. **Flag:** Crackdown's title code takes 1080 lines only when interlaced. If VideoSettings is ever
set to 1920x1080 (Any360 always reports interlaced = 0), Crackdown falls back to 640x480 (CD.61:26649/26655 -> loc_8292FE0C).
SvR treats 1080 progressive as the 720 class. To report 1080, report it as 1080i (+0x8 = 1), or keep 720p.

## 3. VdQueryVideoFlags

Sites: CD.146:20197, G4.124:34665, F2.21:21658, TDU.64:10744, NFS.65:22353, COD.59:26148, SVR.85:8604. No arguments.
Only **bit 0** is read: `clrlwi. r11,r3,31` (CD.146:20198). In the scaler set-up, if the device flag dev[13212]&1 or flags bit 0 (widescreen) is set,
the output height is the display height dev[21168]. Otherwise height = outWidth*srcH/srcW, clamped to the display height (CD.146:20176-20214).
Bits 1 and 2 are never read.

Any360: bit0 = `w*3 >= h*4`. Correct at 1280x720 (widescreen). Wrong for a 4:3 mode (640x480 would give 1), as in §1.
Suggest `w*9 >= h*16` (or any test that excludes 4:3).

## 4. VdGetCurrentDisplayInformation (X_DISPLAY_INFO, 0x58 bytes)

Fields read, per site (r3 = stack buffer):

| site | reads |
|---|---|
| CD.168:19696, G4.34:34010, F2.189:21846, COD.52:25687, SVR.25:8252 (right after VdSetDisplayMode) | lhz +0x48 -> dev[21164], lhz +0x4A -> dev[21168], lhz +0x56 -> dev[21172] |
| TDU.31:11174, NFS.8:22845 (older XDK, same place) | same three, **plus lbz +0x4** -> dev[19976] / dev[20448] |
| CD.62:19615, G4.61:33432, F2.6:21643, COD.24:26394, SVR.50:8984 (GPU-capture file header, see below) | lhz +0x48, lhz +0x4A -> header fields, **lbz +0x5**, and **the 56-byte block +0x08..+0x3F is memcpy'd** (`addi r4,r1,104` = info+8, then sub_82ABDF90 = memcpy with 56 bytes, CD.62:19729-19745; same at G4.61:33603, F2.6:21815, TDU.62:10724, COD.24:26566, SVR.50:9156) |
| TDU.62:10645 (older form of the same) | lbz +0x5, **lfs +0x4C** (refresh float, stored where newer XDKs store KeQueryPerformanceFrequency), lhz +0x48, +0x4A |
| CD.85:19906, G4.60:33726, F2.182:21390, COD.51:26853, SVR.38:9049 | lbz +0x5 only |

**Which code the +0x5 / scaler-block reads belong to.** The rows marked "GPU-capture" are in what looks like the XDK D3D GPU-capture (PIX-style) recorder,
not the rendering path:

- CD.85 (sub_826CC5F8) calls ObCreateSymbolicLink and sprintf, then VdGetCurrentDisplayInformation.
- CD.62 (sub_826CC9A0) builds a header at r1+192: magic 0x53A722B4/0x53A722B5, display w/h, KeQueryPerformanceFrequency (refresh float in TDU),
  the scaler block and a converted gamma ramp. It hands the header to sub_82743F30, which calls NtWriteFile (CD.62:19783-19787), then calls ObDeleteSymbolicLink (CD.62:19879).
  G4.61 (sub_829E2E78) has the same shape.

These paths run only when a GPU capture is taken. The rendering gamma path (VdGetCurrentDisplayGamma, §5) always converts the title's 256-entry ramp
(CD.76:20627-20680) and does not read +0x5.

Meaning, from the code:

- +0x48/+0x4A = display width/height. The device stores them in the same slots that VdQueryVideoMode width/height fill at init.
  +0x56 goes to the slot that init fills with the mode *width* (CD.112:19406), so +0x56 = display width again. These three are the rendering-relevant reads.
- **+0x5 (byte) = gamma-ramp format, in the capture header only.** `== 1` -> PWL form (128 entries x 3 channels, G4 sub_829DB960 at G4.61:33580). Anything else ->
  256-entry 10-bit form (sub_829DB8C8, G4.61:33586). It also sets bit 0x80 of capture-object byte 600 (CD.85:19907-19933, G4.60:33727-33749) and OR-s 4 into a header flag (G4.61:33576).
  *Hypothesis (not shown by the code):* +0x4 echoes VdSetDisplayMode bits 28-29 (see next point), so +0x5 may likewise reflect bit 27 (10-bit 2_10_10_10 front buffer),
  where the hardware would use PWL gamma. If so, a console reports 1 for 10-bit front buffers and Any360 reports 0. The only consequence found is the capture header's gamma form.
- **+0x4 (byte) = current front-buffer colour space.** At init the older-XDK titles (TDU, NFS) store D3DPRESENT_PARAMETERS+0x44 (FrontBufferColorSpace) in the same
  device slot (TDU.5:10497-10499), then overwrite it with display-info +0x4 after VdSetDisplayMode (TDU.31:11181-11189, NFS.8:22852-22860).
  No reader of that slot was found (`grep ',19976(r'` in TDU: two stores only).
- +0x4C (float) = refresh rate. TDU only, into the capture header.
- +0x08..+0x3F (scaler block): **copied as a 56-byte block into the capture header** when the capture object's flag bit 5 (0x04000000 of dword 596) is clear.
  Otherwise the device's own copy at dev+13348 is used. No field-level read elsewhere.
- No direct read found at any site: +0x0..+0x3, +0x6..+0x7, overscan +0x40..+0x47, +0x4E..+0x55.

Any360 (video.cpp:52-73): +0x48/+0x4A = w/h, +0x56 = w, +0x4C = refresh: **match**.

- +0x4 = 0 equals the console value only for FrontBufferColorSpace = 0 (RGB). Harmless: no reader.
- +0x5 = 0 and the invented scaler block reach only a GPU-capture file header.
- Low risk overall; relevant only if the Any360 GPU capture/replay path consumes those headers.

## 5. VdGetCurrentDisplayGamma

Sites: CD.76:20438, CD.95:18132, G4.47:32912, F2.267:20305, TDU.117:10928, TDU.66:11012, NFS.38:22464, NFS.4:22449, COD.41:25405, SVR.21:8698.
Args: r3 = &u32 type, r4 = &float power (CD: r3 = r1+88, r4 = r1+80; NFS: r3 = r1+84, r4 = r1+88). Return value ignored.

Use (CD.76:20509-20562, the same in all titles): `switch(type)`:

- **1** -> curve A (sub_826C4D30): linear segment + power, comparison `x > t`. This is the sRGB form.
- **3** -> `pow(x, power)` or `pow(x, 1/power)` depending on direction. **Only type 3 uses the power float.**
- **2 and any other value** -> curve B (sub_826C4DE0): linear + power, comparison `x >= t`. This is the BT.709 form.

The curve identities are inferred from the comparison form; the float constants sit in .rdata and were not read (the title image was not examined).
The newer XDK (G4/F2/COD/SVR, G4.47:32915-32948) caches (type, power) per direction and rebuilds the 1024-entry table only when either one changes.
The output is a 1024-entry 10-bit table, clamped 0..1023 (CD.76:20599-20625).

Any360: type 2, power 2.2222 -> the BT.709-style curve B. A valid console answer. The power is unused for type 2.

## 6. VdSetDisplayMode

Sites: CD.168:19691, G4.34:34004, F2.189:21840, TDU.31:11168, NFS.8:22839, COD.52:25681, SVR.25:8246. **Return value ignored at every site.**
The next instruction sets r3 for VdGetCurrentDisplayInformation.

Arg r3, built at CD.168:19627-19643 / G4.34:33970-33999:

- bit 30 (0x40000000) always set;
- bits 28-29 = (PresentParams+0x44 FrontBufferColorSpace) << 28;
- bit 27 (0x08000000) when the front-buffer format low 6 bits is 7 or 54 (2_10_10_10 formats);
- bit 1 (0x2) when the back buffer is 720x480 or 720x576.

Any360 returns 0 and ignores the arg: fine. Ideally display-info +0x4 would echo bits 28-29.

## 7. VdEnableDisableClockGating

Sites: CD.170:21189, CD.37:20007, CD.37:20221, G4.110:34184, F2.105:22121, F2.105:22251, TDU.81:9908, NFS.109:21668, NFS.109:22224, COD.39:26447,
SVR.17:8597. Arg r3 = 0 (`li r3,0`) or `!r30` (`cntlzw; rlwinm 27,31,31`). The command buffer is kicked first (sub_826BB7D8).
**Return value ignored everywhere.** Any360 returns 0: fine.

## 8. VdGetGraphicsAsicID: called by NFS only

Not called by Crackdown, GTA4, Fable2, TDU, CoD BO or SvR2009. Their XDKs call the retrain path unconditionally.

NFS sites (no arguments):

- NFS.28:22768 (device init): `if (id >= 0x10)` -> retrain function sub_825A9578(dev, 1, 1) + sub_8258AA80; **else -> VdInitializeEDRAM()**.
- NFS.91:22441: `if (id >= 0x10)` -> sub_825A9578(dev, 2, 0) + sub_8258AA80.
- NFS.46:21580: `if (id < 0x11)` -> an extra command-buffer kick (sub_825978E0) before copying state.
- NFS.117:22048: `if (id == 0x11)` -> one PM4 sequence; otherwise a different PM4 sequence. Both start with reg 0x2208 = 6 and 0x2001 = 0.
  The 0x11 branch loops over the resolve surfaces; the other branch calls sub_82599EA0 first (NFS.117:22049-22346).
- NFS.113:22553: result ignored. NFS.99:22308: tail-call wrapper sub_8258E458 with no direct callers.

What this shows about the console: NFS's XDK (older, inferred from code shape) knows three classes, < 0x10 (uses VdInitializeEDRAM), 0x10, and exactly 0x11.
Any360's 0x11 takes the retrain path and the `== 0x11` PM4 branch. That is a valid console answer (0x11 is a revision the XDK tests for by equality).
Later revisions, if they report something else >= 0x12, would take NFS's non-0x11 branch. That cannot be decided from the code.

## 9. VdInitializeEDRAM: NFS only, unreachable with Any360's ASIC ID

Only call: NFS.28:22794, taken when ASIC ID < 0x10. No arguments are set up (r3 holds a leftover value). The return value is ignored, and execution
continues straight into the VdIsHSIOTrainingSucceeded check. No retry. Not called by any other title searched.
Any360 returns 0 (exports.cpp:118): irrelevant, because ID 0x11 skips the call.

## 10. VdRetrainEDRAM / VdRetrainEDRAMWorker

One D3D function per title: CD sub_826CD6F0 (CD.131:18443), G4 sub_829E19E8, F2 sub_82BA8630, TDU sub_82689698, NFS sub_825A9578, COD sub_824BF380,
SVR sub_82268BF8. The body is identical in all (CD.131:18461-18572, NFS.119:22579-22690):

```
KeEnterCriticalRegion; RtlEnterCriticalSection(*(0x82000818))     // probably VdHSIOCalibrationLock
if (arg_r5) VdRetrainEDRAMWorker(0);                              // result ignored
ptr = 0; cnt = 0;
r = VdRetrainEDRAM(arg_r4, &ptr, 4096, &cnt, stackbuf, 2048);    // r3=mode r4=&ptr r5=4096 r6=&cnt r7=2KB stack buf r8=2048
while (r != 0) {                                                  // non-zero = "give me command-buffer space"
    if (first time && !arg_r5) kick();                            // sub_826BB7D8
    ptr = ReserveCmdSpace(dev, 4096) + 4;                        // first free dword
    r = VdRetrainEDRAM(arg_r4, &ptr, 4096, &cnt, stackbuf, 2048);
    dev->write_ptr = ptr - 4;                                     // the kernel advances ptr over what it wrote
    kick();
}
RtlLeaveCriticalSection; KeLeaveCriticalRegion; return 1;
```

`cnt` is never read by the caller. Callers (mode r4, worker-flag r5):

- (1, 1) at device creation: CD.164:19376, G4.53:32315, F2.65:21243, TDU.8:10132, NFS.28:22781, COD.20:26027, SVR.87:5803.
- (0, 0) in the reset / display-mode path: CD.168:20089, G4.12:33336, F2.189:22268, TDU.70:10898, NFS.25:22632, COD.46:26946, SVR.62:9167.
- (2, 0): TDU.1:10632 (sub_82689780), NFS.91:22454.

Contract: return 0 = done. Non-zero = "call me again with a 4096-byte command-buffer window". If more is written, the kernel must advance `*r4` by the bytes written.

Any360: both return 0, so no loop. That is the "nothing to emit" answer and safe. If a non-zero were ever returned, Any360 would also have to write
PM4 and advance *r4, or the title would loop forever (it loops until 0).

## 11. VdIsHSIOTrainingSucceeded

Sites: CD.164:19394, G4.53:32333, F2.65:21261, TDU.8:10150, NFS.28:22806, COD.20:26045, SVR.87:5821. No arguments.
Called once, right after the (1, 1) retrain at device creation, guarded by a global "failed" flag. **No loop, no retry.**

- `if (!failed_flag) failed_flag = (VdIsHSIOTrainingSucceeded() == 0);` (`cntlzw; rlwinm 27,31,31`).
- CD/G4/TDU/NFS: if failed (now or before) -> sub_826C88B0 = `_vsnprintf` + DbgPrint of a message, nothing else (CD.164:19404-19411).
- F2/COD/SVR (newer XDK): only stores the flag. D3D tests it later and, when it is set, switches to a different path:
  F2.101:834-869 calls sub_82242628 and sets dev-byte 10941 bit 2; F2.189:22046-22083 also reads it.

Any360 returns 1 (success): the normal console path. Correct.

## 12. VdPersistDisplay

Two uses, with different arguments:

**a) D3D reset / display-mode path:** CD.168:20061, G4.12:33308, F2.189:22238, TDU.70:10862, NFS.25:22596, COD.46:26916, SVR.62:9137.

- r3 = a 12-byte stack block **zeroed** (`std r21,0; stw r21,8`, with r21 = 0, CD.168:20053-20055).
- r4 = &out (CD r1+160, F2 r1+128, TDU/NFS r1+136).
- After the call: `if (r3 != 0) MmFreePhysicalMemory(1, out);` (CD.168:20062-20072). The 12-byte block is never read back.
- Just before the call it writes PM4 type-3 op 0x21 (REG_RMW) reg 0x1E4E, AND ~1.

**b) D3DDevice_PersistDisplay (title-callable API), present in COD.43:35960 and SVR.59:27616 (sub_825A3CD0):**

- Checks the front-buffer texture size against 0x398000; if larger it returns 0x80070057.
- Allocates a **fixed 0x398000 bytes** (the same r4 serves the compare and the call): `MmAllocatePhysicalMemoryEx(1, 0x398000, 0x404, 0, 0x7FFFFFFF, 4096)` (SVR.59:27404-27451).
- Resolves the front buffer into that copy.
- Then calls `VdPersistDisplay(&{u32 addr, u16 width, u16 height, u32 format 0x28280106 or 0x28280136}, NULL)`.
  r4 = 0 (`li r4,0`). The return value is ignored and the function returns 0 (SVR.59:27596-27617).

So the console contract is: the kernel keeps the block it was given (the persisted image). A later `VdPersistDisplay(zero block, &out)` hands back the
buffer persisted earlier in `*out` and returns non-zero, and the title frees it with MmFreePhysicalMemory(1, ...), the same type it allocated with.
When nothing was persisted the console presumably returns 0 (this is inferred: with no persisted buffer it has nothing to return).

Any360 (graphics.cpp:47-50): ignores r3, **always allocates a new 64-byte block into *r4 and returns 1**.

- Path (a): the title frees a block Any360 just allocated. Self-consistent, but it is a new allocation plus a free on every reset.
- **Mismatch (inferred contract):** in titles that call D3DDevice_PersistDisplay (CoD BO and SvR 2009 link it), the 0x398000-byte front-buffer copy the title
  allocated is never handed back, so it is never freed. This happens only when a title persists the display and then runs through a later device reset/re-init.
- Console-faithful version: remember r3's block (when non-zero/non-empty), and on the next call return the previously remembered address in *r4 and 1
  (0 with *r4 untouched if none). Do not allocate.

## 13. VdQuerySystemCommandBuffer / VdSetSystemCommandBuffer

**Not called by Crackdown, GTA4, Fable2, CoD BO or SvR2009** (no import calls).

- TDU and NFS (older XDK) link a D3D wrapper for each, but **neither wrapper has a direct caller**. They are only in the function table (tdu_init.cpp:23424/23458);
  no `bl` reaches them, and no address formation either: TDU `lis -32152` + `addi 5424/12760` has no match (the four `addi …,5424` hits, TDU.116:24495, TDU.121:34392,
  TDU.46:34186 and TDU.5:26919, all use other bases), and NFS `addi …,32600/32296` has one hit, NFS.14:13301, with base 0x82080000.
  So there is no static caller. They are dead linked code or reached only through a pointer stored in data.
- Query: TDU.47:10557 / NFS.96:22302, `sub_82681530: li r3,0; b __imp__VdQuerySystemCommandBuffer`. r3 = 0; r4/r5 are passed through from the
  wrapper's caller; the kernel's r3 is returned unchanged.
- Set: TDU.118:10899 / NFS.87:22465. r3 = &stack block of **0x94 bytes** (stw 0 at +0, memset 144 at +4):
  +0x0/+0x4 from texture+116 -> +8/+12; +0x8 = base & ~0xFFF; +0xC = format & 0x3F; +0x10 arg; +0x14/+0x18 width/height (from texture dwords);
  +0x1C flag (1 when the first copy is present); +0x20..+0x57 a 56-byte copy (scaler parameters, from r7);
  +0x58..+0x8F a second 56-byte copy (from r8); +0x90 flag (1 when the second copy is present) (TDU.118:10801-10892).
  The kernel's r3 is returned unchanged (TDU.118:10900-10902).

Any360 returns 0 for both: no title is affected.

## 14. VdRetrainEDRAMWorker

See §10. Always `VdRetrainEDRAMWorker(0)` (r3 = 0), only in the (1, 1) device-creation call. Return value ignored. Any360's 0 is fine.

---

## Summary of mismatches with Any360

Tags: [code] = shown by the titles' code; [inferred] = deduced, not directly shown.

1. **VdPersistDisplay** (graphics.cpp:47).
   - Any360 allocates a fresh 64-byte block into *r4 and returns 1 on every call.
   - [code] The titles free *out with MmFreePhysicalMemory(1, …) whenever the call returns non-zero.
   - [code] D3DDevice_PersistDisplay (CoD BO, SvR 2009) gives the kernel a 12-byte block {addr of a 0x398000-byte physical alloc, u16 w, u16 h, u32 fmt} with r4 = NULL.
   - [inferred] The console hands that address back in *out on the next VdPersistDisplay(zero block, &out) and returns 0 when nothing was persisted.
   - If so, under Any360 that 3.5 MB copy is never freed, but only when a title persists the display and then keeps running through a device reset/re-init.
     Otherwise Any360 just costs a needless alloc/free per reset.
2. **Widescreen test** (VdQueryVideoFlags bit 0, VdQueryVideoMode +0xC) [code]: `w*3 >= h*4` also reports 4:3 modes as widescreen.
   The titles read bit 0 / +0xC as widescreen. Latent at the 1280x720 default.
3. **1080 modes** [code]: Any360 always reports interlaced = 0. Crackdown's title code accepts 1080 only when interlaced (otherwise it picks 640x480,
   CD.61:26645-26721, CD.100:27422-27493), and SvR treats 1080p as the 720 class. Report 1080 as 1080i, or stay at 720p.
4. **Display info +0x5 / scaler block +0x08..+0x3F**: read only by the GPU-capture header writer [code].
   +0x5 may be 1 on a console for 10-bit front buffers [inferred]. Low risk.
5. **Display info +0x4** (front-buffer colour space): Any360 = 0. Stored by TDU/NFS, never read [code].

Everything else returns what the titles' code needs [code]:

- ASIC 0x11: NFS takes the retrain path and the `==0x11` branch; the other titles never ask.
- HSIO 1: the success path. 0 would set a flag that changes D3D paths in F2/CoD/SvR.
- Retrain/RetrainWorker 0: "nothing to emit", so no loop.
- ClockGating/SetDisplayMode: results ignored.
- Gamma type 2: the BT.709-form curve; power unused.
- VIDEO_MODE +0x1C non-zero (a `twllei` traps on 0).
- Display info +0x48/+0x4A/+0x56/+0x4C.
- VdQuerySystemCommandBuffer/VdSetSystemCommandBuffer: no static caller in any title searched.
