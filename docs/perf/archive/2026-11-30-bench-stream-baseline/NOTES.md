# any360_bench stream: first baseline (2026-11-30)

The bench's `stream` scene (docs/BENCH.md) as it lands: the city with its CPU-rewritten textures replaced by streaming
from a pack file through any360::sys's file calls. Base: origin/main at fb58292 plus this change (the bench still runs
without spin pacing: a4cd98e, which turns it on, waits for its in-game A/Bs). Raw logs, runs, `summary.txt` (end of
run lines), `summary_stats.txt` and `frame_lows.txt` in the folders below.

## What a frame does

- Four asynchronous `NtReadFile` calls issued before any wait (620 KB a frame, 630 KB delivered): an 8888 texture
  (256 KB) read straight into the texture's guest memory, a DXT5 texture's LZX chunks (about 36 KB, 2 chunks) into a
  staging buffer, a mesh blob (64-124 KB) and a sound-bank blob (192-240 KB). The texture reads signal two events
  (`NtWaitForMultipleObjectsEx`, wait all); the blobs' handle is bound to an I/O completion port (two
  `NtRemoveIoCompletion`).
- `LDIResetDecompression` and two `LDIDecompress` calls into the DXT5 texture.
- `NtQueryFullAttributesFile` on a level file and on a missing file, a level file opened (`NtCreateFile`) and closed.
- The checks (`--check bench/expected/stream.txt`, in the suite on both GPUs): no failed read, wait, completion,
  decompression or churn call; four reads and an LZX texture every frame; a hash of every byte the title received
  (after decompression, not the pack's bytes: the LZX encoder is cabinet.dll's); the streamed textures uploaded
  again (2.0 a frame); the last frame against its thumbnail (0 of 255 apart on NVIDIA, 1 on the Radeon).

## Small: 0xC000 (processors 14-15, one core's SMT pair, idle when each launch started) + Radeon, 5 launches, 6000 frames

| | median of the launches (min - max) |
|---|---|
| FPS | 285.4 (229.1 - 289.4) |
| median frame | 3.6 ms |
| 10% / 1% low | 210.5 / 184.0 FPS |
| over 16.7 ms | 0 (the first launch: 53, with one 536 ms stall; not traced) |
| read | 181 MB/s (145 - 184) |
| CPU | 98% of the 2 processors (steady periods), 1.40 FPS per CPU% |
| private | 920 MB |
| host allocations a frame | 110 (8.3 KB) |

Stream costs a frame (the five launches): in `NtReadFile` 0.44-0.47 ms, waiting for the reads 0.001 ms, `LDIDecompress`
0.48-0.52 ms, the attribute / open / close churn 0.22-0.23 ms, the layer's own host file time (SysActivity's file_ns)
0.14-0.16 ms over 5 host reads for 4 title reads.

## Whole machine: 0xFFFF + NVIDIA, 5 launches, 6000 frames (the machine shared with other sessions)

FPS 711.7 (657.6 - 831.6), median 1.2 ms, 10% / 1% low 568.8 / 486.6 FPS, 0 frames over 16.7 ms, 451 MB/s (417 - 528),
CPU 340% of a core (21% of 16), 1.81 FPS per CPU%, private 960 MB, 127 host allocations a frame (8.2 KB). Stream ms a
frame: `NtReadFile` 0.36-0.42, waits 0.001, `LDIDecompress` 0.32-0.40, churn 0.17-0.19, host file time 0.11-0.14.

## Reads in flight: none

any360::sys completes every transfer inside the call (`FileSystem::ReadFile`): an asynchronous file answers
STATUS_PENDING (all 4 reads a frame), but the bytes are there and the event set before the call returns. So the title
issues four reads before its wait and the wait costs 0.001 ms: the reads' whole cost is inside `NtReadFile`, on the
calling thread. Nothing overlaps the title's other work. Real asynchronous I/O (the transfer on another thread, the event or the port packet when it ends) is a separate item, for later.

## Where the time goes (watched against unwatched, 0xC000 + Radeon, 3 v 3, `watched-vs-unwatched-0xC000/`)

An experiment build (not pushed) sent the raw texture read and the LZX output to unwatched guest memory instead of the
textures:

| ms a frame | into the textures (watched) | unwatched |
|---|---|---|
| in `NtReadFile` | 0.419-0.437 | 0.112-0.139 |
| `LDIDecompress` | 0.537-0.553 | 0.370-0.384 |
| churn | 0.254-0.267 | 0.243-0.257 |
| host reads a frame | 5 | 4 |

## The top three costs (the next optimisation task)

1. **Guest memory the layer writes for the title while the renderer watches it: 0.48 ms a frame.** A read into a
   texture's pages costs 0.31 ms more: the host kernel's read into the write-protected pages gives nothing (the first
   host read is wasted), then the layer reads again into its own buffer and copies, taking one write fault per 4 KB page
   (64 for 256 KB), each reported to the renderer. LDI's output into the DXT5 texture costs 0.17 ms more for its 16 pages.
   Generic fix to try: when any360::sys writes a guest range on the title's behalf (file reads, LDI, other DMA-like
   calls), report and unprotect the range once before writing, then write straight in.
2. **LZX decoding: 0.37 ms for 64 KB (about 175 MB/s)**, below the 380-400 MB/s `sys_step12_bench` measured on a
   1 MiB stream (`../2026-11-19-sys-step12-misc/`): short streams reset every texture, two chunks each.
3. **Attribute, open and close calls: about 60 us each** (0.25 ms for 4 a frame), unchanged by the watch: the layer's
   path resolution and host file system calls. Titles make hundreds of them at level loads.

Not measured here: the reads cost on a cold host cache beyond the first launch's stall, and Linux.
