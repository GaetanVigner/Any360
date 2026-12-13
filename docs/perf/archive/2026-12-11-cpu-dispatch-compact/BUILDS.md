# Binaries used by the in-game A/B

SHA-256 (first 16 hex digits) of every binary that differs between the two sides, taken before the A/B results were analysed.

| Title | Side | File | Size (bytes) | Built | SHA-256 |
|---|---|---|---|---|---|
| TDU | 8-byte table | tdu.exe | 54,366,208 | 12-11 03:56 | 64636516DA8D2054 |
| TDU | 4-byte table | tdu.exe | 54,477,312 | 12-11 04:02 | 06215F8D5815548B |
| TDU | both | rexruntime.dll | 10,673,152 | 12-11 03:36 | 3CFAEAFA4A0E3814 |
| Simpsons | 8-byte table | simpsons.exe | 75,303,424 | 12-13 02:56 | 9B4BE87A92250871 |
| Simpsons | 4-byte table | simpsons.exe | 75,472,896 | 12-13 03:25 | 4F72EFB38DB498BD |
| Simpsons | 8-byte table | rexruntimerd.dll | 20,436,992 | 12-13 02:56 | 274EE07AC3706160 |
| Simpsons | 4-byte table | rexruntimerd.dll | 20,441,600 | 12-13 03:25 | B080DF9D1EC86877 |
| WWE | 4-byte table (smoke only) | svr2009.exe | 48,480,768 | 12-11 05:22 | 9D8FE8276A9EFD58 |

The executables differ on both titles. Only the 4-byte executables contain the compact-table declaration string. The Simpsons rows are the builds against Any360 0.1.738 used by `ab_simpsons.txt`; the earlier Simpsons builds (12-11) were never measured.

TDU A/B label: **table format, 8 bytes vs 4 bytes, same patched runtime** (rexruntime.dll 3CFAEAFA4A0E3814 on both sides). The patch is opt-in per module, and the 8-byte side's generated code (tdu_init.cpp, tdu_pch.h) has no compact-table reference, so it runs the stock 8-byte call path. This A/B isolates the table format; the Simpsons A/B covers stock runtime vs patched runtime. The Simpsons fork builds its runtime in-tree, so there the two sides also use different runtime DLLs: the 8-byte runtime has no compact-table code (no `DeclareCompactFunctionTable` in the DLL or in its xmemory.h), while the 4-byte one exports it. The Simpsons A/B therefore compares the stock fork with the patched one.

The cold/warm microbench (`cpu_dispatch_bench`) runs both table formats from one binary, so it is not exposed to the stale-object problem.
