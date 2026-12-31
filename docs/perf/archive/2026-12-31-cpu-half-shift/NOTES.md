# vslh, vsrh, vsrah, vrlh: Codex's kernels (lot codex-cpu-01)

`layer/xdk/include/any360/xdk/ppc_half_shift.h` and `cpu_half_shift_tests.cpp` are commit f350b9ef of `codex/cpu-01`,
unchanged. Source of the rule: Motorola's AltiVec Technology Programming Environments Manual Rev. 3, section 4.2.1.5,
tables 4-5 and 4-6 (each halfword by the low four bits of its own count).

The x86 form stays `ppc_vector_integer.h`'s AVX2 one, unchanged; AVX-512 is refused (no x86 target machine has it).
The header is for AArch64 only: no build includes it outside these tests (the translator's context is x86).
**Its NEON form has run on no ARM machine**: it was only cross-compiled (`clang++ --target=aarch64-linux-gnu -S`,
2026-12-31, exit 0, `ushl` / `sshl` in the output).

`cpu_half_shift_tests` runs the header's x86 form (SSE2 under the x86-64-v3 flags) and `cpu_half_shift_vector_tests`
the AVX2 forms, each over all 65,536 halfwords, 16 counts, 8 lanes and 2 patterns of upper count bits against one
model. `cpu_half_shift_compare_tests` compares the two directly: every count in every lane with the upper count bits
clear and set, and 1,048,576 pairs of random registers.

Times: none taken for this change. Codex's measurements (its own harness, not archived here) are in
`coordination/lots/codex-cpu-01.md`.
