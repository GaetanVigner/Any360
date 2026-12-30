# Pipeline: the first runs, 2026-10-30

> Archived 2026-12-30 from docs/PIPELINE.md: dated notes kept for later passes; the rule and the current state stay in docs/PIPELINE.md.

## First run on Crackdown (2026-10-30)

`import` on the 23 MB decrypted image: 41,476 functions seeded (the recompiler's 41,219 plus 257 call targets the
generated code names as helpers: the XDK's `__savegprlr_N` / `__restfpr_N` register save and restore routines),
0 failed, auto-analysis 205 s. Two things the first attempt taught, now in `SeedFunctions.java`:

- the save/restore helpers are entered at several points and end in `blr`; Ghidra's "Non-Returning Functions -
  Discovered" analyzer marked them non-returning and every function that called one was cut after its prologue (an
  8-byte `sub_826B9C08` instead of the D3D draw function). The analyzer is switched off and the helpers are created as
  returning functions;
- functions must be seeded before analysis (`-preScript`), or the analysis finds only the entry-point-reachable code.

`decompile sub_82130000 sub_824A1708 sub_826B9C08 sub_8225AB30` then gives readable C whose control flow matches the
generated code (the loop of `sub_82130000` calling `param_4` `param_3` times). Left to improve: the helpers appear as
calls (`helper_82ABDF18()`) whose register effects the decompiler cannot see, so a clean-up pass should treat them as
prologue/epilogue no-ops (a custom calling convention or a `__savegprlr` signature set); and VMX128 encodings are not
decoded by the stock `A2ALT` language (log: "Unable to resolve constructor" on vector code), which needs Ghidra's Xenon
processor extension; until then those functions decompile with gaps and the generated C++ is the reference for them.

## Batches 3-9 (2026-10-30): 175 more leaf functions, and two lessons from the test

`pipeline/any360.py <title> select` picks the next loop-free leaves (no calls, no MMIO, no VMX, within an instruction
range, spread over the address areas) and writes their listing; 25 per batch, 199 translations verified in all.
Two things the comparison taught:

- **The sibling-offset trap.** Two near-identical functions (camera setters) differ by one offset; the translation
  shared a helper with a single delta and the test caught the wrong store before it shipped. Siblings get their offsets
  spelled out.
- **NaN payloads are not game state.** With NaN patterns in the random scenes, the recompiled oracle quiets a
  signalling NaN on some `lfs` / `stfs` copies (an x86 conversion the console never performed) and not on others
  (where the compiler folded the round trip), and a NaN-producing addition keeps whichever operand's payload the
  compiler ordered first. The translations copy float bits as the hardware does, and the test treats two NaNs (as
  floats, or as the double their 8-byte group forms) as equal. Everything else stays bit-exact.

