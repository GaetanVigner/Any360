# GPU functions: cost per frame, owners, 100x targets

The owner's rule (2026-12-10): every GPU function is made 100x faster, or an archived proof shows it sits at its
theoretical limit. Each change has a ctest for its behaviour (pixel or bit exact) and a micro-bench against the
current path, and the full bench (all scenes, 5 alternating runs a variant) on NVIDIA (lane A: cores 0-7 + RTX 5070 Ti)
and Radeon (small lane: cores 0-1 + the iGPU), lows first: no gain that costs elsewhere. Vulkan only, same image,
generic code (no title-specific tuning); anything that changes what titles see goes through the in-game handler.

A limit proof (docs/perf/archive/<date>-<function>-limit/) bounds the function by the largest of: its bytes over the
measured bandwidth (VRAM, PCIe or RAM), the GPU's ALU or texture throughput, the Vulkan/driver call floor, and the
synchronisation chain it waits on; and shows the measured time near that bound.

Each row stands alone: a session takes a function from its row without this file's other rows.

Columns:
- **function**: the function, `file:line` at the commit named in its row.
- **scene / lane**: city, gpu or exports at `--scale 2`, uncapped; lane A or small.
- **ns/call x calls a frame = ms/frame**: ns/call from the measurement method; calls a frame from the renderer's or
  command processor's counters.
- **allocs / bytes a frame**: host allocations made by the function a frame.
- **method**: how it was measured (renderer counters, the command processor's packet table `--packet-stats`,
  sampled profile `tools/cpu_profile.ps1` share x thread time, GPU timestamps).
- **owner**: the session working on it; **status**: open, in progress, 100x (with the archive), at limit (with the
  proof's archive).

## Draw path (owner of the inventory: opt1)

PM4 and packet processing, shader translation, pipeline lookup and creation, state and descriptor binding, the draw
itself, EDRAM and resolves on the GPU, presentation.

| rank | function | scene / lane | ns/call x calls a frame = ms/frame | allocs / bytes a frame | method | owner | status |
|---|---|---|---|---|---|---|---|
| | (rows to come: the inventory is being measured) | | | | | | |

Titles' full-screen shader passes, listed here and owned elsewhere:

| function | where | cost | owner | status |
|---|---|---|---|---|
| Crackdown's full-screen passes F97F (shadows), B3D1 and 9147 | their translated pixel shaders | 7.6 ms/frame on Radeon (the three together) | tessellation (local_03659035) | in progress there |

## Data path (owner: opt2)

Texture and resolve data conversion: untiling, endian swaps, format conversion, uploads, write-backs to guest memory.

| rank | function | scene / lane | ns/call x calls a frame = ms/frame | allocs / bytes a frame | method | owner | status |
|---|---|---|---|---|---|---|---|
| | (rows to come from opt2) | | | | | | |
