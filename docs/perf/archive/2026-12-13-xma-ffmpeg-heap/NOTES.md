# 2026-12-13: FFmpeg's heap on a per-thread size-class pool (XMA decode)

## Change

libavutil gains `av_set_allocator(malloc, realloc, free)`, set once before the first allocation (without it FFmpeg
allocates as before; `layer/sys/third_party/ffmpeg/NOTICE.md` lists the change). `any360_sys_xma` sets it to a pool in
`src/xma.cpp`, the same for every title's XMA:
- each block carries a 64-byte header with its capacity (FFmpeg's 64-byte alignment kept);
- size classes from 64 B to 4 KB, up to 32 cached blocks a class a thread, freed when the thread exits;
- larger blocks from the C runtime, as before;
- `XmaFrameDecoder::FfmpegHeap()` reports the bytes taken from the C runtime and not given back, cached blocks
  included, and their peak.

## Measure

`xma_bench` on a Crackdown city capture (110108 frames, 51970 stereo, 718 stream resets, 15 contexts; not committed),
FFmpeg with its x86 assembly (flags 0x1FD3DB). Both exes were built on main v0.1.761 (base: its xma code; pool: this
commit), each by `Invoke-Build`. Hashes are in `binaries.txt`. They ran 5 alternating rounds of 3 passes each on lane A
(processors 8-11), and every pass is in `summary.txt`.

| | C runtime allocations a frame | bytes a frame | decode, ns a frame (median of 15) | mean of 15 |
|---|---|---|---|---|
| base | 14.06 | 1979 | 5790 | 5907 |
| pool | 0.02 | 1305 | 5312 | 5371 |

- The pool is faster in every round: -8% median, -9% mean.
- The output hash is 47221808C06B2A03 in every pass of both builds, so the output is the same bit for bit.
- The 0.02 allocations left (1305 B a frame) are the blocks over 4 KB that a stream reset's codec reopen takes.

## Memory

The pool holds 9322.9 KB at peak, and that is also what it holds after each of the 3 passes over the 110108 frames.
It does not grow from pass to pass: the held bytes are the open codec contexts' tables plus the cached blocks.
`xma_tests` runs 200 threads, each leaving 224 cached blocks when it exits: the bytes held are the same before and
after (+0 B), and process private bytes are +0 KB.

## Tests

`xma_tests` (0 failing checks) covers:
- the hook is refused once set;
- 64-byte alignment from 0 B to 100000 B;
- a freed block is given again;
- realloc keeps contents across classes and into a large block;
- a request over the limit gets NULL;
- frees from another thread;
- the thread-exit check above.

The suite (`layer/sys/test.ps1`, lane A, NVIDIA) is green at head 918158f0 (exit 0).

## Not done (freeze 2026-12-14)

The XMA decode's own bound (LIMITS.md row) is not written: the decode stays open under 100x-or-limit.
