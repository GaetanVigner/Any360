# Bench v2 load scene (2026-12-08/09, Any360 0.1.585 + the load scene, rebased on 9dbd52d)

## The scene

`--bench v2 --scene load` runs the city plus 16 rounds of the calls titles make while loading, before the city's first
frame: 56 calls and 55 checks a round, 880 checks, 0 wrong. The ctest is any360_bench_load.

| Group | Calls a round | What it checks |
| --- | --- | --- |
| config, region, language, modules | 9 | ExGetXConfigSetting (5 settings), XGetGameRegion, XGetLanguage, XamGetSystemVersion, XexGetModuleHandle("xam.xex") |
| video mode and display | 5 | XGetVideoMode, VdQueryVideoMode, VdQueryVideoFlags, display info, gamma |
| user and profile | 9 | sign-in state, XUID, name, privilege, sign-in info, XamUserReadProfileSettings (size query, then values) |
| XMsg and notifications | 9 | XMsgInProcessCall, XMsgStartIORequest(Ex) with and without an overlapped, cancel, notify listener + XNotifyGetNext, NtClose |
| a save through XamContent | 11 | device state, XamContentCreateEx, NtCreateFile/NtWriteFile (256 bytes) on save:, close, enumerator + XamEnumerate, XamContentDelete |
| file and folder queries | 13 | NtOpenFile, NtQueryInformationFile (5, 34, 99), NtQueryVolumeInformationFile (5, 4), flush, NtQueryDirectoryFile with a pattern, a missing file |

The save goes to `<cache>\load_content`, which the title runner creates and removes around the run.

## Cost (ns a call, 16 rounds)

| Group | Lane A | Small lane |
| --- | --- | --- |
| config | 160 | 4659 (one cold first call; 160 warm) |
| video | 68 | 68 |
| user | 1443 (one cold first call; ~125 warm) | 130 |
| XMsg | 162 | 171 |
| save through XamContent | 498634 | 500561 |
| file and folder queries | 33323 | 32400 |

A round takes 5.2-6.0 ms, almost all of it the save's host disk I/O (create, write, enumerate, delete a folder).
The title's first frame comes 96-100 ms after its start with the scene, against 7-9 ms for the city.

## Frame (--scale 2, uncapped, 1200 frames)

| Lane | Variant | FPS | median ms | 10% low | 1% low | CPU % of a core (of allowed) | GPU % | private MB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A (0xFF, NVIDIA), 3 v 3 | city | 812.3 | 1.2 | 639.6 | 550.8 | 345 (43) | 19 | 999 |
| A (0xFF, NVIDIA), 3 v 3 | load | 820.6 | 1.2 | 651.5 | 561.6 | 335 (42) | 19 | 1000 |
| small (0x3, Radeon), 2 v 2 clean | city | 169.4 | 5.9 | 150.5 | 133.8 | 145 (72) | 100 | 943 |
| small (0x3, Radeon), 2 v 2 clean | load | 169.5 | 5.9 | 150.7 | 134.1 | 148 (74) | 100 | 941 |

Lane A rank test (3 v 3): FPS z -0.65, 10%/1% lows z -0.22 / -0.22. No difference: the scene's cost is before the
first frame.

The lane A runs 4-5 died because the bench scripts were removed from the scratchpad mid-run, and a full 5 v 5 rerun is
waiting for the lane lock. Small-lane runs 1-3 (in small/, rank-all.txt) overlapped another session's game run on the
same machine: 30-72 FPS with the GPU at 11-49%. Only runs 4-5 are clean (metrics-clean.txt).
