# The families after the C runtime in Forza 2, Fable II and Far Cry 3: what a native can gain (2026-12-18)

Static call sites of each library family in the three ports' generated code (functions matched by their mnemonics
to the reference titles' library ranges, `library_scan.py`):

| Title | C runtime | D3DX and XGraphics | D3D runtime | XAPI | Audio |
|---|---:|---:|---:|---:|---:|
| Forza Motorsport 2 | 3628 | 2767 | 1660 | 617 | 433 |
| Fable II | 6124 | 23063 | 1893 | 724 | 318 |
| Far Cry 3 | 5961 | 2009 | 1477 | 1005 | 2143 |

## XAPI: the Win32 wrappers

The most called XAPI functions are Win32 wrappers over kernel calls Any360 already runs natively. FC3 and Forza 2:
CloseHandle (NtClose), SetEvent (NtSetEvent with r4 = 0), ResetEvent (NtClearEvent), ReleaseSemaphore
(NtReleaseSemaphore), CreateEventA (NtCreateEvent). Each one calls the import, then turns the status into a BOOL
(on failure, the title's SetLastNTError helper). The most called XAPI function of Fable II and FC3 (93 and 96 sites,
18 instructions) calls the second slot of a function table a global points to. The title can replace that table
(two writers in FC3), so the indirect call is all the work and a native has nothing to remove.

`xapi_wrapper_harness.cpp` compiles FC3's recompiled SetEvent and ResetEvent (from the port's generated code, not
kept here) against a stub import (`xapi_wrapper_run.txt`, fastest of 7, 20M calls, cores 8-11):

| Wrapper | Wrapper + stub import ns | Stub import alone ns | The wrapper's own work ns |
|---|---:|---:|---:|
| SetEvent -> NtSetEvent | 6.34 | 1.15 | 5.19 |
| ResetEvent -> NtClearEvent | 6.23 | 1.09 | 5.15 |

A native wrapper still has to call the kernel function. Any360's NtSetEvent and NtClearEvent take 2.38-2.42 ns
(2026-12-18-dispatcher-watch). So the original costs about 5.2 + 2.4 = 7.6 ns and no native can go below 2.4 ns:
3.2x at most, and 100x is out of reach. The real gain is about 5 ns a call on the 250-350 sites of these wrappers.
Not bound in this change: a binder that recognizes the shape and resolves the import (one native, parameterized by the
import) is the next step if that gain is wanted.

## The C runtime's next most called functions

What follows memcpy, memset and `_stricmp` in FC3 and Fable II is the math library, all straight-line floating-point
code once recompiled:
- cos, then sin (56 instructions each, a polynomial after range reduction: FC3 290 and 252 sites, Fable II 220 and 162);
- pow (313 instructions, FC3 245);
- a floor build made of fsel (15 instructions, FC3 194, Fable II 135);
- atan2, fmod, tan.

A native that keeps the original's exact results computes the same polynomial with the same operations, which the
recompiled code already does as host floating-point. These are not 100x candidates either: the speed-ups found so
far come from recompiled code that is slow for its work (byte loops, misaligned copies, lock-heavy system calls), not
from the most called functions.

## D3DX and XGraphics

The family's most called matches are not D3DX math. They include:
- a variadic trace function (level check, 1 KiB format buffer: Forza 2 150 sites, Fable II 1270);
- an allocator wrapper with assertion lines;
- short constructors that are likely game code matched by their mnemonics.

The range-based census overcounts this family. Each function has to be identified before any port.

Ranking by measured in-game time per function, not by static call sites, is what finds the next 100x candidates.
