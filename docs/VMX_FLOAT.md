# VMX floating point: the console's rules, for tests

What the console's vector unit gives for NaNs, zeros, infinities and denormals, read in public documents and written
as a scalar reference for Any360's tests (`layer/cpu/tests/vmx_float_reference.h`). It is what a
native's proof compares NaN results with (below, "The rule for proofs"), and what the translation's statements are
measured against (`cpu_instruction_tests`).

## Sources

- **IBM PEM**: *PowerPC Microprocessor Family: Vector/SIMD Multimedia Extension Technology Programming Environments
  Manual*, version 2.06, 22 August 2005 (317 pages), the copy at math-atlas.sourceforge.net
  (`devel/assembly/vector_simd_pem.ppc.2005AUG23.pdf`). Cited below by section and page. This is not the edition first
  asked for: Freescale's *AltiVec Technology Programming Environments Manual* (ALTIVECPEM rev. 3 and the Power ISA
  edition) redirects to NXP's home page at both addresses found, and IBM's v2.07c (Cell) copy did not answer. The VMX
  of the Xbox 360's processor descends from this specification; nothing public says where Xenon departs from it.
- **Motorola PEM ch. 6**: chapter 6 of Motorola's *AltiVec Technology Programming Environments Manual* (the copy in the
  ReXGlue SDK's sources, `docs/ppc/altivec_instructions.pdf`), a second reading of the instruction pages.
- **VMX128 encodings**: S. Biallas, *VMX128 opcodes*, revision 1.2 (2006, free60; the copy in the ReXGlue SDK's
  `docs/ppc/vmx128.txt`), reverse-engineered from disassemblies: encodings and operand lists, no semantics; and the
  disassembler's operand table derived from it (ReXGlue's `thirdparty/disasm/ppc-dis.c`).

Both manuals were read as text pulled from the PDFs. That text loses the relation symbols of the pseudocode (≤, ≥, ¬,
±, ∞); every rule below rests on prose or tables that read whole, and where only a pseudocode line would settle a
point it is marked unknown.

## The rules

| Rule | Source | Reference |
|---|---|---|
| A NaN operand of an instruction with a floating-point result gives a NaN operand as the result: the first NaN in the order vA, vB, vC, made quiet (the fraction's high bit set) and otherwise unchanged (sign, payload) | IBM PEM 3.2.4.1 p.55; 3.2.5.1-3.2.5.3 p.57 | settled |
| `vmaddfp vD,vA,vC,vB` is vA × vC + vB and `vnmsubfp vD,vA,vC,vB` is -(vA × vC - vB), each rounded once; so their NaN order is factor, addend, factor | IBM PEM table 4-8 p.74; pages 176, 214 | settled |
| `vnmsubfp`: a NaN result is not negated | IBM PEM p.214 | settled |
| An operation that originates a NaN gives 0x7FC00000 (sign 0); the invalid operations: inf - inf, 0 × inf, `vrsqrtefp` and `vlogefp` of a negative number or -inf | IBM PEM 3.2.4.2 p.56; 3.2.5.5 p.58 | settled |
| Rounding is to nearest for every arithmetic instruction (IEEE's: ties to even); no exception is signalled, the default result is given | IBM PEM 3.2 p.53; 3.2.3; 4.2.2.4 p.75 | settled |
| Non-Java mode (VSCR[NJ] = 1): a denormal operand is used as the zero of its sign, and a result that would be denormal in Java mode is the zero of its sign | IBM PEM 3.2.1.2 p.54; table 2-1 (VSCR) | settled |
| Java mode (NJ = 0): denormals as IEEE (gradual underflow) | IBM PEM 3.2.1.1 p.53-54 | settled |
| Which mode the console's titles run in | the manual gives no reset value for VSCR; no title writes it (no `mtvscr` in any coverage list) and nothing public says what Xenon's kernel sets | **unknown**: the reference takes NJ as an argument |
| Non-Java mode, a result tiny before rounding (below 2^-126) that rounds to ±2^-126 | 3.2.1.2 p.54 flushes only a result that would be denormal in Java mode (this one is a normal); table 2-1 (NJ) clears the element "if an instruction causes an underflow exception", which 3.2.4.6 p.57 detects before rounding; 3.2.4.6's two action lines (one per mode) lost their conditions in the extracted text | **unknown** (the text read does not settle it): `kUnknown` |
| `vmaxfp` / `vminfp`: a NaN operand gives a QNaN (the general rule picks which); max(+0, -0) = max(-0, +0) = +0, min of the two = -0 | IBM PEM table 4-7 p.73; Motorola PEM ch. 6 (`vmaxfp`) | settled |
| The compares: a NaN compares false (`vcmpeqfp`, `vcmpgefp`, `vcmpgtfp` give 0); the record forms set cr6 = all true ‖ 0 ‖ none true ‖ 0 | IBM PEM p.158, 162-165; 3.2.1.1 | settled |
| `vcmpbfp`: bit 31 when vA ≤ vB fails, bit 30 when vA ≥ -vB fails; a NaN in vA or vB sets both (0xC0000000); a negative bound puts vA out of bounds; `vcmpbfp.` sets cr6 = 0b00 ‖ all within bounds ‖ 0 (lt never set) | IBM PEM p.156 | settled |
| `vrefp`, `vrsqrtefp`: within one part in 4096; the values may differ between implementations and runs; special values: `vrefp` -inf → -0, -0 → -inf, +0 → +inf, +inf → +0, NaN → QNaN; `vrsqrtefp` -inf and negatives → QNaN, -0 → -inf, +0 → +inf, +inf → +0 | IBM PEM p.227 table 6-7, p.236 table 6-8; 3.2.4.3 | settled bound, bits implementation's |
| `vexptefp`: within one part in 16; exact when x is an integer and 2^x is neither 0 nor +inf; -inf → +0, ±0 → +1, +inf → +inf | IBM PEM p.172 table 6-5 | settled bound |
| `vlogefp`: within 2^-5, and within one part in 8 unless \|x - 1\| ≤ 1/8; -inf and negatives → QNaN, ±0 → -inf, +inf → +inf | IBM PEM p.174 table 6-6; 3.2.4.4 | settled bound |
| `vctsxs`, `vctuxs`: vB × 2^UIMM truncated toward zero, saturated to the word's range (infinities saturate); a NaN gives 0 | IBM PEM 3.2.4.1 item 2 p.55, 3.2.4.5 p.56-57, 3.2.5.4 p.58; pages 170-171 | settled (the pseudocode's condition lost its symbols in both copies; the prose is used) |
| `vctsxs`, `vctuxs`: VSCR[SAT] for a NaN | the pseudocode only | **unknown**; not modelled |
| `vcfsx`, `vcfux`: the word rounded to the nearest single, divided by 2^UIMM | IBM PEM pages 154-155 | settled |
| `vrfin`, `vrfiz`, `vrfip`, `vrfim`: to an integer, to nearest / toward zero / toward +inf / toward -inf; a NaN gives the QNaN by the general rule | IBM PEM 4.2.2.4 p.75; pages 230-233 | settled |
| VMX128 forms: the same operation as the VMX instruction of the same name, and the same NaN order when the instruction has two operands named vA and vB as the VMX one (`vaddfp128`, `vsubfp128`, `vmaxfp128`, `vminfp128`: an assumption from Biallas' field names) (`vaddfp128`, `vsubfp128`, `vmaddfp128`, `vmaddcfp128`, `vnmsubfp128`, `vmaxfp128`, `vminfp128`, the compares, estimates, conversions, roundings) | Biallas: names and operand lists only | by name only: the reference uses the VMX rule |
| `vmaddfp128 vD,vA,vB,vD` is vA × vB + vD; `vmaddcfp128 vD,vA,vD,vB` is vA × vD + vB; `vnmsubfp128 vD,vA,vB,vD` is -(vA × vB - vD) | Biallas; the disassembler's operand order | operand roles by the encodings' lists |
| Which of a VMX128 form's fields the unit treats as vA, vB or vC, so which NaN wins when two or more operands are NaNs (`vmaddfp128`, `vmaddcfp128`, `vnmsubfp128`; `vmulfp128`, which has no VMX instruction of its name) | nothing public | **unknown**: the reference returns `kUnknown` |
| `vmsum3fp128`, `vmsum4fp128`: rounding, order of the sums, NaNs, overflow | nothing public | **unknown** whole |
| The estimates' bits (the tables of Xenon's unit) | the manuals say they vary by implementation | **unknown**; only the bound is checked |

## The reference

`layer/cpu/tests/vmx_float_reference.h`: one function an instruction, arguments by register field (vA, vB, vC; vD for
the VMX128 forms that read it) and NJ, returning a `Result`: `kSettled` with the bits, `kEstimate` with the exact
value and the documented bound (`Admits` checks a result against it), or `kUnknown` with what no document settles (`Check` classes a result; an unknown one is "different, console's result unknown").
Its arithmetic is the host's in double under the default MXCSR (it sets it for its own operations): sums, differences
and products of singles rounded to single once (double has the precision for that), the multiply-adds as a double sum
rounded to odd then to single. `vmx_float_reference_tests` checks it on hand-computed cases: NaN precedence with three
distinct payloads in every subset of the multiply-add's fields, quieting, the default NaN, signed zeros, non-Java mode
(a product tiny before rounding that rounds to 2^-126: 2^-126 in Java mode, unknown in non-Java mode), rounding once, the compares and cr6, the
estimates' special values and bounds, the conversions and the roundings.

## The translation against it

`tools/ppc_translate.py` follows these rules since 2026-12-30 (`any360/xdk/ppc_console_vmx.h`); `cpu_instruction_tests`
compares each instruction with this reference and with ReXGlue's statements, and `layer/cpu/tests/isa_differences.json`
lists where ReXGlue's results are others and what stays unknown. The state of VSCR[NJ] is one of the unknowns: the
translation flushes denormals (NJ set), and a result that would be another with NJ clear is counted as unknown.

## The rule for proofs

NaN cases stay in every run; a NaN result counts as expected only when it equals this reference bit for bit; a case the
reference marks unknown is a difference, printed on its own line, until data from a real console settles it; a proof
passes with 0 different.
