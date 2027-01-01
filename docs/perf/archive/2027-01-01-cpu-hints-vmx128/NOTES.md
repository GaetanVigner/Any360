# 2027-01-01: stream hints, isync, the VMX128 forms that had no time

`dst`, `dstt`, `dstst`, `dststt`, `dss`, `dssall` and `isync` are translated; `lvlxl128`, `lvrxl128`, `stvrxl128` and
`stvxl128` already were, and `lvsl128` / `lvsr128` already had cases: they get what they lacked. Cases: `isa_cases.txt`
(`stream_hints`, `vmx128_lru`), checked by `cpu_isa_tests`; the vector forms are also compared with the console's
reference by `cpu_instruction_tests`. No title known to Any360 has been run with them.

## Source of each

AltiVec = Motorola, AltiVec PEM, chapter 6. PEM = IBM, The Programming Environments Manual (pem8, 10 June 2003),
chapter 8.

| Instruction | Source | Translation |
|---|---|---|
| `dst`, `dstt`, `dstst`, `dststt` | AltiVec, `dst`, `dstst`: a hint to the cache | nothing |
| `dss`, `dssall` | AltiVec, `dss`: stops a stream's prefetch | nothing |
| `isync` | PEM, `isync` | a compiler barrier |
| `lvlxl128`, `lvrxl128`, `stvrxl128` | `vmx128.txt` of the reference SDK sources names them (the LRU forms); tested against the rule of `lvlx` / `lvrx` / `stvrx` | unchanged |
| `stvxl128` | AltiVec, `stvxl` | unchanged |

## `isync`

Translated to `__asm__ volatile("" ::: "memory")`: a compiler barrier, no instruction. The PowerPC idiom that uses it for
ordering is after a `lwarx` / `stwcx.` lock: compare, branch, `isync`, then the protected accesses, which must not start
before the lock is taken. The barrier keeps the C++ compiler from moving any memory access across it, volatile or not.
The processor needs nothing: x86-64 does not reorder a load with an earlier load, nor a store with an earlier load, and
`stwcx.` is a locked compare-exchange. `isync` does not order an earlier store before a later load (the PEM: the
accesses need not have been performed with respect to other processors; `sync` does that). Its other effect, fetching
the instructions again, has no meaning for recompiled code. Before this change the translator refused `isync`, and no
known title uses it: nothing weaker replaced anything.

## `dst` family

No operation, no prefetch: nothing to measure. The manual makes them hints with no effect on the program's results.

## The VMX128 LRU forms

Each gives the result of its plain form. `lvxl` and `stvxl`: the AltiVec PEM gives them the effect of `lvx` / `stvx`
and adds a hint that the quadword will probably not be needed again. `vmx128.txt` of the reference SDK sources names
`lvxl128`, `stvxl128`, `lvlxl128`, `lvrxl128`, `stvlxl128` and `stvrxl128` "... Indexed LRU" and gives their encodings,
not their effect: that `lvlxl128`, `lvrxl128` and `stvrxl128` move what `lvlx128`, `lvrx128` and `stvrx128` move is read
from the name and from `lvxl`'s rule, and no document at hand states it.

## Measured

`cpu_instruction_bench`, 15 interleaved runs, twice, lane R cores; 0 bytes, 0 allocations. ReXGlue has no statement for
any of these and there is no hand form. The hints and `isync` read 0 within the noise of a run (no instruction is
emitted). The others: `lvlxl128` 0.53 ns, `lvrxl128` 0.60, `stvrxl128` 4.96 to 4.98, `stvxl128` 0.20, `lvsl128` 0.33,
`lvsr128` 0.29 to 0.30. None of the memory rows is claimed at its limit: all open. `stvrxl128` is far from the others
and is the one to look at first.

`cpu_instruction_tests`' reference did not take the names `lvxl`, `lvxl128`, `stvxl` and `stvxl128`: with that fixed, these
four are compared with it too.
