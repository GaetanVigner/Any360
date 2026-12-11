# Indirect call dispatch: the limit

Each row: the 4-byte table (Any360) against the floor of the same call with its host function already in a
register (`host pointer call (no table)`): no guest-to-host translation at all. That floor cannot be reached:
the guest keeps 32-bit guest addresses in its vtables and registers (it reads, compares and stores them), so
a call through a guest address needs one dependent load from a guest-to-host table. The ceiling over the
reference is reference / floor, under 100x in every row; the table load is what remains above the floor.
Medians over the runs of this folder; cycles at the core clock measured in each run.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---|---|---|
| Indirect call dispatch (bctr / bctrl) | crackdown, 1 targets, register, table in cache | 1.247 | 1.018 | host pointer call, 5.0 cycles; 4-byte table 6.1, 8-byte 6.1; ceiling 1.21x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 1 targets, vtable, table in cache | 1.442 | 1.241 | host pointer call, 6.1 cycles; 4-byte table 7.1, 8-byte 7.1; ceiling 1.16x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 1024 targets, register, table in cache | 7.455 | 5.477 | host pointer call, 26.9 cycles; 4-byte table 36.6, 8-byte 39.2; ceiling 1.46x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 1024 targets, vtable, table in cache | 11.167 | 5.965 | host pointer call, 29.3 cycles; 4-byte table 54.8, 8-byte 54.1; ceiling 1.85x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 16 targets, register, table in cache | 6.227 | 5.284 | host pointer call, 25.9 cycles; 4-byte table 30.5, 8-byte 32.9; ceiling 1.27x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 16 targets, vtable, table in cache | 9.070 | 5.777 | host pointer call, 28.3 cycles; 4-byte table 44.5, 8-byte 43.2; ceiling 1.52x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 65536 targets, register, table in cache | 8.590 | 5.523 | host pointer call, 27.1 cycles; 4-byte table 42.1, 8-byte 44.5; ceiling 1.64x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 65536 targets, vtable, table in cache | 13.079 | 6.036 | host pointer call, 29.6 cycles; 4-byte table 64.1, 8-byte 62.6; ceiling 2.12x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 1 targets, register, table in cache | 1.238 | 1.025 | host pointer call, 5.0 cycles; 4-byte table 6.0, 8-byte 6.0; ceiling 1.21x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 1 targets, vtable, table in cache | 1.449 | 1.238 | host pointer call, 6.0 cycles; 4-byte table 7.1, 8-byte 7.0; ceiling 1.17x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 1024 targets, register, table in cache | 7.436 | 5.527 | host pointer call, 26.9 cycles; 4-byte table 36.2, 8-byte 39.3; ceiling 1.46x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 1024 targets, vtable, table in cache | 11.148 | 5.933 | host pointer call, 28.9 cycles; 4-byte table 54.3, 8-byte 54.1; ceiling 1.87x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 16 targets, register, table in cache | 6.290 | 5.323 | host pointer call, 25.9 cycles; 4-byte table 30.6, 8-byte 32.8; ceiling 1.27x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 16 targets, vtable, table in cache | 9.051 | 5.748 | host pointer call, 28.0 cycles; 4-byte table 44.1, 8-byte 43.0; ceiling 1.54x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 65536 targets, register, table in cache | 8.678 | 5.529 | host pointer call, 26.9 cycles; 4-byte table 42.2, 8-byte 44.1; ceiling 1.64x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 65536 targets, vtable, table in cache | 13.112 | 6.042 | host pointer call, 29.4 cycles; 4-byte table 63.8, 8-byte 62.5; ceiling 2.13x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 41219 targets (the title's entries), register, table from DRAM | 17.627 | 5.713 | host pointer call from DRAM-cold guest data, 27.9 cycles; 4-byte table 86.1, 8-byte 96.6; ceiling 3.46x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 41219 targets (the title's entries), vtable, table from DRAM | 33.887 | 11.084 | host pointer call from DRAM-cold guest data, 54.1 cycles; 4-byte table 165.5, 8-byte 171.4; ceiling 3.17x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 65536 targets (uniform), register, table from DRAM | 17.188 | 5.713 | host pointer call from DRAM-cold guest data, 28.0 cycles; 4-byte table 84.3, 8-byte 97.3; ceiling 3.47x |
| Indirect call dispatch (bctr / bctrl) | crackdown, 65536 targets (uniform), vtable, table from DRAM | 34.131 | 11.084 | host pointer call from DRAM-cold guest data, 54.4 cycles; 4-byte table 167.4, 8-byte 175.4; ceiling 3.22x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 53832 targets (the title's entries), register, table from DRAM | 18.311 | 5.664 | host pointer call from DRAM-cold guest data, 27.6 cycles; 4-byte table 89.3, 8-byte 97.4; ceiling 3.53x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 53832 targets (the title's entries), vtable, table from DRAM | 34.424 | 10.986 | host pointer call from DRAM-cold guest data, 53.6 cycles; 4-byte table 168.0, 8-byte 175.1; ceiling 3.27x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 65536 targets (uniform), register, table from DRAM | 17.676 | 5.664 | host pointer call from DRAM-cold guest data, 27.6 cycles; 4-byte table 86.2, 8-byte 98.8; ceiling 3.58x |
| Indirect call dispatch (bctr / bctrl) | mirrorsedge, 65536 targets (uniform), vtable, table from DRAM | 34.180 | 10.986 | host pointer call from DRAM-cold guest data, 53.6 cycles; 4-byte table 166.7, 8-byte 175.7; ceiling 3.28x |
