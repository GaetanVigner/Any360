# 2027-01-01: renamed, simplified, supervisor and undocumented integer ids

`cpu_isa_tests` and `cpu_isa_tests_rex` pass (case `renamed_forms` included). Times below.

## Translation

No translation changed: the translator took every one of these words already.

- `rotld`, `crclr`, `crset`, `crmove`, `crnot`, `db8cyc`, `db10cyc`, `db12cyc`: case `renamed_forms` of
  `isa_cases.txt` and rows of `tools/flow_bench.py`. Timed by the runs archived here.
- `a`, `sub`, `subc`, `subi`, `subic`, `cmp`, `cmpi`, `cmpl`, `cmpli` (and `la`): no word is named by them;
  `tools/cpu_tested.py` gives them what `addc`, `subf`, `subfc`, `addi`, `addic` and the compares have.
- Not translated: `rfi` (`isa_differences.json`, differs: the PEM makes it illegal on a 64-bit processor, the
  translator refuses the word). Listed as unknown: `attn`, `hrfid`, `popcntb`, `rac`, `rfid`, `sc`,
  `svca`, `slbia`, `slbie`, `slbmfee`, `slbmfev`, `slbmte`, `tlbia`, `tlbie`, `tlbiel`, `tlbld`, `tlbli`, `tlbsync`,
  `tlbsxe`, `tlbwe`, `tlbwehi`, `tlbwelo`.

## Measured

Two runs, 15 interleaved, one core of lot R (`cpu_flow_bench_run1.txt`, `_run2.txt`):
`cpu_flow_bench 15 0x1000 rotld crclr crset crmove crnot db8cyc db10cyc db12cyc`.

- `rotld` 0.21 / 0.46 ns, `crclr` 0.23 / 0.13, `crset` 0.14 / 0.15, `crmove` 0.21 / 0.20, `crnot` 0.26 / 0.26; the hand
  forms (`rolq`, byte moves) are within the spread of the runs.
- `db8cyc`, `db10cyc`, `db12cyc`: 0.01 to 0.07 ns, no code.

ReXGlue has no statement for these names, so no ratio. Every time is under 0.5 ns over the empty call and close to the
bench's resolution; no limit is claimed. x86-64-v3, nothing of it needs a NEON form of its own.
