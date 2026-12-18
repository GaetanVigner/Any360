# crt-batch1: the C runtime's first batch, bound by instructions in every title

`xdk_crt_limit_bench` against Crackdown's recompiled code (models by `tools/crt_reference_models.py`), fastest of 7,
pinned to cores 0x0F00 under the lane-A lock, two runs of the final binary (`xdk_crt_limit_bench_run1.txt`,
`-run2.txt`; SHA-256 `ea664b791e4b1592`, built whole from source by clang++). The table takes each row's fastest of
the two. `division-run1.txt` / `-run2.txt`: the same bench before the parser's overflow test lost its division
(kept as the before of that change; run 1 was disturbed: call floor 2.1 ns on several rows, floor's own code 7.7 ns).

The "title's code" column is the original through the PowerPC ABI (the recompiled function and what it calls, on
the title's own image and locale); "Any360" is the native with every byte its handler writes below r1 (registers
saved, return address, back chain), as `any360/host/xdk_natives.h` writes them. Host = the host C library doing the
same parse on a host string (no guest memory, no frame, its own locale). 0 bytes and 0 allocations a call on every
side (`allocated per call 0.00 B in 0.0000 allocations over 13,406,064,434 timed calls`).

## New natives (none on main)

| Function | Measure | Title's code (ns) | Any360 (ns) | Speed | Host (ns) | Bound (ns) | Reachable |
|---|---|---:|---:|---:|---:|---:|---:|
| atoi | 1 / 4 / 9 digits | 29.4 / 37.9 / 52.9 | 13.3 / 14.9 / 19.1 | 2.2 / 2.5 / 2.8x | 8.8 / 10.6 / 14.6 | 1.2 | 25 / 32 / 44x |
| _atoi64 | 1 / 4 / 9 digits | 28.7 / 35.7 / 48.9 | 12.9 / 14.6 / 18.8 | 2.2 / 2.4 / 2.6x | - | 1.2 | 24 / 30 / 41x |
| strtol (base 16, end pointer) | 1 / 4 / 9 digits | 34.2 / 41.4 / 57.0 | 15.1 / 17.7 / 22.0 | 2.3 / 2.3 / 2.6x | 9.2 / 12.1 / 16.8 | 1.2 | 29 / 35 / 47x |
| strtol (edge strings, bases 0-36) | a call | 47.5 | 29.5 | 1.6x | - | 1.2 | 40x |
| isdigit (every character class) | a call | 2.24 | 1.43 | 1.6x | 0.14 | 1.2 | 1.9x |

## Natives of 2026-12-14, measured again with their handlers' frames

| Function | Measure | Title's code (ns) | Any360 (ns) | Speed | Bound (ns) | Reachable |
|---|---|---:|---:|---:|---:|---:|
| floor | a call | 4.20 | 2.47 | 1.7x | 1.19 (call floor) | 3.5x |
| ceil | a call | 4.00 | 2.42 | 1.7x | 1.19 (call floor) | 3.4x |
| unsigned 64-bit to double | a call | 3.32 | 1.88 | 1.8x | 1.19 (call floor) | 2.8x |
| memcpy_s | 1 byte / 1 MiB | 16.9 / 557,595 | 5.15 / 20,181 | 3.3 / 27.6x | 3.6 / 18,617 | 4.7 / 30x |
| memmove_s (destination above) | 1 byte / 1 MiB | 18.2 / 279,824 | 4.83 / 14,588 | 3.8 / 19.2x | 3.5 / 13,963 | 5.2 / 20x |
| _wcsicmp | 0 / 2048 elements | 7.98 / 8,670 | 4.61 / 314 | 1.7 / 27.6x | 3.8 / 49.3 | 2.1 / 176x |

memcpy_s, memmove_s and _wcsicmp now write their frames on the native side (they did not on 2026-12-14: those rows
skipped the bytes below r1), so their 1-byte times are about 1 ns above that archive's.

## 100x or limit

No row is 100x. Reachable (title's code / bound) is under 100x on every row but _wcsicmp's long strings, so 100x is
out of reach there; but a row counts as at its limit only when the native is within 1.5x of the bound
(tools/perf_index.py), and by that rule:

- at the limit: memcpy_s and memmove_s (66-100% of the bound), isdigit (84%);
- open: floor, ceil, unsigned 64-bit to double (48-63% of a bound that is only the call floor), _wcsicmp from 7
  elements up (15-36%; 176x reachable at 2048 elements, as on 2026-12-14), and the parsers (5-9%).

The parsers' bound is the call floor alone: the bandwidth floor is 0 and the bound has no term for the parse itself
(a table load and a multiply-add a character), so it understates what they must do. They are 2.2-2.8x faster than
the title's code and the host's atoi/strtol are still 1.3-1.6x faster than them: the native reads each character's
class from the title's locale table in guest memory (big-endian words), checks the string, the locale and the end
pointer against the GPU's register window and the frame, and writes the core's frame (9 registers, the return
address, the back chain) on every call; the host's does none of that. Left open for a later pass (a bound with the
parse's own work, then the per-call checks).

## What changed in the parser while measuring

- The overflow test of each digit was `value > max / base || (value == max / base && digit > max % base)` (a division
  a call); it is now the multiply and add with overflow checks, the same condition. atoi 9 digits 22.0 -> 19.1 ns,
  6 digits 18.4 -> 16.2, strtol base 16 9 digits 23.1 -> 22.0, 1-2 digits unchanged (`division-run2.txt` against
  the final runs). Tests unchanged and passing.

## Bound by instructions

`tools/xdk_crt.py` finds each function in a title's generated code by the SHA-256 of its normalized instructions
(`tools/xdk_crt_signatures.json`), reads from the body what its native needs (the character class's locale and
bits, the strtol core's locale word and first saved register), and binds the entries that only move arguments into
a bound core (atoi, strtol, strtoul, _atoi64, _strtoi64, _strtoui64) with their arguments worked out through the
moves. CMake: `any360_bind_xdk_crt(<target> <generated> [<addresses left out>])`. Found today: Crackdown 18 (17 while it keeps its own ceil), The
Simpsons Game 27, Test Drive Unlimited 27, Forza Motorsport 2 11, Mirror's Edge 10, Call of Duty: Black Ops 8, SvR
2009 8, Far Cry 3 8, Fable II 3, Split/Second 0.

They run only with `--any360_xdk_unchecked=true` until their in-game check (`--any360_xdk_verify=true`, 0
different); with it off the title's own code runs.

## Names fixed

Crackdown 0x82AB61E0 is `_wtoi` (wide), not `_atoi64`: its core reads 16-bit elements. `_atoi64` is 0x82AB5EB8 ->
0x82AC48F0 (`_strtoi64`) -> 0x82AC4618 (its core). 0x82ABC890 is `wcstol`. docs/perf/crt-unnamed-crackdown.md
regenerated.

## Tests (`tests.txt`)

- `xdk_crt_tests`: 5,979,885 checks, 0 failing (the parsers against `reference::Strtol` / `Strtoi64`, branch by
  branch transliterations of the cores, on edge strings in every base 0-36 and invalid ones, flags 0/1/2, with and
  without an end pointer, 300,000 random strings on random tables, the end pointer aliasing the string or the frame;
  the character classes over 256 characters and far indexes for 7 masks).
- `host_xdk_crt_tests`: 597,842 checks, 0 failing (each handler through its registers on a guest arena, every byte
  compared; calls declined and the switch off run the title's code with nothing written; verify and bench modes,
  with a stand-in original that leaves the same bytes, one that leaves another back chain or r3 (counted different),
  and atoi's original re-entering the bound core).
- `xdk_crt_limit_bench` check mode, now a suite test (`xdk_crt_limit_bench_check`): 0 different, the frames below r1
  compared with the title's code for memcpy_s, memmove_s, _wcsicmp and the parsers.
- `tools_xdk_crt_tests` (tools/test_xdk_crt.py): the recognizer on generated sources written by the test.
- `host_xdk_crt_bindings`: Crackdown's generated bindings compiled against the handlers in the suite build.
