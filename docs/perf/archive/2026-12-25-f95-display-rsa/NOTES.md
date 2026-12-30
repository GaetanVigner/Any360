# F95: the display calls on Any360, the RSA private side, two console-key and Live stubs

Asked by the NFS port (common to every title). Built and unit-tested on lot C; nothing timed here (the bench rows are
added for the timing slot), no game run.

## 1. The display calls: why they stayed on ReXGlue, and why that no longer holds

`tools/gen_host_binding.py` left the reference's `video` group out, and `ANY360_REXGLUE_GRAPHICS_EXPORTS` (rexglue.h)
said why: the display-mode queries had to agree with the runtime's window, and VdPersistDisplay allocated guest memory
the runtime owned.

- **The window.** Once `StartGraphics` binds, the window and the frames are Any360's: the command processor presents
  the guest's mode `GraphicsOptions::width` x `height` (`cp->SetDisplaySize`), the render scale only multiplies the host
  render targets. `sys::Video()`, what the display calls report, was never set from those options (only a test set it).
  `StartGraphics` now calls `ApplyDisplayMode(options)`, which sets `sys::Video()` to the same width and height. The
  display calls go to Any360 only while the graphics are bound (`CallDisplayExport`), so the title and the window agree
  by construction. Before the binding they stay the runtime's, as the GPU calls do.
- **VdPersistDisplay.** Any360's old answer allocated a 64-byte block and returned 1. The titles' code shows the
  console's contract is different, and needs no allocation (section 2): the reason disappears with the fix.
  This holds whoever owns the guest memory, a title whose memory group is still on ReXGlue included: the new
  VdPersistDisplay allocates and frees nothing. It reads the first word of the title's block (an address the title
  got from its own MmAllocatePhysicalMemoryEx, through whichever side serves that call) and writes one word to the
  title's output pointer; the title frees that address with MmFreePhysicalMemory, through the same side that
  allocated it. Any360 never touches the allocator here, so the two sides cannot disagree about who owns it.

So `display_exports.inc` (generated beside `system_exports.inc`) binds the whole rest of the video group: 65 calls,
each in `#ifndef ANY360_REXGLUE_SKIP_<name>`, through `ANY360_REXGLUE_BIND_DISPLAY`. A title opts in by including it;
a title that does not include it builds and runs as before. 16 of them are imported by the 14 known titles (db/system_calls.json
sites). 15 were checked against the titles' code (section 2). The 16th, VdSetDisplayModeOverride, only Far Cry 3
imports: it asks for the stereoscopic 3D frame-packed modes (1280x1470 and 1920x2205, then 0 to clear) and does not
test the result (farcry3_recomp.373.cpp around line 27268 and 27333); Any360 answers 0 and changes nothing. The
other 49 are imported by none of the known titles; they keep Any360's existing answers (the display hardware a host
does not have: success, nothing done) and are not console-checked.

`module_imports.inc` now forwards the display calls too, so a guest DLL module of an opt-in title reaches the same
side as its executable (the runtime's own export when the title does not include the file).

## 2. What the titles' code reads (the console's answer)

From the PowerPC of Crackdown, GTA IV, Fable II, TDU, NFS Most Wanted, CoD Black Ops and SvR 2009 (the XDK D3D runtime
in each, and the titles' own XGetVideoMode callers). Notes with file:line references:
`video_contracts.md` (beside this file).

| Call | What the code reads / does | Any360 |
|---|---|---|
| VdQueryVideoMode | width +0, height +4, refresh +0x14 at device creation; interlaced +8 (factor 2) and +0x1C in the scaler set-up, where `twllei` traps on 0 (+0x1C divides the GPU clock: a pixel clock, 74 for 720p) | {w, h, 0, widescreen, hidef, 60.0, 1 (NTSC), 0x4A, 1, 0, 0, 0}: every field read is right at 1280x720 |
| XGetVideoMode | titles' code: +0 .. +0x18 (height 720/1080/576, interlaced, widescreen, hidef, 60/50 Hz, standard 3 = PAL) | same block as VdQueryVideoMode |
| VdQueryVideoFlags | bit 0 only, as widescreen (the scaler's output height) | **fixed**: widescreen was `w*3 >= h*4`, true for 4:3; now `w*9 >= h*16` (16:9 or wider), here and at VdQueryVideoMode +0xC |
| VdGetCurrentDisplayInformation | +0x48/+0x4A display size, +0x56 width; TDU/NFS +0x4 (front-buffer colour space, stored, never read); +0x5 and the scaler block only in the D3D capture writer | +0x48/+0x4A/+0x56 = the mode, +0x4 = 0, +0x5 = 0 (the 256-entry gamma table form) |
| VdGetCurrentDisplayGamma | switch on the type: 1 sRGB form, 3 pow(power), anything else the BT.709 form | type 2, power 2.2222223f |
| VdSetDisplayMode, VdEnableDisableClockGating | result ignored everywhere | 0 |
| VdGetGraphicsAsicID | NFS only: < 0x10 VdInitializeEDRAM, >= 0x10 the retrain path, == 0x11 its own PM4 sequence | 0x11 (a revision the XDK tests by equality) |
| VdInitializeEDRAM | NFS only, below ASIC 0x10: unreachable with 0x11 | 0 |
| VdRetrainEDRAM / Worker | loops while non-zero, giving 4096-byte command-buffer windows | 0: nothing to emit, no loop |
| VdIsHSIOTrainingSucceeded | once at device creation; 0 = failed (newer XDKs take other paths) | 1 |
| VdQuerySystemCommandBuffer / VdSetSystemCommandBuffer | called by no title (TDU/NFS link wrappers with no caller) | 0 |
| VdPersistDisplay | see below | **fixed** |

**VdPersistDisplay.** Two callers. D3DDevice_PersistDisplay (CoD BO, SvR 2009) allocates the front buffer's copy with
MmAllocatePhysicalMemoryEx (0x398000 bytes), resolves into it and calls `VdPersistDisplay(&{the pointer
MmAllocatePhysicalMemoryEx returned, u16 width, u16 height, format}, NULL)` (SvR `sub_825A3CD0`: `stw r28,152(r1)` with
r28 the allocation's result). The D3D reset path of every title calls it with a zeroed 12-byte block and `&out`, and
when it returns non-zero frees `out` with `MmFreePhysicalMemory(1, out)`. Any360 now keeps the image's first word and
hands it back at the next call's output with 1, keeping nothing after; with nothing kept it returns 0 and writes nothing.
That last answer is inferred (nothing to hand back), not read in code: the call logs one line the first time it gives it.
The old answer leaked each persisted copy (up to 3.5 MB of physical memory a persist and reset) and allocated a block a
reset for nothing.

Left as they are, not changed here (nothing at the 1280x720 default depends on them):
- 1080 lines are reported progressive. Crackdown's own code takes 1920x1080 only when interlaced (else 640x480), SvR
  treats 1080p as its 720 class. A 1080 mode would need to be reported as 1080i; not decided here.
- +0x1C (pixel clock) is 0x4A whatever the mode; display info +0x4/+0x5 are 0.

## 3. The four missing calls

- **XeCryptBnQwNeRsaPrvCrypt** (in, out, key): RSA's private operation by the Chinese remainder theorem on the
  XECRYPT_RSAPRV key: the XECRYPT_RSA header (words, exponent, 8 reserved bytes), the modulus, then P, Q, DP, DQ, CR, each
  half the modulus' words, numbers as BnQwNe (big-endian 64-bit words, least significant first). Returns 1; 0 for a
  key of no or odd size, even primes, or an input not below the modulus (as XeCryptBnQwNeRsaPubCrypt refuses it).
  CR is taken as Q^-1 mod P. Evidence: NFS copies the key's fields after XeCryptBnQwNeRsaKeyGen, in struct order, into
  a little-endian blob tagged 0x32415352 ("RSA2"), the order of CryptoAPI's PRIVATEKEYBLOB (prime1, prime2, exponent1,
  exponent2, coefficient = prime2^-1 mod prime1); ExCrypt (emoose) imports the same field as BCrypt's coefficient
  (q^-1 mod p). Neither is the console computing it, so this stays the best-supported reading, not a confirmed one.
  Test: PKCS #1 v2.1's RSAES-OAEP example key (oaep-int.txt; its values checked first: p q = n, dP, dQ, qInv = q^-1 mod
  p, c = EM^e mod n): the ciphertext decrypts to the encoded message, every byte of the 128-byte output, nothing written
  past it; XeCryptBnQwNeRsaPubCrypt undoes it and the other way round on random numbers; the refusals write nothing.
- **XeCryptBnQwNeRsaKeyGen** (bits, exponent, pub, prv): as NFS calls it (`bits` 512 to 2048 by 128, exponent 65537, a
  zeroed 34-word public and 912-byte private key; result tested non-zero; the title reads both headers' size and
  exponent). Writes both headers (size in words, exponent, 0), the modulus in both, P > Q (each with its top two bits,
  so the modulus has exactly `bits`), DP, DQ, CR. Sizes outside 512..4096 or off the 128-bit step (P and Q must be whole
  words) and even or < 3 exponents: 0, nothing written. Primes: 40 Miller-Rabin rounds after trial division, the
  host's `std::random_device`. Test: 512, 640, 1024, 2048, 4096 bits: headers, modulus = P Q (host multiply), P > Q,
  top bit, PubCrypt then PrvCrypt gives the input back; exponent 3; the refused arguments.
- **XeKeysQwNeRsaPrvCrypt** (key number, in, out): the console's own private keys (NFS: key 0x35, XECRYPT_RSAPRV_1024
  by XeKeysGetKeyProperties' size 0x1D0) are not on a host. STATUS_UNSUCCESSFUL, nothing written, as XeKeysGetKey. NFS
  tests only the top two bits (error), so the exact failure status the console would give is not shown by the code.
  Marked stub in `layer/sys/native.json`.
- **XamUserCreatePlayerEnumerator**: NFS links it (a thunk in its function table) but no code calls it directly, so its
  arguments are not known. ERROR_FUNCTION_FAILED, nothing written, as XamUserCreateStatsEnumerator. Marked stub.

## 4. Guarding the lists

`tools/test_export_bindings.py` (ctest `tools_export_bindings_tests`): every ANY360_SYS_EXPORT is bound once by
system_exports.inc, display_exports.inc, ANY360_REXGLUE_GRAPHICS_EXPORTS or VdSwap's binding, or listed in its
EXCEPTIONS with the reason (none today); every binding has its SKIP guard; module_imports.inc forwards every list; the
two generated lists equal the generator's output.

## 5. Bench rows (not run here)

- `sys_abi_bench`: XeCryptBnQwNeRsaPrvCrypt (1024 bits), XeCryptBnQwNeRsaKeyGen (1024 bits), XeKeysQwNeRsaPrvCrypt
  (key 0x35), each against the reference's stub through the PowerPC ABI.
- `xam_abi_bench`: XamUserCreatePlayerEnumerator against the reference's stub.
- `sys_step12_bench`: XeCryptBnQwNeRsaPrvCrypt (1024, 2048 bits) against CNG's raw RSA decryption with the same key
  (BCRYPT_RSAPRIVATE_BLOB, BCRYPT_PAD_NONE, its result compared), XeCryptBnQwNeRsaKeyGen (1024, 2048) against CNG's
  key generation, XeKeysQwNeRsaPrvCrypt.
