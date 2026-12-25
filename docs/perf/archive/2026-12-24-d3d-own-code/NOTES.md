# D3D natives against each title's own code

`table.txt` is the result, address by address, of the off-game test of the D3D natives on the titles' recompiled
functions (Any360 0.1.1298, 7c6dec23, 2026-12-24). It was kept in the function handler's scratch folder; it is copied here
because `db/native_proofs.json` gives it as the evidence of its `own_code` entries. Nothing was run again for this copy.

| Result | Rows | Meaning |
|---|---|---|
| proven | 642 | the calls compared gave 0 different |
| not bound | 147 | the calls compared gave 0 different; no title binds these getters |
| not reached | 9 | no call compared: not a proof |

The count of calls compared is in the row. The calls left to the title's code were not counted.
