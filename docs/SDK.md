# ReXGlue patch series (stage 0)

Any360 keeps its own series of patches to the ReXGlue SDK under `sdk/rexglue-sdk/`, applied to the pinned release
(`baseline.env`: v0.10.0, commit f5337cd). It holds only fixes that make the code generator translate PowerPC / VMX128
the way the hardware does, for every title. Fixes to a title's own code, and patches to the runtime or the GPU
plugin, are not part of it.

| Patch | Fixes | Taken from |
|---|---|---|
| `0001-vpkd3d128-in-place-source` | `vpkd3d128` formats 3, 4 and 5 into their own source register read the source after writing part of it. Formats 3 and 5 (two or four halves) wrote IEEE halves (denormals, saturation at 65504) instead of GPU halves (no denormal, truncated, extended range up to 131008, as `rex::float_to_xenos_half`). | Crackdown's `0005` (also in Split/Second's series) |
| `0002-vpk-unsigned-saturate-alias` | `vpkuhus` / `vpkuwus` and their 128 forms with vD = vA or vB: each lane of vD was stored while the sources were still being read (`vpkuhus vD,vD,vZero` gave guest elements 4-7 as 0: Burnout Paradise's green video streaks). | Crackdown's `0133` |

The checks:

- `sdk_series_tests` (`tools/test_sdk_series.py`) applies the series, in order, to the release commit in a scratch
  index of the source clone. It also checks that the patches are numbered in order and touch only `src/codegen/`
  and `resources/templates/codegen/`. It needs the clone that `sdk/build-rexglue.ps1` fetches once.
- `tools_vector_alias_tests` (`tools/vector_alias_check.py`) finds, in every title's generated code on the machine,
  the instructions that read a lane of a register another lane of the same instruction already wrote.
- The vector forms the patches change were run against the ISA models of `cpu_isa_tests` (Forza 2, Far Cry 3, The
  Simpsons Game, CoD BO and GTA IV regenerated: the 13 distinct forms, 3000 states each, all equal; with the stock
  codegen 5 of them differ).
- `cpu_isa_tests` checks its `vpkd3d128` model against the 28 register values of Xenia's instruction test
  (`instr_vpkd3d128.s`). Format 5 with mask 2 writes 64 bits at its shift and keeps the other half of vD. ReXGlue
  v0.8 (and the Simpsons port built on it) cleared that other half: two of the 28 values then differ. `0001` writes only its 64 bits.
  Xenia's values cover format 5 only at shift 0. At shift 2 (The Simpsons Game's `vpkd3d128 v0,v0,5,2,2`), Xenia's
  emitter puts the 64 bits in elements 0 and 1 and keeps elements 2 and 3 (`ppc_emit_altivec.cc`, pack 2, shift 2).

## The shared SDK

`sdk/build-rexglue.ps1` builds `rexglue.exe` from the release plus the series and installs a shared SDK at
`<shared>\win-amd64`. `<shared>` is `$env:ANY360_REXGLUE_DIR`, or `rexglue-sdk` beside the checkout
(`F:\Any360\rexglue-sdk`). The shared SDK is a copy of `-Base` (default: the `reference_sdk` of `titles/*/pipeline.json`,
the SDK install the ports already build against) with only `bin\rexglue.exe` replaced. The runtime and the GPU plugin
a port links are therefore those of `-Base`. The script checks that the new `rexglue.exe` starts. It writes
`any360-rexglue.txt`, which records the release, the hash of each patch, the base and its runtime files, and the
exe's hash. `-Check` runs the series test and says whether the install is current, that is built from the current
series and base.

```powershell
.\sdk\build-rexglue.ps1           # fetch the release once, apply the series, build, install
.\sdk\build-rexglue.ps1 -Check    # the series applies; the install is current
```

Run it again after a change to the series or to the base SDK's runtime.

## A port on the shared SDK

1. Point the port's SDK at `F:\Any360\rexglue-sdk\win-amd64`. That means its `-Sdk` (or its build script's SDK
   path), and `rexglue_DIR=F:\Any360\rexglue-sdk\win-amd64\lib\cmake\rexglue` in CMake.
2. Reconfigure. An existing `CMakeCache.txt` keeps the old `rexglue_DIR`, and the build then reruns the stock
   codegen. Delete the cache, or pass `-Drexglue_DIR=...` again.
3. Regenerate the guest code (`rexglue.exe codegen --force --ignore-stamp <manifest>`, or the port's `codegen.ps1`),
   with the port's own post-generation steps (hand patches) as usual, then build.
4. Check that the generated code came from the patched codegen. Run
   `python -I tools/vector_alias_check.py <port>\generated\default`, which must say `none`, and look for the GPU half
   helper in a `vpkd3d128` format 3 or 5 site (`0x47FFE000u`).
5. Lower or remove the title's entry in `tools/vector_alias_pending.json`.

## Generic codegen fixes not in the series yet

Taking each of these needs a test against the ISA models first.

- Crackdown `0052-vrsqrtefp-bit-exact-estimate`: `vrsqrtefp` gives the hardware's estimate instead of an exact
  `1/sqrt`. It also patches the `pch_h.inja` template, which is embedded in `rexglue.exe`.
- Crackdown `0095-fused-vector-multiply-add`: `vmaddfp` / `vnmsubfp` (and the 128 forms) round once, and
  `vmsum3fp128` / `vmsum4fp128` sum in double and round once. It also patches `pch_h.inja`, and it is adapted from
  Unowa001's crackdown-recomp (BSD 3-Clause), whose notice has to come with it.

Split/Second's series has the same three codegen patches as Crackdown (0005, 0052, 0095), byte for byte.

## Checked and not needed

- The Simpsons port's `PPCJumpBuffer` (its v0.8 `ppc_setjmp` storage as an `alignas(16)` wrapper of `jmp_buf`). On
  Windows `setjmp` stores the XMM registers aligned and faults on an 8-byte-aligned buffer. With the SDK's clang and the
  MSVC headers, `jmp_buf` already has an alignment of 16. That is also the default `operator new` alignment, so the map
  of `get_jmp_buf_map()` takes its nodes from plain `operator new`. In a port that operator is Any360's
  (`layer/sys/src/alloc_meter.cpp`), which forwards to `malloc`, and `malloc` returns 16-byte-aligned memory on x64. On
  Linux `jmp_buf` holds no vector register.
