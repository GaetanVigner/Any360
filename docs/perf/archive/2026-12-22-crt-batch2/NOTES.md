# crt-batch2: the C runtime's second batch, bound by instructions in every title

## What was picked, and why

Ranked by calls: Crackdown's measured calls where it has them (`titles/crackdown/hot_functions.csv`: floor 18,010
a second, the asin / acos core 5,619, pow 2,499; the C runtime is 0.3-0.5% of its CPU), else the static call sites
of each function in the seven titles' generated code (Crackdown 595 functions in the runtime's range, The Simpsons
Game 1,091, Test Drive Unlimited 762, Black Ops 359, Mirror's Edge 389, Split/Second 354, SvR 2009 371), each
build grouped with its peers in other titles by its normalized instructions (tools/xdk_crt.py's digest). Leaves
first (string, memory, math, conversion); what wraps a system call, the heap, the thread's data or stdio locks is
left to any360::sys.

New functions (none native before):

| Function | Titles (static sites) | Why |
|---|---|---|
| asin / acos core (and acos, its entry `li r4,1; b core`) | Crackdown 0x82AB65F0, Mirror's Edge 0x829E5F50, Split/Second 0x888BD7A0, SvR 2009 0x8257CB30 (acos 279 sites in 7 titles) | Crackdown's second most called runtime function measured (5,619 calls a second); asin's operations with acos's ends |
| exp (the build of 55 instructions) | Black Ops 0x825FB670, Mirror's Edge 0x829E5BA8, Split/Second 0x888BDEE0, SvR 2009 0x82581368 (156) | a leaf on its table, four titles |
| wcschr | Crackdown 0x82AB9D58, Mirror's Edge 0x829E8420 (121) | a leaf, the same instructions in both |
| wcsstr | Crackdown 0x82ABCFB8, Mirror's Edge 0x829E5E18 (100) | a leaf, the same instructions in both |
| strlen (the build that reads words, 31 instructions) | Crackdown 0x82AC3D40, The Simpsons Game 0x82A3EB40, Split/Second 0x888BDC20 (46) | a leaf; the bytes CrtStrlen already gives |

New builds of natives already there (the same operations; their own signatures, bound under the same gated kinds):

| Function | New builds (static sites) |
|---|---|
| floor | Mirror's Edge 0x829E59A8 (246), Split/Second 0x888BD968 (117), SvR 2009 0x8257E470 (16), The Simpsons Game 0x82A3D790 (49) |
| ceil | Black Ops 0x825FAC10, Mirror's Edge 0x829E6438, Split/Second 0x888BCD80, SvR 2009 0x8257E258 (147) |
| unsigned 64-bit to double | the build of 10 instructions: The Simpsons Game 0x82A426F0, SvR 2009 0x8257E230, Test Drive Unlimited 0x82646760 (105) |

Each new floor and ceil build was read from its title's image: the same two constants as Crackdown's (1.0 and 1e18,
`consts.py` output in this folder's tests.txt). Their bodies differ from Crackdown's only in the displacements off
their lis bases, which the digest keeps, hence one signature a title.

Left out, with their static sites:

- the printf family: the sprintf / sprintf_s / swprintf / _snprintf / _vsnprintf wrappers (TDU 0x8263FB40 773 sites,
  the Mirror's Edge / Split/Second / SvR group 712, The Simpsons Game 0x82A3F080 608, Crackdown sprintf_s 319,
  swprintf 170, Black Ops' two) all reach _output_l (Crackdown 0x82AC4C50, 735 instructions; floats through
  _cfltcvt): the most called runtime code not native, and the next batch's first item. Not a leaf: a formatter
  whose every conversion (integers, %s and %ls, the floats' digits) must be bit-exact, and a stream (_iob) under its
  lock in the file variants. Too big for this batch to be done right;
- atexit (3,635 sites), _errno / __doserrno (1,886, the thread's data), free / malloc (the heap), _fileno / _lock /
  _unlock / _flsbuf (stdio's locks), rand / strtok (the thread's data), qsort (a guest callback), _invalid_parameter
  (757, the report and the bugcheck): any360::sys's or not leaves;
- __iob_func (509 sites, 7 titles): three instructions returning an address, already at the call floor;
- __chkstk (261 sites, 6 titles): nine instructions, one load a 4 KiB page of the frame, at the call floor;
- _fpclass (418): through _sptype (native) and a 96-byte frame; next batch;
- Mirror's Edge's _wcsicmp build on ASCII (0x829E3F60, 477 sites, Mirror's Edge only): needs its own gated kind
  (the _wcsicmp kind is checked in game and on by default); next batch;
- the newer builds of sin, cos, atan2 and log (Mirror's Edge, Split/Second, SvR 2009, Black Ops, TDU): new natives
  of their own (different instruction orders, so different roundings to prove); next batch;
- Crackdown's atan (13 sites), fmod (34), log: Crackdown only.

## What was written

- Natives (layer/xdk): `CrtWcschr`, `CrtWcsstr` (crt.h), `CrtAsinAcos`, `CrtExp` (crt_math.h); the strlen build that
  reads words runs `CrtStrlen`, the new floor / ceil / 10-instruction unsigned 64-bit to double builds run
  `CrtFloor`, `CrtCeil`, `CrtUint64ToDouble`. Each has its reference model (crt_reference.h: `StrlenWords`, `Wcschr`,
  `Wcsstr`; crt_math_reference.h: `CrtAsinAcos`, `CrtExp`, `FloorFsel`, `CeilFsel`, `Uint64ToDoubleShort`), the
  operations of the title's instructions in their order.
- Handlers (layer/host/rexglue xdk_natives.h): `CrtStrlenWordsNative`, `CrtWcschrNative`, `CrtWcsstrNative`,
  `CrtAsinAcosNative`, `CrtExpNative`, each a kind of its own, gated by `any360_xdk_unchecked` (the in-game check has
  not run): the existing kinds that are on by default take no new build.
- Recognition (tools/xdk_crt.py): 15 signatures (tools/xdk_crt_signatures.json), the asin / acos core and exp with
  their table read from the build's instructions (`table_base`: r11 at the first load through it). The TDU and Black
  Ops acos cores are not recognised: the recompiled code merges them with the function after them (164 and 205
  instructions), so no digest of the core alone exists there.
- `CrtAsinAcos` declines a NaN: the first e2e check found Crackdown's core giving a positive NaN for the signalling NaN
  0xFFF4000000000001 where the native gave a negative one (which NaN an operation keeps is the order the compiler
  gave its operands). The check (`xdk_crt_limit_bench check`) was the failing test; the NaN now goes to the title's
  code, like exp's.
- `CrtWcsstr` scans for the needle's first two elements together, 8 places a block (`SkipBlocks` on the string and
  the string two bytes on), then compares the needle at each place both match.

## strchr in Fable II (asked during the batch)

Fable II left strchr (82CA3980) to its own code: its in-game bench (Any360 0.1.983, Radeon, walking in Bowerstone,
`out/build/logs/fable2_001.log` of its checkout) gave 37.2 ns a call for its own code against 63.0 for the native
over 21,235 calls. By the size of the result (`PureWork`: the found byte's index, 0 when the byte is the first or is
not there):

| class | calls | own code (ns) | native (ns) |
|---|---:|---:|---:|
| 0 (found at the first byte, or not found) | 11,843 | 41.3 | 95.4 |
| 1 | 7,044 | 19.4 | 10.8 |
| 2-3 | 44 | 19.5 | 11.6 |
| 4-7 | 726 | 21.7 | 14.4 |
| 8-15 | 1,552 | 93.3 | 77.1 |
| 16-31 | 26 | 94.4 | 37.5 |

The most frequent sizes: 0 (11,843), 1 (7,044), 10 (1,312), 6 (426). Fable II's strchr has Crackdown's instructions
(only the branch targets differ), so `xdk_crt_limit_bench` on Crackdown's code is the same function. The whole loss is
class 0. The batch-1 native read the string's first 32 bytes as two unaligned 16-byte blocks: a string whose first
byte sits in the last bytes of a cache line made it read the next line, which the title's byte loop never reads
when the first byte stops it; in game those lines are cold (the own code's class-0 calls already cost 41 ns, a miss).
`CrtStrchr` now reads aligned 16-byte blocks, the first one holding the first byte with the bytes before the string
dropped: no block reads a line past the one that stops it, and no page check is needed (an aligned block stays in its
page and in the plain span, whose ends are 16-byte aligned). The bench adds strchr found at the first byte, strings
in cold memory (44 MB, shuffled, the first byte in a line's last 16 bytes) and each case with the batch-1 native
beside the new one (`previous::CrtStrchr` in the bench); results below. The wrapper is not in the in-game 63 ns: the
bench mode times `Pure()`, the native alone.

## What each title's in-game check still needs

Every new kind runs as a host routine only with `--any360_xdk_unchecked=true`; the check is a launch with
`--any360_xdk_unchecked=true --any360_xdk_verify=true` that must log 0 different for each function, then the
in-game bench (`--any360_xdk_bench=true`). The bindings come from `any360_bind_xdk_crt(<target> <generated folder>)`
(Any360's tools/xdk_crt.py at build time), which a title adds to its own CMakeLists.txt; a title that runs it gets
this batch's bindings at its next build on Any360's main, nothing to change in its repository. In the title checkouts
on this machine (their last fetched main) only Fable II's CMakeLists.txt has that line; Any360's
docs/NATIVE_FUNCTIONS.md also counts Split/Second among the titles that run it. A title without the line needs it in
its own repository before any function below is bound there.

The seven titles above were the batch's bench; tools/xdk_crt.py run on the generated code of the seven other titles
on this machine (Fable II, Burnout Paradise, Far Cry 3, Forza 2, GTA IV, NFS Most Wanted, Sonic '06) recognises the
same builds there (their addresses are in db/xdk_seed.json): Fable II strlen (words), wcschr, wcsstr, the asin / acos
core and exp; Forza 2 strlen (words), wcschr, the asin / acos core, unsigned 64-bit to double; Far Cry 3 the asin /
acos core, exp, unsigned 64-bit to double; Burnout Paradise strlen (words), unsigned 64-bit to double; GTA IV, NFS
Most Wanted and Sonic '06 unsigned 64-bit to double. Fable II, which runs the binder, gets its five at its next build
on main, behind `--any360_xdk_unchecked=true` like the others.

| Title | Functions this batch binds there |
|---|---|
| Crackdown | strlen (words), wcschr, wcsstr, the asin / acos core |
| Mirror's Edge | floor, ceil, exp, wcschr, wcsstr, the asin / acos core (and unsigned 64-bit to double, 10 instructions) |
| Split/Second | floor, ceil, exp, the asin / acos core, strlen (words) |
| SvR 2009 | floor, ceil, exp, the asin / acos core, unsigned 64-bit to double |
| Black Ops | ceil, exp |
| The Simpsons Game | floor, strlen (words), unsigned 64-bit to double |
| Test Drive Unlimited | unsigned 64-bit to double |

strchr's new reads (every title that binds strchr: its kind is on by default) and Fable II's strchr (82CA3980, left
unbound by its port) need the Fable II session's in-game bench again (`--any360_xdk_bench=true`, walking in
Bowerstone, class 0 of strchr against 41.3 ns) before Fable II binds it.

## Results

`xdk_crt_limit_bench` (Crackdown's recompiled functions; Mirror's Edge's for its exp, floor and ceil builds; The
Simpsons Game's for the 10-instruction unsigned 64-bit to double), each line the fastest of 7 timed passes, run 5
times on lane A (cores 0x0F00) and 5 times on lane B (cores 0xF000, its runs 4-8: runs 1-3 ran a build before the
last changes and are left out), alternating jobs within each run. Every row below is the fastest over both lanes;
each lane's own fastest is in summary.txt (most rows within a few percent of each other, up to 15% on the
shortest strings, more on the cold strchr rows). 0 bytes and 0 allocations a
call on every side (`allocated per call 0.00 B in 0.0000 allocations` in every run). The host C library's own
function on the same strings (the bench's `host` rows): strlen 3.81 / 13.83 / 106.38 ns at 16 / 256 / 2048 bytes,
wcschr 3.44 / 17.83 / 140.25 ns at 16 / 256 / 2048 elements, wcsstr 3.07 / 21.65 / 173.19, acos 3.84, exp 3.54.

| Function | Measure | Original (ns) | Native (ns) | Host libc (ns) | Bound (ns) | Speed | Verdict |
|---|---|---:|---:|---:|---:|---:|---|
| asin / acos core (acos) | \|x\| at most 0.5 | 16.47 | 11.86 | 3.84 | 10.75 | 1.39x | limit |
| asin / acos core (acos) | \|x\| above 0.5 | 19.07 | 12.33 | | 12.65 | 1.55x | limit |
| exp (Mirror's Edge) | x in [-20, 20] | 28.83 | 17.56 | 3.54 | 13.43 | 1.64x | limit |
| floor (Mirror's Edge's build) | a call | 3.51 | 1.24 | | 1.23 | 2.83x | limit |
| ceil (Mirror's Edge's build) | a call | 3.52 | 1.44 | | 1.24 | 2.44x | limit |
| unsigned 64-bit to double (10 instructions, The Simpsons Game) | a call | 2.94 | 1.67 | | 1.43 | 1.76x | limit |
| strlen (words) | 0 / 16 / 64 bytes | 3.94 / 11.86 / 26.80 | 2.91 / 4.87 / 5.14 | 3.81 (16) | 3.33 / 3.93 / 3.95 | 1.35-5.21x | limit |
| strlen (words) | 256 / 2048 bytes | 87.01 / 653.19 | 9.77 / 65.05 | 13.83 / 106.38 | 4.67 / 17.78 | 8.9-10.0x | open |
| wcschr | 0 / 4 / 16 elements | 3.95 / 9.30 / 26.51 | 2.28 / 3.54 / 5.54 | 3.44 (16) | 3.52 / 4.13 / 3.71 | 1.73-4.79x | limit |
| wcschr | 64 / 256 / 2048 elements | 99.75 / 374.42 / 2922.72 | 7.73 / 18.29 / 116.88 | 17.83 (256) / 140.25 | 3.95 / 6.32 / 31.16 | 12.9-25.0x | open |
| wcsstr | 0 elements | 4.68 | 3.75 | | 3.51 | 1.25x | limit |
| wcsstr | 16 / 256 / 2048 elements | 58.00 / 845.15 / 6765.46 | 16.89 / 38.13 / 243.62 | 3.07 / 21.65 / 173.19 | 3.71 / 6.33 / 31.29 | 3.4-27.8x | open |
| strchr (aligned blocks) | not found, 0 / 16 / 64 bytes | 3.06 / 25.81 / 93.34 | 1.85 / 2.47 / 3.70 | | 3.32 / 3.93 / 3.93 | 1.65-25.2x | limit |
| strchr (aligned blocks) | not found, 256 / 2048 bytes | 367.84 / 2908.14 | 8.59 / 59.98 | | 4.66 / 17.77 | 42.8-48.5x | open |
| strchr (aligned blocks) | found at the first byte | 3.06-3.09 | 2.89 | | 3.53-4.34 | 1.07x | limit |
| strchr (aligned blocks) | cold, found at the first byte, 1 / 10 bytes | 7.08 / 6.59 | 5.97 / 5.97 | | 6.48 / 8.69 | 1.10-1.19x | limit |
| strchr (aligned blocks) | cold, not found, 0 / 1 / 10 / 16 bytes | 7.33 / 11.14 / 36.26 / 58.44 | 6.01 / 6.46 / 12.38 / 10.54 | | 6.06 / 6.85 / 9.53 / 11.60 | 1.22-5.54x | limit (4 bytes: open, 13.99 against 7.69) |

Every row of every size is in LIMITS.md. None reaches 100x: each is a leaf whose recompiled code takes 3-30 ns at
the sizes the titles call it with, and the bound (the call floor, the bytes read once, or the build's operations in
their dependency order) caps the speed at the bench lines' "reachable" column (1-5x at those sizes). The math rows
are within 1.5x of the dependency chain of the title's own operations, which the native must keep to give the same
bits (a host libm acos or exp is 3.5-3.8 ns but rounds differently). The open rows are the long strings, and wcsstr
at every length (it finds both terminators before it searches): it is slower than the host's wcsstr at every length
measured (16.89 against 3.07 ns at 16 elements, 243.62 against 173.19 at 2048), the first of the open rows to take
up again, from those two terminator scans.

strchr, the batch-1 native beside the aligned one on the same calls (the `ab-strchr-batch1-native-*.txt` files):
warm, not found 2.88-2.90 -> 1.85-1.90 ns up to 4 bytes, 6.36 -> 3.70 at 64, 93.19 -> 59.98 at 2048; warm, found at
the first byte 2.88 -> 2.89 (the same). In cold memory on lane B, found at the first byte: the batch-1 native 10.28 ns
against the original's 6.51 (0.63x, consistent with the loss Fable II measured), the aligned native 6.62 against 7.16 (1.08x); not
found, empty string: 11.44 against 9.54 (0.83x), now 6.01 against 7.33 (1.22x). On lane A the batch-1 native's cold
rows were at 0.96-1.05x. The in-game figure (41.3 ns against 95.4 for class 0) needs the Fable II session's bench
again: no launch was made here.

## Tests

- `xdk_crt_tests` 7,058,128 checks, `xdk_crt_math_tests` 3,614,215, `host_xdk_crt_tests` 713,847: 0 failing.
  New: strlen (words), wcschr and wcsstr on every length 0-2048 ending against a guard page and at 64 alignments,
  100,000 random wide strings and needles, the declines (no terminator before the register window, a string in
  it); the asin / acos core (r4 0 and 1) and exp against their models (result bits and the stack bytes exp writes),
  NaN declined; floor and ceil against the fsel builds' models on 500,000 values; the 10-instruction u64 helper on
  100,000; the handlers through their registers (4,000 strings, 20,000 acos and exp calls), and with
  `any360_xdk_unchecked` off every new handler runs the original and writes nothing.
- `xdk_crt_limit_bench check` against the recompiled code: Crackdown (strlen words, wcschr, wcsstr, strchr in every
  new case, acos and asin through the core with r4 1 and 0 on [-1, 1] by 1/2000 and the special values), Mirror's
  Edge (exp, its floor and ceil also on 16,384 random bit patterns, NaNs included) and The Simpsons Game: 0
  different each; registered as `xdk_crt_limit_bench_check`, `_mirrorsedge_check`, `_simpsons_check`.
- `tools_xdk_crt_tests` (the table kinds, every handler present).
- The whole CTest suite but the GPU, bench and timing tests (73 tests, `-E
  '^(gfx_|any360_bench|bench_)|host_d3d_ring_bench|host_abi_bench_pin|host_crypt_bench'`), on the code rebased on
  origin/main: 72 of 73 passed; the 73rd, `tools_library_progress_tests`, failed because the perf index did not
  have this batch's rows yet and passed once `tools/perf_index.py` had run (tests.txt). The GPU tests were not run (no GPU code changed; the lanes were held by other sessions).
