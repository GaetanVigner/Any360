# Notices

## License of this repository

Any360 is released under the BSD 3-Clause License ([LICENSE](LICENSE)), the license of the ReXGlue SDK it extends,
so that patches to the SDK and code derived from it can be carried here and offered upstream without a license change.

## ReXGlue

[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk), copyright Tom Clay and contributors, BSD 3-Clause License, is
itself derived in part from [Xenia](https://github.com/xenia-project/xenia) (BSD license). The SDK patch series this
repository carries (`sdk/rexglue-sdk/patches`, `base`, `runtime-linux`, `install`) modifies ReXGlue source files and
keeps their license headers; ReXGlue is not vendored here, it is pinned by version, commit and archive hash
(`sdk/rexglue-sdk/baseline.env`).

## Vendored third-party code

Each folder carries its own NOTICE.md with its license and what was changed:

- `layer/sys/third_party/ffmpeg`: FFmpeg's XMA decoding, **LGPL-2.1 or later** (`COPYING.LGPLv2.1`), not BSD;
- `layer/gfx/third_party/xenos_shader`: the Xenos microcode to SPIR-V translator from the ReXGlue SDK (Xenia's, BSD 3-Clause);
- `layer/gfx/third_party/fsr1`: AMD FidelityFX Super Resolution 1 (MIT);
- `layer/gfx/third_party/glslang`, `fmt`, `vulkan-headers`: see their NOTICE.md;
- `layer/xdk/third_party/simde`: SIMD Everywhere, SSE and AVX intrinsics on AArch64 (MIT); not used by an x86-64 build.

## The Crackdown and The Simpsons Game ports

The layer was extracted from the Crackdown port (GPL-2.0 repository, upstream saulob/crackdown-xbox360-recompiled);
the parts carried here are the author's own SDK patches, host code and tools, relicensed by their author under BSD
3-Clause. Patches 0054-0058, 0078-0083, 0095, 0096, 0103 and 0115 of that set are adapted from Unowa001/crackdown-recomp
(BSD 3-Clause) and will keep that notice when they move here. Patch
`0004-fused-vector-multiply-add` of `sdk/rexglue-sdk/patches` is Crackdown's 0095, adapted, and carries that notice. The Simpsons Game recomp (YesterMester/TheSimpsonsGameRecomp,
GPL-3.0) is measured by the tools and cited in the documents; no code from it is included.

## Function names from decompilation projects

`titles/sonic06/decomp_names.json` holds function names taken from [rjkiv/sonic06](https://github.com/rjkiv/sonic06)
(CC0 1.0 Universal), `config/534507D6/symbols.txt` at `0ac8eb00`. Names and addresses only; no code. CC0 covers the
authors' own work, not the rights of the game's publisher.

## No game code or data

The repository never contains data or binaries of any Xbox 360 title: no executable bytes, no disassembly, no assets, no
recompiled output. Reports contain counts, guest addresses, hashes, kernel export names and PowerPC instruction
mnemonics only. A title's reconstructed source (stage 2 of the design) lives in that title's own repository, under
the rules decompilation projects follow: no assets, no original binaries, the player's own copy of the game required. The XDK library recognition and the D3D runtime binding (`titles/<title>/d3d_names.json`,
`d3d_layout.json`) store addresses, hashes of normalised function bytes and role names, never the bytes. Anyone running the tools does so against their own copy of a game they own.

## Trademarks

Xbox and Xbox 360 are trademarks of Microsoft. Crackdown is a trademark of Microsoft; The Simpsons Game is a trademark
of Electronic Arts and Twentieth Century Fox. This project is not affiliated with or endorsed by any of them.

## NTSTATUS to Win32 error tables

`layer/sys/src/error_tables.cpp` is data derived from Xenia (`xboxkrnl_error.cc`, Copyright 2022 Ben Vanik, BSD 3-Clause
license), through the ReXGlue SDK. The mapping itself is the one the Xbox 360 kernel applies; the lookup code is Any360's.

## ExCrypt: AES schedule and Parve

The XECRYPT_AES_SCHEDULE layout and the Parve block cipher of `layer/sys/src/crypt_sched.cpp` follow
[ExCrypt](https://github.com/emoose/ExCrypt) (copyright (c) 2020 emoose, BSD 3-Clause License). The AES rounds are
written from FIPS 197; the Parve loop (`Parve`) follows ExCrypt's `ExCryptParveEcb` step for step, same structure.

## Kernel prototypes, structure layouts and behaviour read from other projects

Read as descriptions of what a call takes and does, with no code copied:
[nxdk](https://github.com/XboxDev/nxdk)'s `lib/xboxkrnl/xboxkrnl.h` (CC0-1.0; prototypes and structure layouts of the
original Xbox), [ReactOS](https://github.com/reactos/reactos) (GPL-2.0, parts LGPL-2.1; behaviour, and RtlUniform's
multiplier, increment and modulus) and [Wine](https://github.com/wine-mirror/wine) (LGPL-2.1 or later; behaviour). Each call's sources are in its `docs/perf/archive` notes.

## vpkd3d128 test values

The `vpkd3d128` register values in `layer/cpu/tests/cpu_isa_tests.cpp` (`PackVectors`) come from Xenia's instruction
test `src/xenia/cpu/ppc/testing/instr_vpkd3d128.s` (Xenia project, BSD 3-Clause license).
