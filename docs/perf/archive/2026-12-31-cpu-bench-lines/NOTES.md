# 2026-12-31: rows for the instructions that had no time of their own

`cpu_flow_bench` (15 interleaved runs, twice, the whole table) and `cpu_instruction_bench` (101 runs, twice, `lfdux`
alone), lane R cores (mask 0x1000), Ryzen 7 7800X3D, built from the commit that adds this folder.

`tools/cpu_tested.py` now reads `cpu_flow_bench*.txt`. A row there counts for the instruction of its own name only:
not for the instruction it is a form of, nor for its forms.

Added rows:

- `beq-` `bne-` `blt-` `bge-` `bgt-` `ble-` `bso-` `bns-` `bdnz-` `bdz-`: the words with the "unlikely" hint. The
  translation and ReXGlue write the statements of the unhinted words, and `cpu_tested.py` cannot tell the two apart
  (one instruction id).
- `bdnzf` `bdnzt` `bdzf`: their rows are those of `2026-12-31-cpu-flow-bench`; no hinted word of theirs is named.
- `bctr (tail call)`, `bctrl`, `blrl`: the indirect call is a stand-in, so no dispatch is in the time
  (`cpu_dispatch_bench` times it).
- `twi`: `twi 31,r0,22`, which always traps: the time is the call into the harness's stand-in, not a title's trap
  handler. Conditional traps are still timed on the not-taken path only. In the generated code of the twelve titles
  read, every `twi` is `31,r0` but one (`twi 7,r0`, Fable II), which this row does not time.
- `lfdux`: added to `layer/cpu/tests/rexglue_statements.json` (word 7DAA44EE, `lfdux f13,r10,r8`, the one
  occurrence, in Split/Second), so `cpu_instruction_tests` compares it with ReXGlue too.

Differences under 0.26 ns are noise. No speed conclusion is drawn from these runs: the rows stay "open".
