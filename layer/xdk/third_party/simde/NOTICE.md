# SIMDe (vendored)

SIMD Everywhere 0.8.2 (https://github.com/simd-everywhere/simde, commit 71fd833d9666141edcd1d3c109a80e228303d8d7), taken
unchanged from the copy bundled in the ReXGlue SDK (`thirdparty/simde`). Only the 23 headers that SSE to SSE4.2, AVX,
AVX2, FMA and F16C need are kept. They give those intrinsics on AArch64, for the translated PowerPC code; an x86-64 build
uses the compiler's own headers and includes none of them.

License: MIT, see `COPYING` (copied unchanged). Some of the shared headers (`simde/hedley.h`, `check.h`, `debug-trap.h` and
others) are public domain (CC0 1.0) instead, in whole or in part: each file's own header says so.
