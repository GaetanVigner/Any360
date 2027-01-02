# 2027-01-01: stvlx and stvrx without the byte loop

`stvlx`, `stvrx` and their 128 and LRU forms stored one byte at a time (up to 16 stores in a loop of a variable count).
They now do two overlapping stores of the largest size the byte count holds (8, 4, 2), or one byte, or nothing when
`stvrx`'s address is aligned. Exactly the same bytes are written, none beside them, nothing is read from guest memory.
The order of the stores and their width differ from the loop's; the console's unit is the same partial quadword store.
Cases: `store_partial_shifts` (every shift of `stvrx` and `stvlx`), `stvrx`, `stvewx_stvlx`, `vmx128_lru`, checked by
`cpu_isa_tests` and `cpu_isa_tests_rex`; `cpu_instruction_tests` compares the instructions with the console's reference.

## Measured

Lane R cores. `cpu_instruction_bench`, 15 interleaved runs, twice each side, ns an instruction, address 8 bytes into a
block, 0 bytes, 0 allocations:

| Instruction | ReXGlue | before | after |
|---|---:|---:|---:|
| `stvlx`, `stvlx128` | 4.82 to 4.90 | 5.64 to 5.73 | 0.62 |
| `stvlxl128` | 4.82 | 4.75 | 0.62 |
| `stvrx`, `stvrx128` | 6.43 to 6.47 | 4.85 to 5.02 | 0.62 |
| `stvrxl128` | none | 5.02 | 0.62 |

A fixed address is the best case for the branches. `varying_shift.cpp` (`stvrx` only, a call that is not inlined, 4,096
addresses, lowest of 15, clang -O2 -march=x86-64-v3, twice): fixed shift 8, loop 4.03 to 4.06 ns, sized 1.17 to 1.18;
random shift, loop 3.90 to 3.95 ns, sized 1.89.

## Limit

Not claimed: the bound is one store (0.5 cycle) and the code has up to three branches and two stores. Open.

ARM: the same code (unaligned stores and `rev` for the byte order); nothing NEON is needed. Not measured on ARM.
