# ReXGlue codegen series: 0001 vpkd3d128, 0002 vpkuhus / vpkuwus

What was checked: the vector instruction forms the series changes, as each codegen emits them, run against the ISA
models of `layer/cpu/tests/cpu_isa_tests.cpp` (`Pack` for vpkd3d128; the unsigned saturating packs), 3000 states a
form (random words, the edge words, floats around the half range), compared byte for byte over vD.

- `forms_patched.txt`: the shared SDK's `rexglue.exe` (v0.10.0 + 0001 + 0002), on Forza 2, Far Cry 3, The Simpsons
  Game, CoD BO and GTA IV regenerated in scratch: 13 distinct forms (by mnemonic, register aliasing and immediates),
  0 differ.
- `forms_stock.txt`: the same titles' generated code as their ports have it now (stock codegen): 13 forms, 5 differ
  (vpkd3d128 3,1,3 in place and not in place, 5,2,2 in place and not, vpkuwus in place).

What the regeneration changes, function by function against each port's current generated code: Forza 2 5 functions
(vpkd3d128 only), Far Cry 3 3 (vpkd3d128, vpkuhus128), CoD BO 9 (vpkd3d128), GTA IV 5 (vpkuwus, vpkd3d128). The
Simpsons Game's generated code carries hand patches, so its port has to regenerate with its own steps; the raw
regeneration has no in-place site left. `tools/vector_alias_check.py` finds none in any of them.

Why the half formats change outside the in-place case: the stock builder encoded IEEE halves (denormals, 0x7FFF at
65504 and above, NaN to 0x7FFF); the VMX128 unit writes the GPU's halves (`rex::float_to_xenos_half` without
denormals, truncated: the exponent's top value is a number, saturation at 131008). The Any360 ISA model (`PackHalf`)
is written independently (frexp) and agrees with the patched code.

Not measured: the emitted code's speed. 0002 replaces 8 or 16 scalar clamps with one SSE4.1 min and pack; 0001 adds
one 16-byte copy at the in-place sites. No title-level change was expected and none was looked for.
