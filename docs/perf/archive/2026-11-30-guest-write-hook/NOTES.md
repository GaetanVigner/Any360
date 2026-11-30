# The layer's writes into watched guest memory: one range told before writing (2026-11-30)

The stream baseline's first cost (`../2026-11-30-bench-stream-baseline/`): any360::sys writing guest memory for the
title (a file read's bytes, LDI's output) into pages the renderer watches cost 0.48 ms a frame on 0xC000 + Radeon. A
read into a texture: the host kernel's read into the protected pages gave nothing, the layer read again into its own
buffer and copied, one write fault a 4 KB page, each reported to the renderer on its own.

## The change

- `any360/sys/guest_writes.h`: a host-set hook, "the layer writes guest [address, address + length) for the title",
  called before the write. No hook (the default): nothing is told. any360::sys knows nothing of the watch.
- Called by `FileSystem::Transfer`'s reads (NtReadFile, and XAM's Win32 ReadFile through it), `ReadFileScatter` (a
  page at a time) and `LdiContexts::Decompress` (the frame's destination).
- Hosts:
  - the bench's `GuestSpace::BeforeLayerWrite`: the watched pages of the range unwatched and opened in the three
    physical views, the range reported to the renderer once (`layer_writes` in the report and `--json`);
  - the game host (`layer/host/rexglue/src/rexglue.cpp`, when the memory watch is on): the runtime's own
    `Memory::TriggerPhysicalMemoryCallbacks` (unwatch the exact range, unprotect), under its global critical region,
    as the runtime's own file reads do; cleared in `StopGraphics`.
- Not hooked: XMA's output (the audio output ring, which the renderer does not watch) and XAM's small copies.
- The bench's check "the texture writes reached the renderer through the write watch" counts the ranges the layer told
  as well as the faults (the stream scene's texture writes are all the layer's now).

## Tests (`sys_guest_write_tests`, registered with the suite)

A test host with a one-shot write watch a page (VirtualProtect, a vectored fault handler), a 256 KB file:

| | host reads | write faults | ranges told / reported |
|---|---|---|---|
| a read into watched pages, no hook | 2 | 64 | - |
| the same with the hook | 1 | 0 | 1 / 1 (the whole range, the pages still protected when told) |
| a read into unwatched memory, hook | 1 | 0 | 1 / 0 (nothing changed) |
| a read past the file's end into 2 watched pages | 1 | 0 | 1 / 1 (0x800 bytes written, status and count right) |
| LDIDecompress, 32 KB into watched pages, hook | - | 0 | 1 / 1 |

The whole suite without the bench (`ctest -E any360_bench`, 39 tests) passes on 0x3F00.

## Not measured yet

The bench A/B (stream scene, 0xC000 + Radeon and 0xFFFF + NVIDIA, 5 v 5, the hook off against on) and the in-game check
wait for the owner to resume bench runs. Expected from the watched-against-unwatched experiment of the baseline: about
0.3 ms a frame less in `NtReadFile` and 0.17 ms less in `LDIDecompress`.
