# 2026-12-04: same-format depth surfaces over one EDRAM range sharing one image (design, 2026-12-04)

## The problem left after ac87c2e

msaa 2x at 1440p on the Radeon still spends about 3.5 ms a frame on view copies:

- the two depth surfaces one tile row apart, copied into each other by the new draw;
- the colour `CopyViews`;
- the depth `CopyViews`.

Each surface has an image of its own, reaching from its base to the end of EDRAM, so two bases a tile row apart are
two images that copy their common rows each time the other one wrote.

## Why the images can't simply share memory

Two `VkImage`s bound to one `VkDeviceMemory` at a byte offset of N rows do not alias usefully: optimal-tiled images
lay out texels in driver-chosen tiles, so row N of one image is not row 0 of an image bound N rows later. Linear
tiling would alias, but linear depth/stencil attachments are not supported, and would be slow where they are.

## The design that works: a surface as a window on another's image

A surface at base B over a surface of the same format, pitch and MSAA at base A < B (B - A whole tile rows) gets no
image of its own. It uses A's image, view and layers, with `row0 = (B - A) tile rows` added to every row coordinate.

- **Creating it** (`GetSurface`): find the lowest-base surface of the same format, pitch and MSAA whose image reaches
  B, and point to it (`host` plus `row0`). A new surface at a lower base than an existing one becomes the host and
  gets a larger image, and the old host's content is copied in once. That is rare: titles set their bases once.
- **Every row coordinate** of the hosted surface shifted by `row0` host rows. These use `s.image` / `s.views` /
  `target()` with coordinates:
  - draws: viewport offset, scissor, render area;
  - resolves (`ResolveOnGpu`, `ResolveDepthOnGpu`);
  - `CopyViews`, `ResolveSamples`, `DropSamples`, `ReadBack`, clears;
  - `drawn` and `written`, the EDRAM-group versioning (`have`, `MarkWritten`), `SyncAliases` and `SyncDepthIntoColour`.

  That is about 60 direct image uses in renderer.cpp, plus their coordinates.
- **What disappears:**
  - alias copies between a host and the surfaces it hosts, since they are the same texels;
  - the version and writer bookkeeping between them, which become one surface's rows;
  - the colour/depth `CopyViews` the copies forced.

## Scope and risk

This touches every path that maps EDRAM rows to an image. It is a multi-day change with a high regression risk.

**Tests needed:**

- the existing aliasing tests (EDRAM aliasing at two bases, newer rows only, depth into colour);
- the 2x/views tests;
- new tests for a hosted surface's draws and resolves at an offset;
- the bench checks on both GPUs;
- the Crackdown, Mirror's Edge and Black Ops captures, whose bases alias.

**Gain:**

- on the small lane, most of the remaining 3.5 ms of view copies;
- on NVIDIA, 0.1-0.3 ms;
- titles that tile with bases a tile row apart, as the XDK's predicated tiling does, are the generic case.

## Increments

1. **Depth surfaces only**, which is where the copies are: hosted depth surfaces, with a test of a draw and a resolve
   at an offset, behind `ANY360_SHARED_DEPTH=1` until measured.
2. **Colour surfaces of the same format.**
3. **Removing the switch** once the captures and A/Bs agree.

## Decision

Not taken for now (bench handler, 2026-12-04): multi-day and high-risk in the EDRAM path, which native D3D may make obsolete. Kept as the design. The cheaper copies by draws (2026-12-04-gfx-depth-stencil-copy-draw, then the colour rows and layers) came first.
