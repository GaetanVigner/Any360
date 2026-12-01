# 2026-12-01: binding, part 1: what a title needs to run translated functions

The infrastructure for a title to run Any360's translated functions in place of its recompiled ones, generic, built
and tested without a game launch: the translated code on the runtime's context, memory-mapped I/O, imports, indirect
calls, and a bind list. Nothing runs in a title yet; no instruction id is marked native (docs/CPU.md, "Binding" and
"Done").

Machine: cores 8-13 (`start "" /affinity 3F00`, `ninja -j 2`), shared with the other CPU batch sessions; clang 22.1
-O2 (RelWithDebInfo), Windows 11.

## The call boundary of a bound function

A translated function takes its callees' translations along. In a title, some of those callees are already replaced
(natives bound with `ANY360_XDK_BIND`, other overrides): a bound function running its own copy of such a callee would
undo that binding, and halving a bind list in game would then mean nothing. So `translate_tree` gained a bind mode:
with a bind list, only the callees in the list are translated, and a call to any other function becomes
`ANY360_CPU_CALL_EXTERNAL(ctx, base, <address>)`, which a title expands to its own `sub_<address>` (the weak symbol the
recompiled code defines and the title's overrides replace). A function is bindable when its own code translates.

## Parts

1. Context. The generated headers take `Ctx` from `ANY360_CPU_CONTEXT` (ppc_model's `Ctx` by default; `PPCContext` in a
   title) and `VReg` from the context's `v0`; `SaveGprLr` / `RestGprLr` / `SaveFpr` / `RestFpr` / `SaveVmx` / `RestVmx`
   are templates that reach registers by member (`GprOf`, `FprOf`, `VrOf`), PPCContext having no `Gpr()`. The test
   hooks (indirect calls, traps, imports) are templates too. `cpu_isa_tests_rex` and `cpu_e2e_tests_rex` compile the
   same tests with `ANY360_CPU_CONTEXT = PPCContext` (from the reference SDK's headers) and run each translated
   function through `Bridged<>` (tests/cpu_bridge.h): the test's context copied into a PPCContext member by member,
   the function run, every member copied back, also when the function leaves by the step bound's exception.
   `ANY360_CPU_VOLATILE_MEMORY` makes the generated loads and stores volatile (ppc_model's `volatile_memory`), as the
   runtime's `REX_LOAD` / `REX_STORE` are: a translated loop polling a word another thread writes reads it each time.
   The bind file defines it.
2. Imports. `tools/cpu_imports.py` writes the table of the 821 xboxkrnl / xam functions db/system_calls.json marks
   native, by (library, ordinal), with their export's name, and stops when one of them is not in exports.cpp.
   `any360/cpu/imports.h`: `ImportIndex(library, ordinal)` is `consteval` (a bound function calling an import
   any360::sys does not export does not compile), `CallImport<index>` finds the export by name in `kExports` once a
   call site and calls it on the caller's context. Every import the four titles use is in kExports (381 of 381).
   `cpu_imports_tests`: all 821 entries resolve, none twice, and `KeQueryPerformanceFrequency` through `CallImport`
   gives the export's result.
3. Indirect calls. In a title, `ANY360_CPU_CALL_INDIRECT` expands to the title's own `REX_CALL_INDIRECT_FUNC` (its
   function table at the image's end, its fallback `ResolveIndirectFunction`, `last_indirect_target`), so an indirect
   call reaches a bound translation or a recompiled function the same way a recompiled caller's does.
4. Memory-mapped I/O. The recompiler marks a register as holding an I/O base when `lis` loads 0x7FC8-0x7FCF or 0x7FEA
   (any other `lis` clears it), `oris` ors one in, `or` (`mr`) and `ori` copy the source's mark; a load or store of
   the forms it checks (the D / DS / X forms of lbz, lhz, lwz, ld, stb, sth, stw, std, stfs, stfd, the byte-reversed
   ones, stfiwx, and the X-form update stores) whose base is marked, or that an eieio follows, goes through
   `REX_MM_*`. `mark_mmio` does the same in function order, and those statements become `ANY360_CPU_MM_LOADn` /
   `ANY360_CPU_MM_STOREn`. Checked word by word against the recompiled code of Mirror's Edge (31 I/O accesses) and
   Crackdown (64): 0 disagreements. `tools/ppc_model.py` maps `REX_MM_*` to the same macros, so the functions with I/O
   accesses now enter the e2e sets, aimed at like the runtime hooks (`mm_`), and `cpu_e2e.py` checks that both
   versions of each function have the same I/O statements. The tests' device (cpu_hooks.h) keeps the runtime's
   shape: the address range tested at run time (0x7F000000-0x7FFFFFFF), the value as a register holds it, a 64-bit
   access as two 32-bit ones, any other address plain memory; each access folds into the hook trace both versions
   must match. ISA case `mmio`: a base set by `lis`, copied by `mr` and `ori`, cleared by an ordinary `lis`, the eieio
   rule, a 64-bit and a byte-reversed access.
5. Bind list. `tools/ppc_bind.py --title --list <addresses> --pch <title's generated header> --out` writes the
   translations of the listed functions (on PPCContext, volatile) and an `extern "C" sub_<address>(PPCContext&,
   uint8_t*)` override for each, which runs the translation on `TitleMemory(base)` (the runtime's offset of the
   physical view at 0xE0000000 included); the hooks expand to the title's runtime (any360/cpu/rexglue_bind.h: indirect
   calls, `REX_MM_*`, the global lock, the time base, `ppc_trap`, `CallImport`). A listed function that does not
   translate is left out and named. The CMake function `any360_cpu_bind(<target> TITLE LIST PCH)` adds it to a title.

Reservation sections without the global lock (347d58f, landed before this change) need
ANY360_CPU_GLOBAL_LOCK_STATE() on the title's runtime, which rexglue_bind.h does not define yet: `tools/ppc_bind.py`
translates with the global lock kept in those sections, as the title's recompiled code runs them, until the
runtime-hooks batch maps that read.

## Tests

Outputs after the rebase on 347d58f (reservation sections, translator extents 2) in this folder (`cpu_*_tests*.txt`, mask 0x3F00).

- `cpu_isa_tests`: 165 cases, 675,840 states, all match (the `mmio` case new). `cpu_isa_tests_rex` (PPCContext,
  volatile memory): the same 165 cases, all match.
- `cpu_e2e_tests` (Mirror's Edge): 475 functions (24,304 instructions) of 45,597, 337,216 runs, 1,112 I/O loads and
  1,511,160 I/O stores: all match. Crackdown: 480 functions (44,521 instructions), 479,616 runs, 1,402 I/O loads and
  1,661,584 I/O stores: all match.
  `cpu_e2e_tests_rex` (Mirror's Edge on PPCContext): all match.
- With volatile memory, `cpu_e2e_tests_rex` differs in 2 of the 450 functions (sub_82A59A30, sub_82B65CE0), only in
  which NaN a product or fused multiply-add returns when two of its operands are NaNs of different payloads (made-up
  data loads 0xFFFFFFFF words, and stores of halfwords make others): x86 returns its first source operand's NaN, and
  the compiler, free to commute a product, picks the operand order per build; the volatile loads change that choice.
  The title's own recompiled code has the same freedom, so a bound function and its recompiled version can return a
  different NaN in that case; the e2e on PPCContext runs without volatile memory, the instruction cases with it.
  After the rebase on vmx128-2 (whose e2e comparison counts NaN payloads apart), volatile memory gave 2715 such NaN
  payloads and still 2 functions differing (sub_82C36B28, sub_82D12460), now where a NaN of another payload flows on
  into a memory word or a value that is no longer a NaN (f6 a NaN in one version, 0x47BEBBCF00000000 in the other):
  the same compiler choice, carried past the NaN. The e2e on PPCContext stays without volatile memory.
- `cpu_bind_tests`: the e2e set's bind list (238 of its 475 functions, 10,931 instructions; their calls to the 237
  others go to the reference, as a bound function's go to the title's), 15,232 runs, 2,270 stopped at their bound,
  5,065,118 indirect calls, 730,614 import calls: all match the reference.
- `cpu_bind_compile`: that list (238 bound) as a bind file compiled against Mirror's Edge's own
  generated header (mirrorsedge_pch.h) and the runtime's headers: the overrides, the translations on PPCContext with
  volatile memory, and every hook on the runtime's macros. A wrong line in it is caught (checked by hand with an
  injected `static_assert`).
- `cpu_imports_tests`: 821 imports, all resolved to kExports (823 exports).
- `tools/test_ppc_translate.py`: the bind mode (a callee outside the list called as the title's own and not translated;
  a callee that is no function start makes the function unbindable).

## Benchmark (`cpu_e2e_bench_run1-3.txt`: `cpu_bind_bench 5`, the bench built on the bind list; mask 0x3F00)

The e2e set's bind list before the rebase on vmx128-2: the 225 bound functions (224 timed: for 1, no state ends within the bounds), each called
through a function pointer as the runtime's dispatch calls it (`REX_LOOKUP_FUNC` gives a function's pointer, the call
is indirect), the bound translation (its callees outside the list run the reference) against the reference, up to 16
states each, 64 rounds, fastest of 5, the versions without steps, on ppc_model's context.

| run | bound ns (sum of a call of each) | reference ns | speed | geometric mean of the 224 speeds | B / allocations a call |
|---|---:|---:|---:|---:|---|
| baseline: empty function, same context copy and call | 20.2 - 20.9 | | | | 0 / 0 |
| 1 | 19,636.0 | 19,672.3 | 1.00x | 1.002x | 0 / 0 |
| 2 | 20,567.3 | 20,336.2 | 0.99x | 0.999x | 0 / 0 |
| 3 | 22,905.4 | 21,199.6 | 0.93x | 0.998x | 0 / 0 |
| best of 3 per function | 18,274.4 | 18,303.1 | 1.00x | 1.000x | 0 / 0 |

Parity (1 function below 0.95x, none above 1.05x in the best of 3; run 3's total moved with the shared cores). The
time a bound call costs in a title (PPCContext, volatile memory, the title's own dispatch and hooks) is the in-game
measure's.

## What is ready for the in-game check, and what is not

Ready: a title's build adds `any360_cpu_bind(<target> TITLE <title> LIST <file> PCH <title>_pch.h)` with a list of
addresses (start with a handful the e2e set covers, then halve or double); the build names the functions it left out.
The bound functions run on the title's context and memory, call the title's own functions outside the list, its
function table for indirect calls, any360::sys for imports, and the runtime for I/O, the lock, the time base and traps.

Not covered yet, for the in-game handler to watch:
- The NaN choice above (two NaN operands of different payloads): the frame and the logs may differ there and nowhere
  else.
- Functions the translator leaves out (functions that run into the next one, the vector instructions not yet taken)
  cannot be listed; the tool says so.
- `ANY360_CPU_CALL_IMPORT` needs any360::sys's export; a title whose imports still run on the reference runtime would
  call any360::sys's instead for the bound functions only (the bind list should hold functions whose imports the title
  already binds to any360::sys, or none).
- `setjmp` / `longjmp` and exceptions crossing a bound function behave as in the recompiled code only if the title's
  runtime does not depend on the recompiled function's frame (not checked).

## Choices

- External callees through the title's own symbol, not the translation (the call boundary above).
- The indirect call as the title's `REX_CALL_INDIRECT_FUNC` rather than a table of Any360's: the table, the fallback and
  `last_indirect_target` are the title's by construction.
- The import table resolved at compile time by (library, ordinal) and at run time by name once a site: kExports is an
  array of names, and its order is not fixed.
- The test of the context bridges Ctx and PPCContext instead of making the whole test a template: the hand
  expectations, the reference and the comparison stay as they are.
