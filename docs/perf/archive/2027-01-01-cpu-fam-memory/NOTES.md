# 2027-01-01: the memory family: cache hints, LRU partial vector forms, old names

Translated by this change: `icbi`, `dcbfl`. Given a test and a time (already translated): `lvlxl`, `lvrxl`, `stvlxl`, `stvrxl`.
Given their instruction's state by `tools/cpu_tested.py`: `la` (`addi`), `lm` (`lmw`), `lsi` (`lswi`). No title known to
Any360 uses any of them.

## Source of each

PEM = IBM, The Programming Environments Manual (pem8, 10 June 2003), chapter 8.

| Instruction | Source | Translation |
|---|---|---|
| `icbi` | PEM, `icbi`: invalidates an instruction cache block; no register or memory result | nothing |
| `dcbfl` | `dcbf` with L set, the local flush: PEM, `dcbf`, has no register or memory result; L is not in the 2003 PEM | nothing (the words were already taken as `dcbf`); listed under "unknown" (state `translated_unknown`) |
| `lvlxl`, `lvrxl`, `stvlxl`, `stvrxl` | no document names the forms without 128; listed under "unknown" (state `translated_unknown`) | as `lvlx`, `lvrx`, `stvlx`, `stvrx` (unchanged) |
| `la` | PEM: `la rD,disp(rA)` is `addi rD,rA,disp` | unchanged |
| `lm`, `lsi` | the POWER names of `lmw`, `lswi` | unchanged |

Translated code runs the title's functions as host code, not the guest's words in memory: a title that writes
instructions and then invalidates them with `icbi` is not served by the translator, with or without `icbi`.

## Left untranslated, listed under "unknown" in `isa_differences.json`

| Instructions | Why |
|---|---|
| `dcba` | the block's contents are undefined (PEM), the instruction is optional, nothing at hand says the console has it |
| `dcbi` | stores still in the cache are lost; which ones depends on the cache state (PEM) |
| `eciwx`, `ecowx` | a device named by EAR; nothing at hand says the console has one |
| `dclst`, `ldbrx`, `stdbrx` | no manual at hand has them (`core_instructions.pdf`, `altivec_instructions.pdf`, `vmx128.txt`) |
| `lq`, `stq`, `lfq`, `lfde`, `stfde` | other processors' instructions that share opcodes 56 and 62; no manual at hand has them |

`stfq` is already `not_xenon`.

## `tools/cpu_tested.py`

Two rules, for any family:

- an instruction with the same opcode and mask as one the encoding table lists before it is never named by a word
  (`find` takes the first row), so it takes that one's state. This gives `a`, `sub`, `subc`, `subi`, `subic` and `la`
  theirs;
- the words of `lmw` / `lswi` with rA among the registers loaded are invalid forms (PEM): they are left out of the
  sample that decides whether the translator takes a form (`lm`, `lsi`).

## `stwcx.` / `stdcx.`: unchanged

They lack three things; none is closed here.

- `differs`: the reservation is the thread's address plus a compare and swap of the value loaded
  (`any360/xdk/ppc_reservation.h`). A store of the same value by another thread is not seen, and the thread's own store
  of another value fails the conditional store. The console's rule needs every guest store to be seen: the translated
  stores, the natives', the system calls' and the device writes (GPU fences, audio). The candidate designs (estimates,
  nothing measured):
  - a version word per 128-byte granule, bumped by every store: a load, a shift and a write per guest store on the
    hottest path, and every writer outside the translator must bump it too;
  - write protection of the reserved page: exact for every writer on the host's processors, but a fault costs
    microseconds per conditional store, far over the 3.5 ns of today's pair.
  The own-store case alone needs no cross-thread state, but still a compare in every translated store.
- `unknown`: the granule and a store conditional to another address than the reservation's are undefined by the
  architecture. Only a console document or a measurement on the console closes it: the ceiling is `translated_unknown`.
- `bench`: `cpu_instruction_bench` leaves the two out on purpose (alone they hold no reservation);
  `cpu_reservation_bench` times the pair in a format `cpu_tested` does not read. A row of its own would not change the
  state while the other two stand.

## Measured

`cpu_isa_tests`, `cpu_isa_tests_rex` and `cpu_instruction_tests` pass. Two runs, 101 interleaved, one core of lot R
(`cpu_instruction_bench_run1.txt`, `_run2.txt`), `101 0x1000 lvlxl lvrxl stvlxl stvrxl dcbfl icbi lvlx lvrx stvlx stvrx`.

| Instruction | Any360, ns (run 1 / run 2) | ReXGlue |
|---|---|---|
| `lvlxl`, `lvrxl` | 0.53, 0.60 / 1.03, 1.16 | no form |
| `stvlxl`, `stvrxl` | 0.62, 0.62 / 0.81, 0.75 | no form |
| `dcbfl`, `icbi` | 0 (no code) | no form |

The two runs differ by up to 1.9x, `lvrx` included in ReXGlue's column: the second run's core ran slower, no ratio
between runs is claimed. No limit is claimed. ARM / NEON: nothing for the hints; the partial vector forms need what
`lvlx` / `stvlx` need.
