# XAPI: MultiByteToWideChar, the one-shot XMemDecompress, DebugBreak

No game launch. No port binds any of it: no in-game verify.

## MultiByteToWideChar
The same function in SmackDown vs. Raw 2009 (82593300), Fable II (82CBD290) and Mirror's Edge (829F94D0).
`xdk::XapiMultiByteToWideChar` converts code page 65001 with the title's own ConvertUTF tables and passes the other
code pages to `RtlMultiByteToUnicodeN`. `xdk_xapi_text_tests`: 20000 calls a title against the title's code, 0
different; a table off by a byte is caught. Fable II, Radeon lane, two runs: 1.97x to 2.21x, 0 bytes allocated;
No limit claimed: the bench's "least" translates each byte's address and reads the table a character, so it is not
a floor (a converter that takes ASCII several bytes at a time would pass it). That is the next thing to try.

## XMemDecompress (one-shot)
Fable II 82CBD490. `any360::sys::XMemDecompressWhole`: the LZX decoder in its XMem mode over the same chunk walk,
decoders pooled. The handler leaves a stream context, ranges that meet or are not plain memory and any stream it
cannot walk or decode to the title's code: the title's code ignores chunk errors and answers 0, so those are not
imitated. `xdk_xmem_whole_builds_tests_fable2`: lockstep with the title's code, 3594 checks, 0 failing. 2.4x to
4.7x, 0 bytes allocated a stream, level with the decoder alone (`LIMITS.md`), faster than the host's FDI decoder on
every case.

## DebugBreak
A lone branch to `DbgBreakPoint`: no version does less. `xdk_xapi_kernel_tests`: 6000 calls a title, 0 different.
Not listed as native until the bench below is run again.

## GetCurrentThreadId, XGetOverlappedExtendedError, XPhysicalFree
The 0.46x to 0.93x measured on 2026-12-30 comes from `xdk_xapi_kernel_calls.h`: the noinline attribute on each
native's lambda lands on its call operator, so the bench reaches the native through one call more than it reaches the
title's function. Disassembly of `xdk_xapi_kernel_bench`: the natives of XPhysicalFree and DebugBreak are the title's
instructions, GetCurrentThreadId's is one instruction more, XGetOverlappedExtendedError's is shorter, and each sits
behind `__invoke` (sub rsp, call, add rsp, ret). The bench's
"least" of GetCurrentThreadId and of the extended error, the native's work called directly, times level with or below
the title's function, which fits a tie. Removing the two attributes and measuring again is still to do.

The other kernel wrappers' benches carry the same extra call, so they are not archived here.

## Not done
- XMemCreate/Reset/DestroyDecompressionContext (GTA IV): the handlers run the title's code and keep a host stream
  beside its context. The context's layout is the title's decoder state, which the title's own code still reads when a
  call is left to it, and each runs once a context or a resource.
- HeapAlloc, HeapFree: no replacement planned (RtlAllocateHeap and RtlFreeHeap over the title's own lists).
