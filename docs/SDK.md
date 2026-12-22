# ReXGlue patch series (stage 0)

Any360 keeps its own series of patches to the ReXGlue SDK under `sdk/rexglue-sdk/`, applied to the pinned release
(`baseline.env`: v0.10.0, commit f5337cd). It holds only fixes that make the code generator translate PowerPC / VMX128
the way the hardware does, for every title. Fixes to a title's own code, and patches to the runtime or the GPU
plugin, are not part of it.

| Patch | Fixes | Taken from |
|---|---|---|
| `0001-vpkd3d128-in-place-source` | `vpkd3d128` formats 3, 4 and 5 into their own source register read the source after writing part of it. Formats 3 and 5 (two or four halves) wrote IEEE halves (denormals, saturation at 65504) instead of GPU halves (no denormal, truncated, extended range up to 131008, as `rex::float_to_xenos_half`). | Crackdown's `0005` (also in Split/Second's series) |
| `0002-vpk-unsigned-saturate-alias` | `vpkuhus` / `vpkuwus` and their 128 forms with vD = vA or vB: each lane of vD was stored while the sources were still being read (`vpkuhus vD,vD,vZero` gave guest elements 4-7 as 0: Burnout Paradise's green video streaks). | Crackdown's `0133` |
| `0003-translated-code-x86-64-v3-check` | Translated title code is built for x86-64-v3 (AVX2, BMI2, FMA, F16C, LZCNT, MOVBE), with no CPUID fallback. The translated code's header (`<project>_pch.h`) stops its build with an `#error` when it is compiled for less on x86-64 (clang/GCC: the six features; MSVC: AVX2). | Any360 |
| `0004-fused-vector-multiply-add` | `vmaddfp`, `vmaddfp128`, `vmaddcfp128`, `vnmsubfp` and `vnmsubfp128` were a multiply then an add (two roundings); the VMX unit rounds once. They are now one fused multiply-add (`vfmadd132ps` on x86-64-v3; a round-to-odd emulation on a host without FMA, which gives the same bits). `vmsum3fp128` / `vmsum4fp128` were `dpps` (a rounding after every product and sum); their products and sums are now in double, rounded to float once. Every title but Crackdown, which carries the same fix, had these split: XAudio's mix, mix ramp and I3DL2 reverb output among others (docs/perf/archive/2026-12-22-xaudio-builds/NOTES.md). | Crackdown's `0095` (adapted from Unowa001/crackdown-recomp, BSD 3-Clause) |

The checks:

- `sdk_series_tests` (`tools/test_sdk_series.py`) applies the series, in order, to the release commit in a scratch
  index of the source clone. It also checks that the patches are numbered in order and touch only `src/codegen/`
  and `resources/templates/codegen/`. It needs the clone that `sdk/build-rexglue.ps1` fetches once.
- `tools_vector_alias_tests` (`tools/vector_alias_check.py`) finds, in every title's generated code on the machine,
  the instructions that read a lane of a register another lane of the same instruction already wrote.
- The vector forms the patches change were run against the ISA models of `cpu_isa_tests` (Forza 2, Far Cry 3, The
  Simpsons Game, CoD BO and GTA IV regenerated: the 13 distinct forms, 3000 states each, all equal; with the stock
  codegen 5 of them differ).
- `cpu_isa_tests` checks its `vpkd3d128` model against the 28 register values of Xenia's instruction test
  (`instr_vpkd3d128.s`). Format 5 with mask 2 writes 64 bits at its shift and keeps the other half of vD. ReXGlue
  v0.8 (and the Simpsons port built on it) cleared that other half: two of the 28 values then differ. `0001` writes only its 64 bits.
  Xenia's values cover format 5 only at shift 0. At shift 2 (The Simpsons Game's `vpkd3d128 v0,v0,5,2,2`), Xenia's
  emitter puts the 64 bits in elements 0 and 1 and keeps elements 2 and 3 (`ppc_emit_altivec.cc`, pack 2, shift 2).

## The shared SDK

`sdk/build-rexglue.ps1` builds `rexglue.exe` from the release plus the series and installs a shared SDK at
`<shared>\win-amd64`. `<shared>` is `$env:ANY360_REXGLUE_DIR`, or `rexglue-sdk` beside the checkout
(`F:\Any360\rexglue-sdk`). The shared SDK is a copy of `-Base` (default: the `reference_sdk` of `titles/*/pipeline.json`,
the SDK install the ports already build against) with only `bin\rexglue.exe` replaced. The runtime and the GPU plugin
a port links are therefore those of `-Base`. The script checks that the new `rexglue.exe` starts. It writes
`any360-rexglue.txt`, which records the release, the hash of each patch, the base and its runtime files, and the
exe's hash. `-Check` runs the series test and says whether the install is current, that is built from the current
series and base.

```powershell
.\sdk\build-rexglue.ps1           # fetch the release once, apply the series, build, install
.\sdk\build-rexglue.ps1 -Check    # the series applies; the install is current
```

Run it again after a change to the series or to the base SDK's runtime.

## The shared SDK on Linux

`sdk/build-rexglue-linux.sh` builds `<shared>/linux-amd64` on Linux (WSL Ubuntu 20.04 here, so the install needs
glibc 2.31 at most). The Windows install copies a base built elsewhere; the Linux one is built whole from the
release source, with the same runtime patches:

- `sdk/rexglue-sdk/base/`: the patch set of the Windows base runtime. `base.env` names the Crackdown port's commit whose
  `patches/rexglue-sdk` holds it, and this folder carries the two patches that commit has in another state (0129 and
  0130, byte for byte as the base was built). `windows-base.txt` lists every patch of the Windows base with its
  SHA-256 (from its `rexruntime-patch-Release.txt`): the script refuses a set that differs. The Crackdown port's
  `.linux.patch` files of that commit apply too, as in its own Linux build.
- `sdk/rexglue-sdk/runtime-linux/`: Any360's Linux runtime patches, applied after the base. Each adds a unit test
  (tag `[any360]`) to the release's `unit_tests`, which the script builds and runs (`0001` also links it with
  `xxhash`: the release's `unit_tests` does not build without it).
  - `0001-mmio-watch-fault-without-maps-scan`: on Linux `memory::QueryProtect` reads all of `/proc/self/maps`, and
    the MMIO handler ran it on every write-watch fault under the global lock (level streaming in The Simpsons Game
    spent most of a thread's time there). The access violation callback now runs first, and the protection recheck
    only for a fault the callback does not handle. The Simpsons port's v0.8 fix dropped the recheck, so a read fault
    whose watch another thread had already cleared went unhandled; here it resumes. The test counts the read
    system calls over 1000 watch faults and repeats that race.
  - `0002-shm-unlinked-at-creation`: the guest memory file was unlinked from `/dev/shm` only on a clean exit, so a
    crash or a killed process left it there holding its memory, until `/dev/shm` filled up and the next start died
    of SIGBUS. It is unlinked once created. The test checks that the name is gone and that two views still share the
    memory.
  - `0003-module-library-file-names` (the Split/Second port's 0203): the kernel loaded a title's recompiled XEX
    module (`XexLoadImage`, the release's `shared_lib_name`) with `dlopen("<name>")`, which finds nothing on Linux:
    CMake builds `lib<name>.so`. `DynamicLibrary::LoadModule` loads `lib<name>.so` (`<name>.dll` on Windows) from the
    executable's folder, else through the library search, and the error says which file and why. Its tests build two
    such modules beside `unit_tests` and load both by name. It applies after the base set, not to the release alone.
  - `0004-gpu-cvar-defined-in-shared-code`: the base set's 0099 defines `gpu_skip_unchanged_constant_writes` in the
    D3D12 command processor, which Linux does not build, while the shared command processor reads it: on Linux
    `librexgpu-xenos.so` kept an undefined symbol and did not load. The flag is defined in the shared command
    processor. Its test loads the GPU plugin library beside `unit_tests` with every symbol resolved (`RTLD_NOW`), and
    the script loads every library of the install the same way before installing it.
  - `0005-entry-xex-ignoring-case`: before loading the title, `ReXApp` checks that its entry executable
    (`game:\default.xex`) is a file under the game folder with the name as written, so a disc copied to a
    case-sensitive file system with `DEFAULT.XEX` (Split/Second on Linux) stopped with "Entrypoint XEX not found".
    `rex::filesystem::FindIgnoringCase` takes each part as written when it exists, else the folder's entry matching it
    in any case; the check uses it after a miss and loads the executable by the name found. The runtime's own file
    system and Any360's `FileSystem` already match guest paths in any case. Its test builds a folder with
    `DEFAULT.XEX` and `Media/Sub/Track.BIN` and finds both in other cases.
- `bin/rexglue` is built from the release with only `sdk/rexglue-sdk/patches`, as on Windows.

```bash
sdk/build-rexglue-linux.sh --base-repo <Crackdown port clone> --mirror <shared>/src   # build and install
sdk/build-rexglue-linux.sh --check --base-repo <Crackdown port clone>                # the install is current
```

The install holds Debug, Release and RelWithDebInfo, as the release archive does; `any360-rexglue.txt` records the
release, every patch with its hash, the toolchain, the glibc and the hash of `bin/rexglue`. It runs from any folder
and needs neither root nor a system path: the binaries find their libraries through `$ORIGIN`, the pkg-config files
through `${pcfiledir}`, and the script refuses an install that names a path of the build machine or needs a newer
glibc than the build host's (2.31 on Ubuntu 20.04; the install needs 2.30). The release's PowerPC instruction tests are
not built: their prebuilt assembler needs glibc 2.33.

### The install patches

`sdk/rexglue-sdk/install/` holds patches to an installed SDK's own files, at their installed paths. Both
`sdk/build-rexglue.ps1` (on its copy of the base) and `sdk/build-rexglue-linux.sh` apply them last, and record their
hashes in the install's stamp.

- `0001-translated-code-x86-64-v3`: `rexglue_apply_target_settings` (`lib/cmake/rexglue/rexglue_helpers.cmake`, which
  every port's recompiled-code target and host target go through) gave x86-64 targets `-msse4.1`. It now gives
  `-march=x86-64-v3 -ffp-contract=off` (clang-cl: the same through `/clang:`; MSVC: `/arch:AVX2`). The
  translated code writes PowerPC's fused multiply-adds as `std::fma` (a library call on SSE4.1, one instruction on
  x86-64-v3, the same exact result); `-ffp-contract=off` keeps the compiler from fusing any other multiply and add,
  so a translated function computes what it computed with `-msse4.1`. The runtime and the GPU plugin are not rebuilt:
  they keep their own CPU dispatch.

`sdk_series_tests` checks that the install patches change only `lib/cmake/rexglue/` and apply to the release's
files, and compiles `0003`'s check with the suite's C++ compiler: the options of the install patch pass, and
`-msse4.1`, `-march=x86-64-v2` and x86-64-v3 without MOVBE are refused.

It also builds `tools/test_sdk_series_vmadd.cpp` on the helpers `0004` adds, twice: for x86-64-v3 (the fused
instruction) and for SSE4.1 (the emulation). Both must give the same bits for every multiply-add and the same value
for every dot product, and match a reference (`std::fma` and double sums with the flush mode applied to inputs and
result) on 17^3 special triples (zeros, denormals, infinities, quiet and signalling NaNs, values near the float range
ends) and 200,000 random ones.

#### Known deviations in floating-point NaN results

- When several operands are NaNs, the NaN a result carries is not always the console's. A fused vector multiply-add
  gives the first NaN of vA, vC, vB (the two factors, then the addend). The PowerPC orders the operands vA, vB, vC.
  The scalar `fadd`/`fmul` family and the dot products take the order the compiler chose. Keeping the console's
  order would fix the operand order of every floating-point operation. Native functions compare two NaNs as the
  same value.
- Crackdown's own `0095` uses `vfmadd213ps`, which gives the first NaN of vC, vA, vB. Its results differ from the
  shared series' only where both factors are NaNs.

## A port on the shared SDK

1. Point the port's SDK at `F:\Any360\rexglue-sdk\win-amd64`. That means its `-Sdk` (or its build script's SDK
   path), and `rexglue_DIR=F:\Any360\rexglue-sdk\win-amd64\lib\cmake\rexglue` in CMake.
2. Reconfigure. An existing `CMakeCache.txt` keeps the old `rexglue_DIR`, and the build then reruns the stock
   codegen. Delete the cache, or pass `-Drexglue_DIR=...` again.
3. Regenerate the guest code. Its translated code then builds only for x86-64-v3: a port whose own CMake still
   gives its recompiled target `-msse4.1` (and not `rexglue_apply_target_settings`'s options) stops at
   `<project>_pch.h`'s `#error`. Regenerate (`rexglue.exe codegen --force --ignore-stamp <manifest>`, or the port's `codegen.ps1`),
   with the port's own post-generation steps (hand patches) as usual, then build.
4. Check that the generated code came from the patched codegen. Run
   `python -I tools/vector_alias_check.py <port>\generated\default`, which must say `none`, and look for the GPU half
   helper in a `vpkd3d128` format 3 or 5 site (`0x47FFE000u`).
5. Lower or remove the title's entry in `tools/vector_alias_pending.json`.

## Generic codegen fixes not in the series yet

Taking each of these needs a test against the ISA models first.

- Crackdown `0052-vrsqrtefp-bit-exact-estimate`: `vrsqrtefp` gives the hardware's estimate instead of an exact
  `1/sqrt`. It also patches the `pch_h.inja` template, which is embedded in `rexglue.exe`.
- Crackdown `0095-fused-vector-multiply-add`: `vmaddfp` / `vnmsubfp` (and the 128 forms) round once, and
  `vmsum3fp128` / `vmsum4fp128` sum in double and round once. It also patches `pch_h.inja`, and it is adapted from
  Unowa001's crackdown-recomp (BSD 3-Clause), whose notice has to come with it.

Split/Second's series has the same three codegen patches as Crackdown (0005, 0052, 0095), byte for byte.

## Checked and not needed

- The Simpsons port's `PPCJumpBuffer` (its v0.8 `ppc_setjmp` storage as an `alignas(16)` wrapper of `jmp_buf`). On
  Windows `setjmp` stores the XMM registers aligned and faults on an 8-byte-aligned buffer. With the SDK's clang and the
  MSVC headers, `jmp_buf` already has an alignment of 16. That is also the default `operator new` alignment, so the map
  of `get_jmp_buf_map()` takes its nodes from plain `operator new`. In a port that operator is Any360's
  (`layer/sys/src/alloc_meter.cpp`), which forwards to `malloc`, and `malloc` returns 16-byte-aligned memory on x64. On
  Linux `jmp_buf` holds no vector register.
