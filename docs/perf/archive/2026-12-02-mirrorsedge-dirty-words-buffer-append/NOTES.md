# 2026-12-02: Mirror's Edge binds the dirty words upload and the recording buffer's append

No game launch (launches paused): unit tests and benchmarks only; the in-game check (`--any360_xdk_verify`) and the
in-game measure of the title's own code wait for the resume.

## The dirty words upload (sub_82815D78)

Crackdown's D3D_UploadDirtyWords (826C5B00, Any360's `D3dDirtyWords`) in Mirror's Edge's build: the same work, four
instructions in another order and r8 for r11 (a volatile register no caller reads). Bound with the command cursor
of Mirror's Edge's layout (48, `ANY360_XDK_BIND_WITH(82815D78, D3dDirtyWords, kLayout.command_cursor)`), its D3D
self-test case registered (`DirtyUpload<48, true>`), and a case in TestTitleBindings: the native against the model at
the title's cursor (Mirror's Edge 400 of 400 calls taken, `unit_tests.txt`).

## The recording buffer's append (new native, `xdk::D3dBufferAppend`)

Crackdown sub_826B3F30 and Mirror's Edge sub_82806CE8 are the same instructions; named after what they do (their
callers write the device's state into it). r3 a buffer {+0 data, +4 used, +8 capacity (0: counting only), +12 the
most used, +16 an error}, r4 a source (0: none), r5 the bytes: the bytes copied to data + used by the CRT's memcpy when
they fit (r3 left at the destination), the error set to 0x80004005 past a non-zero capacity, the count grown and the
most used followed either way. Declines memory that is not plain and overlaps. No caller reads a volatile register
after the call in either title (tools/callee_registers.py, 25 call sites each).

- Model: `reference::D3dBufferAppend` (d3d_reference.h), the code line by line.
- Unit tests (xdk_d3d_tests): 19,617 random calls against the model (8,369 copies, 4,016 past their capacity, sizes
  that wrap the 32-bit count), 0 different; the declines write nothing.
- Benchmark (xdk_d3d_bench, `xdk_d3d_bench.txt`): replacement / first version / model, 0 bytes and 0 allocations a call:

| bytes | replacement | model |
|---:|---:|---:|
| 0 (no source) | 1.5 ns | 1.5 ns |
| 4 | 6.1 ns | 6.7 ns |
| 20 | 6.2 ns | 23.4 ns |
| 64 | 8.3 ns | 73.9 ns |
| 256 | 10.0 ns | 286 ns |
| 1024 | 16.3 ns | 1,094 ns |
| 4096 | 43.9 ns | 4,221 ns |

- Host handler `xdk::D3dBufferAppend` with the verify and bench modes (RunBufferAppendSlow: the header's 16 bytes
  and the copied range compared, r3 compared).
- Bound in Mirror's Edge only; Crackdown's binding is refresh-crackdown's.
