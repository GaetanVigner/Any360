# 2027-01-01: the conditional, linked and absolute branch forms

`bc` with `l` and `a`, `bclr` with `l`, the `bcctr` forms that leave CTR alone and `b` with `a` are translated (the PEM's
`bx`, `bcx`, `bclrx`, `bcctrx`). A `bcctr` that decrements CTR is an invalid form and stays refused. LK sets lr whether
the branch is taken or not, from the PEM's text; its pseudo-code sets it only when taken, and no document at hand
settles between them: "unknown" in `isa_differences.json`.

Rows in `tools/flow_bench.py` (`BRANCH_FORMS`): one for each id whose encodings leave BO or BI's bit free, one for each
other code, whose time the other ids take (`tools/cpu_tested.py` `timed_as`). ReXGlue has builders for none of the
linked and absolute forms, and for the unlinked ones only where the disassembler gives the word a name it handles, so
most rows have no ReXGlue time.

`cpu_flow_bench`, the 97 new rows, 15 interleaved runs, twice, lane R cores; ns over the empty function, medians of the
rows' medians:

| rows | never taken | always taken | random |
|---|---:|---:|---:|
| unlinked (with a hand form), Any360 | 0.38 | 0.40 | 3.39 |
| the same, hand | 0.38 to 0.39 | 0.47 to 0.58 | 3.36 |
| linked, Any360 (no hand form, no ReXGlue) | 0.40 | 1.25 | 3.87 |

The unlinked forms are the host's compare and jump: Any360's time is the hand form's within the placement noise of a
run, and where ReXGlue has the row, its time too. Random conditions cost the misprediction. The linked forms add the lr
store and, when taken, a host call and return; up to 1.44 ns never taken, where the function that holds the call has a
frame. No limit is claimed and no x100: there is no work to remove beyond the branch itself. ARM needs nothing of its
own: plain C++ branches and calls.

freeze.txt: two bursts of 5 to 8 ms stops in the first run, one in the second; the medians of 15 runs do not move
between the runs.
