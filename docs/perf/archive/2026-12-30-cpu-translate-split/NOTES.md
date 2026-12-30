# The PowerPC translator split by family (2026-12-30)

`tools/ppc_translate.py` (2,019 lines) is now the command and the names other tools import; the translator is in
`tools/ppc/`, one module a family of `db/instructions.json`: `integer`, `compare`, `branch`, `memory`, `floating`,
`vector`, `system`; `instruction` asks each family for a word's statements, `flow` holds the control flow (extents, jump
tables, helpers, imports, calls), `common` what they share. The code was moved by a script, line for line; nothing it
writes changes.

- `li` / `lis` are in `integer` with `addi` / `addis`, whose encodings they are; the database lists them under load / store
  (its families go by the mnemonic's first letters).
- `KEEP_GLOBAL_LOCK` lives in `ppc.flow`, beside the function that reads it.
- The CMake commands that translate depend on every file of `tools/ppc`, not only on `ppc_translate.py`.

## Before against after

| Check | Compared | Different |
|---|---:|---:|
| the instruction cases, `isa_cases.txt` (196 cases), the header | 1 file | 0 |
| the same with `--keep-global-lock` | 1 file | 0 |
| the scalar benchmark's blocks (130), the header | 1 file | 0 |
| Mirror's Edge, every `.pdata` function (`functions.py`) | 41,515 (3,097,318 instructions) | 0 |
| Crackdown | 27,476 (2,478,500 instructions) | 0 |
| Call of Duty: Black Ops | 14,122 (1,204,092 instructions) | 0 |
| single words (`diff_words.py`) | 14,914,312 | 0 |

A word is compared on every field of `Instruction`, and on the refusal's text when it is refused. The words are every
primary opcode with every value of the low 11 bits, under about 90 operand draws each, then every distinct word of the
three images. A function is compared on the SHA-1 of its text (12 of the 83,113 are refused, with the same text).

`test_ppc_translate.py`, `test_ppc_discover.py` and `test_cpu_e2e.py` pass. Built through CMake (RelWithDebInfo), the header
it generates is the old one byte for byte; `cpu_isa_tests`, `cpu_isa_tests_rex`, `cpu_scalar_exact_tests`,
`cpu_scalar_fma_tests` and `cpu_scalar_vex_isolation` pass. No time changes: the C++ is the same.
