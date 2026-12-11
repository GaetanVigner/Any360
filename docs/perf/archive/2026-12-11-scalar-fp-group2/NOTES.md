# Scalar floating point, group 2: moves, compare, rounding, conversions, divide, select

Group 2 of the 100x-or-limit pass on the translated scalar and FP instructions: fmr, fneg, fabs, fcmpu, frsp, fcfid,
fdivs, fsel, fctiwz, fctidz, plus fctiw and fctid (no title uses them; added for the saturation check). The method,
host and columns are group 1's ([2026-12-10-scalar-fp](../2026-12-10-scalar-fp/NOTES.md)).

## Results

The statements are ReXGlue's in every block, except for fctid/fctidz, which now saturate at 2^63 (see Differs from
ReXGlue). Any360 runs at original speed (1x) on every row. The conversions' rows measure the cost of that fix, which
is nothing measurable. Three runs are kept (`cpu_scalar_bench_run*.txt`, exe sha256 in `exe_sha256.txt`); the table
gives their medians.

| instruction | original ns | Any360 ns | FMA3 ns | floor ns | speed | ceiling |
|---|---:|---:|---:|---:|---:|---:|
| fneg (chain, kept) | 0.203 | 0.203 | 0.204 | 0.203 | 1.00x | 1.00x |
| fneg (independent, kept) | 0.407 | 0.406 | 0.405 | 0.051 | 1.00x | 7.98x |
| fabs (chain, kept) | 0.204 | 0.203 | 0.202 | 0.203 | 1.00x | 1.00x |
| fabs (independent, kept) | 0.407 | 0.405 | 0.406 | 0.050 | 1.00x | 8.14x |
| fcmpu (independent, kept) | 1.191 | 1.198 | 1.119 | 0.614 | 0.99x | 1.94x |
| frsp (chain, kept) | 1.590 | 1.500 | 1.497 | 1.466 | 1.06x | 1.08x |
| frsp (independent, kept) | 0.412 | 0.407 | 0.412 | 0.206 | 1.01x | 2.00x |
| fcfid (chain) | 2.342 | 2.279 | 2.237 | 2.214 | 1.03x | 1.06x |
| fcfid (independent) | 0.306 | 0.301 | 0.361 | 0.300 | 1.02x | 1.02x |
| fdivs (chain) | 4.687 | 4.345 | 4.434 | 4.511 | 1.08x | 1.04x |
| fdivs (independent) | 0.628 | 0.574 | 0.768 | 0.523 | 1.09x | 1.20x |
| fsel (chain) | 0.756 | 0.759 | 0.679 | 0.753 | 1.00x | 1.00x |
| fsel (independent) | 0.101 | 0.102 | 0.076 | 0.098 | 0.99x | 1.03x |
| fctiwz (independent, kept) | 1.827 | 1.831 | 1.821 | 0.483 | 1.00x | 3.78x |
| fctidz (independent, kept) | 1.830 | 1.830 | 1.829 | 0.484 | 1.00x | 3.78x |
| fctiw (independent, kept) | 1.826 | 1.827 | 1.823 | 0.481 | 1.00x | 3.80x |
| fctid (independent, kept) | 1.824 | 1.831 | 1.819 | 0.485 | 1.00x | 3.76x |

- fmr has no row: a register move costs no instruction. The compiler renames it, in ReXGlue's code and in ours.
- fcmpu chain and the conversions' chain rows are left out. A compare writes CR, not an FPR, so it has no FP
  dependency to chain; a conversion's result is an integer in an FPR, which the next conversion would read as a
  double.

## Rows marked "kept"

fneg, fabs, frsp, fcmpu and the conversions fold when nothing reads their results: a pair of fneg cancels, frsp of a
rounded value is the value, a CR written twice keeps only the second write, and a conversion of a constant is a
constant. Each result is kept by an empty asm (`ANY360_SCALAR_KEEP`, no instruction), alike in the three builds and
only after the statement-equality check. For the conversions, the source register is also kept before each
conversion, so each one converts again.

On `PPCContext` this keep costs a store per instruction (the asm reads the value through memory), and the floor,
on locals, does not pay it. The ceiling column therefore overstates what a translation could gain on these rows. The
kept rows are not comparable with group 1's independent rows either: the keep also stops the compiler from packing
independent operations into one vector instruction.

## Limits

Each translated instruction maps to the shortest host sequence for its semantics. The op counts (`asm.txt`) give,
for each block, exactly the expected host operations per PowerPC instruction (128 instructions = 2 x 64), with no
calls:

- fneg / fabs: one xorpd / andpd with a sign-mask constant.
- frsp: cvtsd2ss + cvtss2sd (single rounding of a double).
- fcfid: cvtsi2sd.
- fdivs: divsd + cvtsd2ss + cvtss2sd.
- fsel: cmpnlesd with 0.0 + blendvpd (the ISA's >= 0.0 select, NaN takes the else).
- fcmpu: ucomisd, then the CR field (lt/gt/eq/un) built from the flags.
- fctiwz/fctidz: cvttsd2si plus the NaN and overflow checks. fctiw/fctid: cvtsd2si with the same checks.

The floor runs the same statements on host locals. Where it is faster (fneg/fabs independent 8x, the conversions
3.8x, fcmpu and frsp independent 2x), the difference is `PPCContext` memory: each translated instruction loads its
inputs from the context and stores its result back, and the keep adds a store. A single instruction's mapping cannot
remove that. The only way is to keep guest registers in host registers across a block, which is the translator's
register allocation for all instructions, not this group's mapping. These rows are at the per-instruction limit; the
floor is their bound in `LIMITS.md`, recorded with that basis.

## Differs from ReXGlue: ReXGlue doesn't saturate at 2^63

`double(LLONG_MAX)` rounds to 2^63. ReXGlue's fctid/fctidz test `f > double(LLONG_MAX)`, so an input of exactly 2^63
falls through to cvttsd2si, which returns the x86 indefinite value 0x8000000000000000: the most negative integer for
a large positive input. The ISA gives 0x7FFFFFFFFFFFFFFF. The translation now tests `>=` (`tools/ppc_translate.py`).

- Positive overflow and +inf give 0x7FFFFFFFFFFFFFFF; negative overflow, -inf and NaN give 0x8000000000000000.
- fctiw/fctiwz were already right: `double(INT_MAX)` is exact, so `>=` has no rounding gap, and on the negative side
  the indefinite value 0x80000000 is the ISA's value. Xenon has no unsigned conversion forms.
- `cpu_scalar_exact_tests` (new) runs every group 2 block's single-instruction form, ReXGlue's statement and ours,
  over all triples of a 46-value corpus (`cpu_scalar_corpus.h`). The corpus holds +-2^63 and +-2^31 with one ulp
  either side, the 32-bit halves, +-inf, NaNs, zeros and denormals. It compares the whole context and MXCSR, fails on
  any difference from ReXGlue except fctid/fctidz, and checks all four conversions against the ISA (fails on any
  mismatch). Output in `cpu_scalar_exact_tests.txt`: 2,530,736 cases; fctid and fctidz differ from ReXGlue in 2116
  cases each (46 x 46, the input 2^63); ours have 0 ISA mismatches, ReXGlue's 2116.
- `cpu_isa_tests` / `cpu_isa_tests_rex` expect the saturated value for fctidz of 2^63.
- Cost: the same compare with the other predicate (ja becomes jae, asm.txt). The fctid/fctidz rows give 1.00x.

## FPSCR exception bits: census and decision

The ISA also sets VXCVI (and FX, VX) on an invalid conversion. The context does not model these bits: rex's
`PPCFPSCRRegister` holds only the host MXCSR (rounding mode and flush). `mffs` returns only the rounding bits, and no
translated instruction sets any exception bit. Setting VXCVI alone would be unreadable, so it was kept out of this
group (handler decision: values now, the flags as their own group).

Census of the FPSCR instructions in the five titles (`fpscr_census.txt`, from `fpscr_census.py` over each title's
generated code):

- Each title has 5 mffs and 5 mtfsf, and no mcrfs, mtfsb0/mtfsb1 or mtfsfi. They sit in five small functions of the
  same C runtime in all five titles (Crackdown 82ACAD70-82ACAE04, Simpsons 82A51B80-82A51C14, TDU 8264F8B0-8264F944,
  CoD BO 82605AB0-82605B44, Mirror's Edge 829F2F20-829F2FB4):
  - control word set (mffs, merge r3 into the low byte under mask r4, mtfsf 255): 7 to 29 callers a title. The
    callers are the math library's functions (each tests its argument's exponent for inf/NaN around the call) and
    the FP init (r3 = r4 = 0, or mask 0xFFF80700). The value they get back is the old control byte (rounding and
    enable bits) to restore later.
  - status read (mffs, return the low word): 1 caller, the math error path. It tests the sticky bits VX, ZX, OX, UX
    and XX one at a time (FPSCR bits 2 to 6) and records each in an error record.
  - sticky raise (mffs, or r3 in, mtfsf 255): 5 calls from the same error path (r3 = VX, ZX, OX, UX, XX), raising
    the exception it decided before it returns.
  - The error path (Crackdown 82ACAB58 and 82ACAC30, 7 call sites in all) is the only code that calls the status
    read or the raise.
  - sticky clear (and 4) and a second status read: no callers.
- So the exception bits are written and read back only inside the math error path, and only for ZX/VX. No title
  reads FPRF, and no branch outside that path depends on FX/VX.

Decision for the flags group: a lazy model. `mffs` derives the sticky bits (OX, UX, ZX, XX, VX) from the host
MXCSR's sticky flags, plus explicit sets only where x86 has no equivalent bit (VXCVI on the conversions, VXISI and
the other VX causes), and mtfsf writes them back. No per-instruction cost on the common FP path. The error path that
reads them must then see what the ISA sets; that group gets its own ctest over the error handler's inputs.
