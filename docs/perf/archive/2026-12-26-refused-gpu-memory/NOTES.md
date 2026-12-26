# A texture whose memory the driver refuses is not kept; the GPU memory held, by place

## The crash

Split/Second (Any360 0.1.1502, RTX, scale 2, MSAA 4x) crashed inside the NVIDIA driver, in the `vkCmdCopyImage` of a
texture made from a resolve (`TextureCache::ViewMiss`), 40 seconds after its process reached the 8 GB limit the
machine puts on a game run.

`ViewMiss` stored the texture in the cache, then asked for its memory. When `vkAllocateMemory` was refused, it returned
an error and left the entry there, with an image that had no memory. The next use of the same texture found the entry,
skipped the creation and copied into that image.

That the refusal happened in that run is inferred from the limit reached and the place of the crash; the log has no
line for a refused allocation. From this version on, the report has one.

## The change

- A texture whose image or memory is refused leaves no entry: it is asked for again at its next use.
- `CreateBuffer`, `CreateImage` and the empty texture free what they made before a refusal, instead of leaving a handle.
- `AllocateGpuMemory` / `FreeGpuMemory`: the renderer's buffers and images counted by the line of code that asked for
  them. The frame report gives the totals (memory the host sees, video memory), the ten largest places and the
  allocations refused.

## Test

`TestMemoryRefused` in `gfx_render_tests` refuses every allocation past what is held (`SetGpuMemoryLimit`), asks for the
same texture three times, then lifts the limit. RTX 5070 Ti, validation layer on:

| | Failing checks |
|---|---|
| Before | 3: the second and third requests returned a view of the image without memory, the last kept it |
| After | 0 |

It costs a lock and a map entry for each allocation and free of GPU memory, none for a draw. Not timed.

What fills Split/Second's memory (2.0 GB in the menu to 5.0 GB in the race at scale 1, 7.3 GB at scale 2 with MSAA 4x)
is not known yet; the new report line is there to name it.
