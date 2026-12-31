# The check for the GPU's register window comes before the read (30 December 2026)

A read of 0x7F000000-0x7FFFFFFF can have an effect, so a native that declines a string there must not have read a byte of
it. Found by a review: `CrtStrncatPlan` and `detail::StrncatPlanBlocks` (layer/xdk/include/any360/xdk/crt.h) read the
destination's byte in the loop's condition and tested its address in the loop's body.

## What was wrong

| function | read before the refusal |
|---|---|
| strncat, both loops over the destination | the first byte of the window: a destination that starts there or runs into it |
| wcslen, wcscmp, _wcsicmp, the loops of one element | the window's first byte, for a string at an odd address whose element starts at 0x7EFFFFFF: only the element's first byte was tested |

No profile shows a title passing such a string; nothing says one does not.

## The fix

- strncat asks once whether the first 33 bytes of the destination or of the source meet the window. If so,
  `StrncatPlanBlocks` takes the call, whose loops now test the address, then read. If not, the loops over those bytes need no
  test.
- The three element loops decline when fewer than two plain bytes are left (`PlainSpan(at) < 2`). That also declines an
  element across 0xDFFFFFFF, whose second byte is under another host pointer (the physical view), read at the wrong place
  until now.
- A destination string of exactly 16 MB is declined in `StrncatPlanBlocks`' last loop as in its first.

## The test

`RegisterWindowUntouched` in layer/xdk/tests/xdk_crt_tests.cpp: the window's 16 MB are pages nothing may touch, a fault is
caught and counted. Strings of every length to 140, and some to 300, that run into the window, and strings that start in it
(its first bytes, 0x7FC80000, 0x7FEA1940, its last bytes): strncat (destination, source, both, a count of 0), strlen, strchr,
strrchr, strcmp, strncmp, _stricmp, strstr, strncpy, wcslen, wcschr, wcscmp, _wcsicmp, wcsstr, wcscpy, wcsncpy, strtol,
_strtoi64, each argument in turn. Each call must be declined, the memory unchanged, no page of the window touched. Strings that end
on the last byte before the window must be taken.

On the header of df04643b: 1,290 failing of 7,358,792 checks (strncat 632, wcscmp 152, _wcsicmp 152, wcslen 76, wcscpy
76 through wcslen, and the cases below). On the new one: 0 failing, also with ANY360_HOST_SIMD=sse.

The first run of the new header left 202 failing: strncat declined a source of exactly `count` bytes ending on the last byte
below the window, because it asked for one more source byte than it reads. It now asks for the terminator's byte only when
the count lets it be read. The added test is on the path that was already declining; the other paths are unchanged, so the
times below hold.

## strncat, before and after

`ab-1.txt`, `ab-2.txt` (`freeze-*.txt` beside them): the two versions in one program, turn about, 128 calls a turn, 1,500
turns, medians. strncat: 1.01x to 1.25x faster in 40 of 42 cases; the same in one round and one step of the clock slower (5.47 -> 6.25 ns,
a step is 0.78) in the other when both strings are empty. wcslen, wcscmp and _wcsicmp: the same to one step of the clock,
but for _wcsicmp on 1,000 elements in one round (52.3 -> 53.9 ns).

`ab-3.txt`: one more round after c0d60962 (strncat accepts again a source of exactly its count below the window), the
same program: strncat 0.89x to 1.18x, 20 of 21 cases above 1x; the other is the empty strings, one step of the clock
(6.25 -> 7.03 ns).

## What was read for the same fault

Every place in layer/xdk/include/any360/xdk that turns a guest address into a host pointer, and the check before it.

| header | functions | order |
|---|---|---|
| crt.h | memcpy, memmove, memset, memcpy_s, memmove_s, the forward copy | the whole ranges first |
| crt.h | strlen (both builds), strchr, strrchr, strcmp, strncmp, _stricmp, strstr | bounded by the plain span; a block starts at a byte of the string, stays in its page and in the span; the aligned block before a string's start is on its side of the window |
| crt.h | wcschr, wcsstr | bounded by the span in whole elements, an odd address included |
| crt.h | strncpy, wcsncpy, wcscpy, mbtowc | the whole ranges first (wcscpy: after wcslen) |
| crt.h | strtol, _strtoi64, the class table | the locale's words one after the other, each checked before it is read; the string bounded by its span |
| crt.h | the helpers on a double, the unsigned 64-bit conversion | the stack slot first |
| crt.h | strncat, wcslen, wcscmp, _wcsicmp | fixed here |
| crt_sort.h, crt_math.h | qsort; sin, cos, asin, acos, atan2, pow, exp | the array; the tables, constants and stack words first |
| xapi.h | XMemCpy, XMemSet, QueryPerformanceCounter, the last error, the fibers | the ranges, or each word of a chain before the next |
| d3d.h, d3d_buffer.h, d3d_state.h | uploads of constants, resources, texture sizes, recording buffer; ring, vertices, viz queries; every setter, the shader programs, the scissor, the viewport, the queries | the device's span, then each address read from it before it is followed; a shader program is walked inside its checked range |
| d3d_texture.h | the layout and the header | the format table first; the header by its caller |
| libpng.h, zlib.h, lzma.h | the row filter, inflate_fast 1.1.4, the LZMA loop | the structures, then the ranges they name |
| zlib_123.h | inflate_fast 1.2.3 | the same; the plain loop then follows a table entry as the title's code does, so an entry pointing past its 8 KB table is read unchecked. zlib builds no such table |
| xaudio.h, xaudio_mix.h, xaudio_effect.h, xaudio_xma.h, xaudio_reverb.h, xaudio_i3dl2.h | ramp, fill, mix, effect, XMA submit, the reverbs | the structures, then the buffers they name; the mix's matrix is checked again under the lock |

Without any check, because they decline nothing: `RunTileOps` (d3d_tiling.h), `LuaStep` (lua_gc.h), xapi_kernel.h. They read and
write only what the title's code does at the same place. memcpy's word below the stack pointer is written without a
check: it is the thread's own stack.
Not read here: the plans of layer/host/rexglue (d3d_draw.h) and layer/engines.
