# 2026-11-27: Any360's PowerPC translator, vector unit, first batch (vmx128-1)

The vector unit in `tools/ppc_translate.py`, most used first: VMX and VMX128 (primary opcodes 4, 5, 6 and the vector
loads and stores of opcode 31), with what they need around them: the 128 vector registers in `Ctx`, the VMX128 split
register fields, the flush mode of the vector unit and its switches with the scalar unit, the vector register save and
restore helpers, vector registers in the tests' states and comparisons. Nothing is bound in a title yet; no
instruction id is marked native (docs/CPU.md, "Done").

Machine: clang 22.1 -O2 (RelWithDebInfo), Windows 11, the machine shared with three other batch sessions. Written,
benchmarked and mutation-tested on main dd25509 (slice 2) on cores 6-7 (`start /affinity C0`, `ninja -j 2`); then
rebased onto the runtime hooks, `bctr` and scalar rest batches (main 0b02103), where the ISA and e2e tests and the
suite ran again on cores 8-13 (`start /affinity 3F00`).

## What is translated

Counted with `share-scripts/share_strict.py` of the handler's notes (a function counts when it and all its callees
translate, call cycles counted strictly), on main 0b02103 without and with this batch:

| | before (main 0b02103) | vmx128-1 (after) |
|---|---:|---:|
| Mirror's Edge functions | 30,898 of 53,832 (57.4%) | 31,436 (58.4%) |
| Mirror's Edge instructions in them | 32.6% | 33.0% |
| Crackdown functions | 14,818 of 41,219 (35.9%) | 16,257 (39.4%) |
| Crackdown instructions in them | 17.4% | 21.4% |
| mnemonics covered (of the 352 the titles use) | 243 | 295 |
| their static occurrences | 97.6% | 99.9% |
| vector mnemonics covered (of the 138 used) | 0 | 51 (93.9% of the vector occurrences) |

On the batch's first base (slice 2, `share.py`): Mirror's Edge 29.1% -> 30.0%, Crackdown 28.1% -> 30.4%.

52 vector mnemonics added (51 of them used by the titles; `vnor128` is in none): `lvx`, `stvx`, `lvx128`, `stvx128`,
`lvlx`, `lvrx` and their 128 forms, `stvewx`, `stvlx` and their 128 forms, `vaddfp`, `vsubfp` (and 128),
`vmulfp128`, `vmaddfp`, `vmaddfp128`, `vmaddcfp128`, `vnmsubfp` (and 128), `vmsum3fp128`, `vmsum4fp128`, `vcfsx`,
`vcsxwfp128`, `vor`, `vxor`, `vand`, `vandc`, `vnor`, `vsel` (and their 128 forms), `vmrghw`, `vmrglw`, `vspltw`,
`vspltisw` (and 128), `vpermwi128`, `vrlimi128`, `vsldoi` (and 128), `vperm` (and 128).

Crackdown gains more than Mirror's Edge: its vector code is in functions whose scalar instructions the other batches
already cover. On slice 2 alone, 495 Mirror's Edge functions and 788 Crackdown ones with vector instructions
translated whole. In
Mirror's Edge the vector unit was the 8th blocker of otherwise translated callers (472 calls); it is out of the first
ten now. What is left of it (vmx128-2): `vupkd3d128`, `vpkd3d128`, `vslw128`, `vcuxwfp128`, the compares,
`vrsqrtefp`, `vrefp`, `lvsl`, the unpacks and packs, `vctsxs` ...

## How

- Decoding: ReXGlue's disassembler table (`thirdparty/disasm/ppc-dis.c`) names a vector word by the first entry that
  matches, in table order; the translator keeps the VMX128 entries in that order (`VMX128_FORMS`: opcode, the bits
  compared, their value, the mnemonic) and VMX's own forms before them on opcode 4 (VA: the low six bits 32-47; VX:
  the low six bits even, 0-14). The split register fields (VD128, VA128, VB128, VC128, the vpermwi128 selector, the
  vrlimi128 rotation) come from the same file. Checked against the whole of both titles: every vector word of every
  function whose recompiled comments line up with the image (110,000 words; 234 functions skipped, the vector save and
  restore helpers whose bodies are emitted once under their own names) decodes to the comment's mnemonic and operands,
  0 different.
- Statements: those of ReXGlue's current vector builders (`sdk-pristine/src/codegen/builders/vector.cpp`, `memory.cpp`)
  with `simde_mm_` as `_mm_`, `REX_RAW_ADDR` as `Raw`, and the PCH's helpers as ppc_model.h's: `Vmaddfp`, `Vnmsubfp`
  (FMA3, or the emulation rounded to odd), `Vmsum3fp` / `Vmsum4fp` (products and sums in double, rounded once),
  `PermEpi8` (`vperm`), `PermutePs<imm>` (`_mm_permute_ps` as SSE's `_mm_shuffle_ps`, so that no AVX is needed). The
  vector registers keep ReXGlue's byte order: the guest's 16 bytes reversed in the host register, guest element i in
  host lane 3 - i.
- Flush mode: `emit_set_flush_mode` (`builders/context.cpp`) as a three-state machine: unknown after a label, a call or
  an indirect call; scalar (flush off) or vector (flush on) after an instruction that needs one. A switch from a known
  mode is `...FlushModeUnconditional()`, from the unknown mode `...FlushMode()` (which tests the bit first). `Fpscr`
  gained the two unconditional calls; `tools/cpu_e2e.py` now compares the count of all four statements function by
  function between the two versions.
- `Ctx`: v0-v127 (it had v0-v31). `Ctx::Vr(n)`, for the tests. `RandomState` draws the 512 vector elements after all
  the draws it made before (states of the scalar registers unchanged); `Differences` compares v0-v127.
- Helpers: `__savevmx_n` / `__restvmx_n` (v14-v31 with stvx / lvx, v64-v127 with stvx128 / lvx128; 164 entries in each
  title, found by their code) become `SaveVmx` / `RestVmx`. They leave r11 at -16, as the helpers do.
- Build: the CPU tests and the bench build with `-msse4.1`, as ReXGlue's titles do (`rexglue_apply_target_settings`).
  ppc_model.h itself still builds without it (its SSSE3 / SSE4.1 helpers carry a target attribute).

## Older and current recompilers

Mirror's Edge's generated code (the reference of its e2e set) comes from an older ReXGlue than Crackdown's. The two
differ on five vector builders: `vmaddfp` / `vnmsubfp` (older: a multiply and an add, rounded twice; current: fused,
as the ISA), `vmsum3fp128` / `vmsum4fp128` (older: `dpps`, rounded after every step; current: double, rounded once),
`vrsqrtefp` (older: 1 / sqrt; current: the hardware's estimate table; not in this batch). The translation follows the
current recompiler (and the ISA's single rounding). So:

- `tools/cpu_e2e.py` leaves out a function whose reference, or a callee's, has the older statements
  (`OLDER_RECOMPILER`): 12 Mirror's Edge functions, 0 Crackdown ones. Not compared with the reference rewritten into
  the current form: the translation would then be compared with itself.
- The e2e test now runs on Crackdown too (`cpu_e2e_tests_crackdown`, `cpu_e2e_bench_crackdown`; the titles are
  `ANY360_CPU_E2E_TITLES`, default `mirrorsedge;crackdown`). Crackdown's `pipeline.json` has a `;` in its comment,
  which CMake split as a list: the JSON is now read quoted.

## Tests

- `cpu_isa_tests`: 141 cases after the rebase (21 of them this batch's), 577,536 states, all match the ISA. Each vector floating-point mnemonic is
  the first instruction of its own case (its flush-mode change compared); `flush_switch` (`fadds`, `vaddfp`, `fadds`)
  checks the switches between the units. The vector expectations are written on guest elements, from the definitions:
  loads and stores byte by byte in memory order, `lvlx` / `lvrx` / `stvlx` around the 16-byte block, arithmetic on
  operands flushed when denormal, the exact result rounded once to the nearest single (a sum or product of two
  singles computed in double rounds to the same single; `std::fmaf` for the fused ones), a denormal result flushed;
  `vpermwi128` / `vrlimi128` / `vsldoi` / `vperm` by their element and byte selections. Vector elements are drawn from
  eighths (exact), data words, and edge values: +-0, +-1, +-inf, a quiet and a signalling NaN, the denormals 0x00000001
  and 0x807FFFFF, the smallest normal, the largest single, 0x00400000.
- Known differences, checked by name in `cpu_isa_tests`:
  - `vaddfp` inf + -inf: 0xFFC00000 (the host's default NaN); the PowerPC's is 0x7FC00000.
  - denormals: `vaddfp` of 0x00000001 and 0, entered with the flush mode off, gives 0 (non-Java mode, the console's);
    Java mode would keep 0x00000001.
  - `vmaddfp` (1 + 2^-12)^2 - 1: 0x3A000400 rounded once (the translation, the ISA, the current recompiler); rounded
    twice it is 0x3A000000 (the older recompiler, Mirror's Edge's reference).
- Not checked by name: an operation with two NaN operands. The host gives one of them as it picks (clang may swap the
  operands of an addition or a product; FMA3 has its own order between a signalling and a quiet NaN); the ISA gives
  vA's. The ISA test draws at most one NaN operand an element (one NaN and no infinity in all the elements of the dot
  products), which is how its first run met it.
- `cpu_e2e_tests` after the rebase: Mirror's Edge, 449 functions (300 spread, 49 for the runtime hooks, 100 with
  vector instructions: one for each vector mnemonic they hold, the rest spread), 14,604 instructions, 334 vector ones
  with their callees, 28,736 runs, all match. Crackdown, 462 functions, 27,634 instructions, 2,772 vector ones, 29,568
  runs, all match. On the first base: 400 + 400 functions, 214 / 1,903 vector instructions (Crackdown's over 28
  mnemonics; Mirror's Edge's only `lvx128` / `stvx128`). The covered vector mnemonics in no function both versions
  take have the ISA cases as their only check.
- After the rebase Crackdown's set met functions whose recompilation calls the port's own mid-asm hooks
  (`crackdown_ground_snap_decay(ctx.f13)` ...: functions the generated code declares `extern`, defined in the port).
  `tools/ppc_model.py` now collects those declarations and leaves out a function that calls one, as it does for an
  unknown import.
- Mutation campaign (`mutants.txt`, `mutants.py <build> _crackdown 20 3`): 20 mutants of the vector statements of
  Crackdown's translated set (an integer of a vector line + 1: register numbers, immediates, offsets; or an operation
  swapped for another of its kind), rebuilt and run: 19 caught. The one missed (`reach.py`: the line is reached) reads
  v12 for v11 as the first factor of a `vmaddfp` in sub_829F0270, where v11 was just loaded from made-up memory: its
  words are mostly 0, small integers (denormals as singles, read as zero under the flush mode) or pointers, so the
  product rarely tells the two apart.
- Decoder: the whole-title check above (scratch script, not kept: it reads the titles' generated code).

## Benchmark

On the first base (dd25509 + this batch), cores 6-7 (mask 0xC0). `cpu_e2e_bench 5`, three runs a title (`cpu_e2e_bench_run1-3.txt`, `cpu_e2e_bench_crackdown_run1-3.txt`): each
function of the set, up to 16 states, 64 rounds, fastest of 5; the versions without steps; every timed run starts
from the same memory.

| set | run | Any360 ns (sum of a call of each) | ReXGlue ns | speed | geometric mean | B / allocations a call |
|---|---|---:|---:|---:|---:|---|
| baseline: empty function, same context copy and call | | 19.9 - 31.4 | | | | 0 / 0 |
| Mirror's Edge, 395 timed | 1 | 44,558.1 | 44,247.9 | 0.99x | 1.002x | 0 / 0 |
| | 2 | 44,007.5 | 43,779.6 | 0.99x | 1.001x | 0 / 0 |
| | 3 | 48,887.2 | 50,323.7 | 1.03x | 1.004x | 0 / 0 |
| | best of 3 per function | 43,301.4 | 43,066.0 | 0.99x | 1.001x | 0 / 0 |
| the 107 of them with vector instructions | best of 3 | 2,595.9 | 2,598.6 | 1.00x | 1.001x | 0 / 0 |
| Crackdown, 391 timed | 1 | 64,748.3 | 63,770.9 | 0.98x | 1.000x | 0 / 0 |
| | 2 | 74,847.1 | 75,199.4 | 1.00x | 1.006x | 0 / 0 |
| | 3 | 77,869.9 | 78,040.0 | 1.00x | 0.999x | 0 / 0 |
| | best of 3 per function | 63,147.1 | 62,769.7 | 0.99x | 1.000x | 0 / 0 |
| the 118 of them with vector instructions | best of 3 | 13,310.8 | 13,369.8 | 1.00x | 0.997x | 0 / 0 |

Parity. Crackdown's runs 2 and 3 are slower on both sides alike (other sessions' builds on the other cores). The
baseline rose from 7.3 - 9.4 ns (slice 2): a call copies the context, 2 KB larger with v32-v127.

Crackdown's three slowest functions, all with vector code, are 0.67x - 0.76x in every run (sub_82995698,
sub_8249DAF8, sub_82345378). Their two versions compile to the same machine code: `llvm-objdump` of both, addresses
left out, gives no difference (2,380, 2,351 and 893 lines). The gap is where the code and its data land, not what the
translation computes.

`Ctx` with v32-v127 and an existing native that keeps a context of its own (the XAudio reverb, `XAudioReverb`:
`Ctx` local, copied in and out of its leaf): `xdk_xaudio_reverb_bench` built from main dd25509 and from this branch,
alternated, 5 launches each, 3 measures a launch (`xaudio_reverb_ctx_ab.txt`). Native: 27.32 / 27.09 us a frame
(fastest), 32.99 / 33.86 (median); the model with its context in memory 86.82 / 85.24 (fastest). No cost seen: the
larger context costs nothing measurable there (its machine code was not compared).

## Choices

- The current recompiler's statements, not the older one's, where they differ: fused `vmaddfp` and double-precision
  dot products are the ISA's single rounding, the in-game binding is against the current runtime, and Crackdown's
  e2e set compares them.
- `PermutePs<imm>` instead of `_mm_permute_ps`: the latter is AVX; the titles build with SSE4.1, and simde turns it into
  the same shuffle there.
- `vspltw` with an element above 3 and `vrlimi128` with a mask above 15 are left out (`Unsupported`): ReXGlue writes an
  out-of-range immediate for them; no title has one.
- Vector words of a form not translated raise `Unsupported('vector <mnemonic>')`, so `why.py` ranks what to add next by
  name.

## Next

vmx128-2 (the handler's queue): `vupkd3d128` / `vpkd3d128`, `vslw128` and the shifts, `vcmp*fp` (and their record
forms, cr6), `vrsqrtefp` / `vrefp` (the hardware's estimate tables, as the current recompiler), `lvsl` / `lvsr`,
`vctsxs`, the unpacks and packs, `vmaxfp` / `vminfp`, `vupkhsb128` ...
