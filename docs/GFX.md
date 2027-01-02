# any360::gfx: the native graphics layer

`any360::gfx` is the GPU half of stage 1 ([DESIGN.md](DESIGN.md)): what replaces ReXGlue's emulated Xenos. It is
portable C++23 with no dependency on a graphics API. The renderer behind it is Vulkan, so it runs on Windows, Linux
(Steam Deck first) and Android, and on macOS through MoltenVK. The front end below compiles on all of them unchanged.

## Layout

| Path | What it is |
|---|---|
| `include/any360/gfx/registers.h` | The register indices the command processor acts on, the type-3 opcodes, packet builders |
| `include/any360/gfx/command_processor.h`, `src/command_processor.cpp` | `CommandProcessor` (a `sys::GpuBackend`), `Renderer`, `DrawCall`, `Shader` |
| `tests/gfx_cp_tests.cpp` | Scenario tests: packets written by hand, executed, effects read back |
| `tests/gfx_cp_packet_tests.cpp` | Hot packet handlers against a reference model on random streams (registers, draws, shader loads), capture digests (`--digest`), per-handler micro-benches (`--bench`) |
| `third_party/xenos_shader/` | The Xenos microcode to SPIR-V translator, vendored from the ReXGlue SDK (Xenia's, BSD-3): upstream files at their own paths, two marked edits, `shim/` for the SDK infrastructure it included (`NOTICE.md` lists every change) |
| `third_party/glslang/`, `third_party/fmt/`, `third_party/vulkan-headers/` | The SPIR-V builder the translator writes with, header-only fmt, the Khronos headers (each with its license and notice) |
| `include/any360/gfx/vulkan/device.h`, `src/vulkan/device.cpp` | The Vulkan device: the loader opened at run time (no SDK, no import library; Windows, Linux, macOS through MoltenVK), Vulkan 1.3 with dynamic rendering and synchronization2, headless, buffers and images for tests and readbacks |
| `tests/gfx_shader_tests.cpp` | Microcode encoded by hand (no game data), translated as the reference pipeline cache asks, SPIR-V checked and written out |
| `tests/gfx_vulkan_tests.cpp` | On a real driver: the translated shaders compiled into pipelines with the translator's descriptor layout, an offscreen target rendered and read back (skipped without a Vulkan 1.3 device) |
| `include/any360/gfx/vulkan/renderer.h`, `src/vulkan/renderer.cpp` | `VulkanRenderer`, the command processor's `Renderer`: shaders translated and cached by hash, pipelines by shader pair and topology, the five constant buffers from the register file, guest memory mirrored for vertex fetch, DMA indices endian-swapped |
| `include/any360/gfx/vulkan/textures.h`, `src/vulkan/textures.cpp` | The texture cache: fetch constants parsed, guest memory endian-swapped and untiled (Xenos 32x32-block tiling, as the reference computes it), uploaded when it changed, viewed with the guest swizzle; samplers from the fetch constant and the fetch instruction |
| `include/any360/gfx/vulkan/presenter.h`, `src/vulkan/presenter.cpp` | Presentation: a swapchain on the window surface the platform layer makes, each swapped frame uploaded and blitted with its aspect ratio kept (FIFO unless another mode is asked for) |
| `tests/gfx_window_demo.cpp` | A window (SDL3) showing the whole chain every frame: hand-written PM4, a textured quad and a moving triangle, resolve, swap, present (`gfx_window_demo [--frames N] [--gpu NAME]`, built when the reference SDK has SDL3) |
| `tests/ucode_encode.h` | Hand encoding of control flow, vector ALU and vertex fetch instructions, shared by the tests |
| `tests/gfx_render_tests.cpp` | End to end: hand-written PM4 (state, fetch constant, shaders, constants, an auto-indexed and a DMA-indexed draw) through the command processor into the renderer; every pixel read back and checked |
| `include/any360/gfx/capture.h`, `src/capture.cpp` | Frame captures ([CAPTURE.md](CAPTURE.md)): the writer a GPU front end feeds at each kick and swap, the reader, the replay through a `CommandProcessor` |
| `tests/gfx_replay.cpp` | `gfx_replay CAPTURE [--gpu NAME] [--out DIR]`: a capture replayed, the draws not drawn by reason, the PM4 packets used, each frame compared with the reference's |

`layer/sys/CMakeLists.txt` adds this directory, and `layer/sys/test.ps1` runs the gfx tests with the other tests.
The translated shaders run on the NVIDIA (RTX 5070 Ti) and AMD (Radeon integrated) Windows drivers with identical
pixels, and with RADV on a Steam Deck OLED (docs/perf/archive/2026-12-22-deck-me-settings,
2026-12-22-deck-structured-jumps).

## The command processor

The title's D3D runtime writes PM4 into a ring buffer in physical memory and moves the write pointer through the GPU's
MMIO window (`CP_RB_WPTR`, 0x7FC80714). `any360::sys` hands the ring (`VdInitializeRingBuffer`), the read-pointer
write-back (`VdEnableRingBufferRPtrWriteBack`) and the MMIO accesses (`GraphicsKernel::WriteRegister` /
`ReadRegister`, with `IsGpuMmio` and `GpuRegisterIndex` for the binding) to its `GpuBackend`. `CommandProcessor` is
that backend. It executes the ring from the read pointer to the write pointer, on the caller's thread with `Execute`
or on its own worker with `Start`, then writes the read pointer back.

| Packets | What happens |
|---|---|
| type 0, type 1, `SET_CONSTANT`, `SET_CONSTANT2`, `SET_SHADER_CONSTANTS`, `LOAD_ALU_CONSTANT` | the register file (0x5003 dwords): context registers, ALU / fetch / bool / loop constants |
| `INDIRECT_BUFFER`, `INDIRECT_BUFFER_PFD` | the command buffer segments, nested up to 8 deep |
| `WAIT_REG_MEM`, `COND_WRITE` | a register or memory compared (never, <, <=, ==, !=, >=, >, always) under a mask; the wait holds the stream until the CPU writes, and `Stop` releases it |
| `MEM_WRITE`, `REG_TO_MEM`, `REG_RMW`, scratch registers | memory and register writes the CPU polls |
| `EVENT_WRITE`, `EVENT_WRITE_SHD` (fences, with the vertical blank counter), `EVENT_WRITE_EXT` (screen extents), `EVENT_WRITE_ZPD` (occlusion queries) | the events D3D synchronises on |
| `COHER_STATUS_HOST` | coherency: a wait on it completes the request and tells the renderer which memory is stale |
| `INTERRUPT` | the title's graphics interrupt callback, once per CPU in the mask (source 1) |
| `IM_LOAD`, `IM_LOAD_IMMEDIATE` | vertex and pixel shader microcode, hashed for the translated shader cache |
| `SET_BIN_MASK*`, `SET_BIN_SELECT*` | bin predication: predicated packets run for the selected tiles only |
| `DRAW_INDX`, `DRAW_INDX_2` | by `RB_MODECONTROL`: a draw (colour and depth, depth only) or an EDRAM resolve (copy mode) |
| `XE_SWAP` | the front buffer to present (what `VdSwap` writes) |

Memory follows the console: packets and constants are big-endian, and what the GPU writes or polls is little-endian,
swapped by the endianness in the low two bits of the address. Vertical blanks come from `sys::Graphics().StartVblank`,
which moves the GPU's counter (`Vblank`) and runs the title's callback (source 0).

The semantics are those of the reference command processor (Xenia's, which ReXGlue inherits): opcodes, the register
mask of `REG_RMW`, the fake query results and screen extents. ReXGlue's command processor cannot run without its
GPU, so it is not used as an oracle here. `gfx_cp_tests` checks each packet against those semantics instead, as
`sys_object_tests` does for the kernel objects.

## The Renderer

`Renderer` is what a graphics backend implements:

- `ShaderLoaded`: new microcode for one of the two shader slots.
- `Draw`: primitive type, index count and source (DMA indices with their address, length and endianness, immediate
  indices, or auto-generated), both shaders, and the register file at the time of the draw.
- `Copy`: a resolve, as the `RB_COPY_*` registers describe it.
- `Swap`: the front buffer address and size.
- `Invalidate`: memory the CPU changed, for texture and buffer caches.

## The Vulkan renderer

Vulkan is the one graphics API: Windows, Linux and the Steam Deck (the primary target: RDNA2 with RADV, 4 Zen 2
cores, 1280x800, so CPU cost per draw comes first and FSR is the upscaler that matters), Android, and macOS through
MoltenVK. WebGPU stays a possible side project for a browser build, not a second backend here.

### What comes from the Crackdown port

The Crackdown repository built the first native renderer, inside its patched ReXGlue GPU plugin (SDK patch 0129,
`src/hle_*`, `HLE_RENDERER_PLAN.md`). Its shadow atlas is drawn natively, per draw, in place of the emulated draws,
and equals them to the pixel (2026-10-30/31). What Any360 takes from it:

| Element | Where it was | In Any360 |
|---|---|---|
| Xenos microcode to SPIR-V translator (Xenia's, BSD-3): the shaders of the native atlas | ReXGlue `pipeline/shader/spirv_translator*.cpp` | vendored in `layer/gfx/third_party/xenos_shader`, without the rest of ReXGlue |
| Command processor semantics | ReXGlue `command_processor.cpp` | `CommandProcessor`, checked line by line against it |
| Draw records: the XDK D3D runtime's device state at each draw, in shared immutable blocks, with command buffer draws as records of their own | `src/hle_records.{h,cpp}`, `hle_frame_abi.h` | next: the record model and its expansion over the register file, for titles bound at the D3D level |
| PM4 walker for records and its tests | `src/pm4_decode.h`, `tests/pm4_decode_tests.cpp` | next, with the records |
| Per-draw matching of records to emulated draws (the comparison harness) | `src/hle_draw_match.h` + tests | next, as the renderer's own oracle against ReXGlue |

### Lessons that shape it

From the Crackdown runs (each one cost a debugging session there):

- **Hash shaders when the draw is recorded, not later.** The D3D runtime patches a vertex shader's microcode in
  place for each vertex declaration. Looking the shader up by address or hashing it at render time finds the next
  draw's variant: wrong vertex fetch, spiky geometry.
- **Dynamic vertex and index data belong to the draw's moment.** Skinned meshes are rewritten for the next frame
  once the GPU has consumed them. A renderer that reads them later (end of pass, end of frame) draws torn
  geometry. Copy them when the draw is recorded, or draw in stream order.
- **Command buffers hold most draws.** Precompiled buffers the game replays carried 2-4 times more shadow draws than
  the D3D calls. Their draws need records too, with the buffer's register and shader writes applied.
- **Passes resolve between cascades at the same EDRAM base.** A pass ends at its resolve, not at a marker.
- **Float24 depth**: host render targets need depth converted in the pixel shader to match the console (garage
  markers clipped otherwise); measured at ~0.5 ms on an RTX 5070 Ti.
- **Occlusion queries must be real host queries**: faked counts show markers through walls.
- **Render pass breaks dominate on Vulkan**: ~200 render pass entries a frame (barriers, attachment load/store at
  1440p with MSAA) cost more than the draws. Host render targets per surface avoid most of them.
- **Per-draw CPU cost is the budget**: the emulated path spent ~800-1,000 ns a draw in `IssueDraw` (bindings,
  textures, render targets). Dynamic uniform buffers and descriptor reuse cut it most.

### Plan

1. **Shaders** (done): the vendored translator, run on hand-built microcode in `gfx_shader_tests`, the SPIR-V
   compiled into pipelines by real drivers in `gfx_vulkan_tests`.
2. **Offscreen draw** (done, 2026-11-01): `VulkanRenderer` draws the command processor's draws. Two learned on the
   way: the alpha test's pass bits must be set for a disabled test (none set discards every pixel), and the colour
   exponent bias is a multiplier (1, not 0). Still narrow: one RGBA8 target, no depth, blending, culling, textures
   or resolves; the viewport without window offsets or scissors; rectangle and quad lists not expanded; the whole
   mirrored memory copied before each draw, one submission per draw; the translator's `Features` all on and its
   modification bits at their defaults rather than read from the device and the registers.
3. **Render state** (done, 2026-11-01): depth and stencil (front and back), blending and write mask of render
   target 0, culling and front face (D3D semantics checked: the `face` bit means clockwise front), wireframe fill,
   polygon offset in the depth format's unit, the scissor (window scissor with the window offset, within the screen
   scissor), as the reference reads them; dynamic state per draw. Depth is D24S8, or D32S8 where the device lacks it
   (the AMD driver). `gfx_render_tests` checks each feature to the pixel on NVIDIA and AMD.
   Since 2026-12-03 the pipeline warm-up builds a stored recipe's depth attachment in this run's depth format: a
   store recorded on a D24S8 device and read on a D32S8 one (no recipes of its own settings, so the last ones are
   warmed) made pipelines with D24S8 attachments, which the AMD driver cannot take (validation
   VUID-VkGraphicsPipelineCreateInfo-renderPass-06585/06586, seen in Mirror's Edge on the Radeon). D32S8 can be
   forced (`SetDepthFormat`, `ANY360_DEPTH_D32S8=1`): test.ps1 runs gfx_render_tests once more with it under the
   validation layer on each GPU, and the warm-up scenario reads D24S8 recipes into a D32S8 renderer.
4. **Render targets** (done, 2026-11-01): one host image per EDRAM surface the title binds, keyed by base tile,
   pitch (`RB_SURFACE_INFO`) and format (`RB_COLOR{,1,2,3}_INFO`, `RB_DEPTH_INFO`), sized to the rows the surface
   can span in EDRAM. Colour targets 0-3 are bound when `RB_COLOR_MASK` enables them and the pixel shader writes
   them; the depth/stencil target when its test is on. Host formats as the reference maps them; the exponent bias
   of `RB_COLOR_INFO` (with the 16-bit fixed-point formats scaled into -1...1) and the gamma conversion go through the
   system constants. Learned: `RB_BLENDCONTROL1-3` at 0 blend ZERO + ZERO, so a target the title leaves at 0 is
   written black (the reference does the same). Still open: MSAA, and surfaces that alias the same EDRAM in other
   formats or pitches (the reference copies contents between them; here each keeps its own).
5. **Textures** (first step done, 2026-11-01): 2D textures, base level, unsigned components, the formats a host
   image holds unchanged (8, 8_8, 8_8_8_8, 2_10_10_10, DXT1/3/5, 16- and 32-bit float), linear or tiled; samplers
   (filters, address modes, anisotropy, border); the translations now carry the interpolator mask the vertex and
   pixel shaders share (`SQ_PROGRAM_CNTL`), and pipeline layouts follow each stage's texture and sampler counts.
   Learned: the translator declares an unsigned and a signed binding per fetch and picks one at run time by the
   fetch constant's signs, so both must be bound. `gfx_render_tests` samples linear and tiled k_8_8_8_8 and tiled
   DXT1 to the pixel on NVIDIA and AMD. Next for textures: mips and the packed mip tail, signed views, cube, 3D and
   stacked textures, the formats that need conversion (5_6_5, 4_4_4_4, 10_11_11...), untiling on the GPU, and
   memory watching instead of hashing each use.
6. **Resolves** (first step done, 2026-11-01): a draw in EDRAM copy mode reads the rectangle of its three vertices
   (vertex fetch constant 0, with the half-pixel offset, 24.8 fixed point, within the scissor, aligned to 8 pixels,
   as the reference does) from the surface `RB_COPY_CONTROL` selects, converts it to `RB_COPY_DEST_INFO`'s format
   (red/blue swap, exponent bias, endianness) and writes it tiled to guest memory at `RB_COPY_DEST_BASE`, where
   the CPU and the texture cache see it; then it clears the colour and depth targets over the rectangle with
   `RB_COLOR_CLEAR` / `RB_DEPTH_CLEAR` decoded per format. `gfx_render_tests` draws a texture, resolves it with
   clears, checks every texel in guest memory and the cleared targets, and samples the result back, on NVIDIA and
   AMD. Depth resolves followed (depth << 8 | stencil, float24 for D24FS8), then resolves from MSAA surfaces
   (2026-11-02): the rectangle is in pixels and the surface holds samples (top-left, bottom-left, top-right,
   bottom-right in each 2x2 block at 4x; top and bottom at 2x); `RB_COPY_CONTROL`'s sample select takes one sample
   or averages two or four (8-bit components rounded to nearest, half floats as floats), made valid for the sample
   count as the reference does (depth takes one sample, never an average), and the clears cover the rectangle's
   samples. `gfx_render_tests` resolves a 4x surface three ways (averaged, sample 1, sample 2) and checks every
   texel, on NVIDIA and AMD. Next: more destination formats, 3D / array destinations, and host-to-host copies so a
   resolved texture need not go through guest memory.
7. **Present** (first step done, 2026-11-01): `XE_SWAP` presents the texture of fetch constant 0, as `VdSwap` (now
   native in any360::sys) writes it: the front buffer is read from guest memory as RGBA8 with its swizzle (the
   renderer's `frame()`, checked headless in `gfx_render_tests`), then the `Presenter` shows it in a window. The
   window comes from SDL3 and the platform layer makes the Vulkan surface from its native handle (Win32 for now,
   X11 / Wayland next), which also works with SDL builds that lack SDL's own Vulkan support (the reference SDK's).
   Learned: readback buffers need cached host memory (from 3 to 77 FPS on the first version).
   ALU opcodes (2026-11-04): `gfx_render_tests` runs every vector and scalar operation of the microcode
   (79 cases: the predicate setters, kills, previous-scalar and constant-scalar forms included) in a hand-encoded
   pixel shader on constants, exports the result to a k_32_32_FLOAT target and checks it against the semantics
   ucode.h documents; a killed pixel keeps the clear value. A scalar operation reads src3 as `a` = W, `b` = X.
   Control flow (2026-11-05): every opcode (nops, conditional execs on bools and on the predicate, their ending
   forms, loops, calls and returns, jumps, the vertex fetch hint) in the same bench; calls and returns, which the
   reference translator left unimplemented (a called function never ran), are now implemented (see the
   translator's NOTICE.md).
   Texture unit (2026-11-05): the gradients, the computed LOD, the register LOD and gradients a fetch then uses
   (the level it reads), the bilinear weights (D3D pixel centres: integer coordinates) on 128x128 two-level and
   32x32 textures. `getBCF` (the border colour fraction), which the translator and the reference left unimplemented (a translation
   error; the reference's note suggests sampling a black texture with a white border), is now worked out like
   getWeights: per axis, the magnification filter's taps (linear: the two texels either side of the coordinate less
   half a texel, by its fraction; point: the nearer one) and the weight of those outside the texture where the axis
   clamps to the border (ClampToBorder; MirrorClampToBorder mirrored about 0 first); 1 less the product of each
   axis' share inside; 3D's Z only for 3D data; cube maps 0. Like getWeights, at the base level (the LOD
   disregarded). Six bench cases: inside, an edge, a mirrored edge, a corner, a mirrored side inside, a point tap.
   Formats and primitives (2026-11-05): every vertex format through a vertex shader's fetch into an interpolator
   (unsigned, signed and integer forms, an exponent adjustment; components a format lacks read 0, a title's
   shader asking for 1 through the swizzle), every colour render target format but k_8_8_8_8 read back as the host
   stores it, D24FS8 depth, and triangle fans, polygons (a fan), quad strips (a triangle strip), line lists,
   strips and loops (a strip back to the first vertex, expanded like quad lists). The command processor now
   gathers an immediate shader load that wraps around the ring's end (it assumed it never would; the bench's
   ring did).
   Texture formats (2026-11-05): every format the reference's Vulkan texture cache loads, each sampled from
   a 4x4 texture of one value as a title stores it (linear rows 256-byte aligned, big-endian units the fetch
   constant's endian mode undoes): the 8-bit, 5:6:5, 6:5:5, 1:5:5:5, 4:4:4:4, 8:8:8:8, 2:10:10:10, 10:11:11,
   11:11:10, normalized 16-bit (signed too), half and 32-bit float, EXPAND, float24 depth, DXT1-5, DXN, DXT5A,
   DXT3A, CTX1 and 4:2:2 YUV ones, with the _A and _AS_16_16_16_16 forms. The texture cache gained, converting as the
   reference does: 1:5:5:5 (A1R5G5B5, red and blue exchanged), 4:4:4:4, 6:5:5 (rotated into 5:6:5, read back with a
   red-blue-green swizzle), the 16-bit normalized and EXPAND formats, DXN (BC5), DXT5A (BC4), 10:11:11 and
   11:11:10 (unpacked to 16-bit normalized RGBA), DXT3A (4-bit alpha to 8-bit texels), CTX1 (decoded to 8:8
   texels) and the 4:2:2 YUV formats Cr_Y1_Cb_Y0 and Y1_Cr_Y0_Cb (2x1 blocks, the loader's first blocks taller or
   shorter than wide, decoded to RGBA8 texels of Cr, Y, Cb, as the reference's fallback does). 5-bit components reach the sampler through 8 bits (bit replication). Not handled, as by the reference:
   the 1-bit, _B, 32-bit integer, _AS_8, MPEG, interlaced, 32_32_32_FLOAT and EDRAM formats.
   DXT3A_AS_1_1_1_1 (2026-12-03), the one format left that the reference loads: DXT3A blocks whose 4-bit values
   are four 1-bit components, decoded to RGBA8 texels as the reference's load shader writes them (red bit 3,
   green bit 2, blue bit 1, alpha bit 0; read from its compiled DXT3AAs1111 shaders); two scenarios (0xA and 0x5).
   Render features (2026-11-05): back-face stencil, blend constants, the alpha test, wireframe fill, polygon offset,
   the window offset, MSAA 2x as samples, user clip planes, linear texture filtering, vertex shader textures and
   constants addressed by a0, each a scenario. Two were wrong: the alpha test compared with 0 (RB_ALPHA_REF never
   reached the shader), and user clip planes were ignored (PA_CL_CLIP_CNTL and PA_CL_UCP_n now set the vertex
   shader's clip or cull distances, as the reference translates them).
   Texture dimensions (2026-11-05): stacked 2D layers (tfetch3D at normalized w, slices 4 KB-aligned), cube faces
   (tfetchCube at face coordinates) and now 3D textures: a 3D host image whose z slices the cache loads at the row
   pitch times 32 rows (the volume, depth aligned to 4, is what aligns to 4 KB) or, tiled, through the 3D tiling
   (XGRAPHICS::TileVolume, as the reference computes it); the base level only for now.
   Points (2026-11-05): point lists drawn as two-triangle strips, each the square of PA_SU_POINT_SIZE (or of the size
   the vertex shader writes, clamped by PA_SU_POINT_MINMAX), the vertex shader expanding them as the reference does
   without geometry shaders (the renderer drew sizeless host points). Point sprite coordinates (pixel parameter
   generation on points, which the renderer refused) now come from that expansion: S and T 0 to 1 across the
   square, rightwards and downwards, as the reference passes them. Anisotropic filtering (a 4:1 fetch constant keeps the finer level of a
   texture read obliquely) and bin predication (gfx_cp_tests) are tested too.
   Alpha to coverage and occlusion queries (2026-11-05): RB_COLORCONTROL's alpha_to_mask_enable and dither offsets
   never reached the shader. Guest samples are host pixels here, so the translator (an any360 mode, as the reference
   does it per host sample) finds a fragment's guest pixel and sample from its position and discards it when alpha
   is below the sample's threshold (1x 1, 2x top 0.5 / bottom 1, 4x TL 0.75 / BL 0.25 / TR 0.5 / BR 1) less the
   pixel's offset; gl_SampleMask is no longer declared, so the host's own MSAA keeps every sample of a kept fragment.
   Scenarios at 1x, 2x and 4x. Occlusion queries, already counted by host queries, got their scenario: a full quad
   reports every sample and one the alpha test discards none.
   Centroid interpolation (2026-11-05): the pixel shader's interpolators are decorated Centroid as the reference
   picks them (guest MSAA, SQ_CONTEXT_MISC sc_sample_cntl, SQ_INTERPOLATOR_CNTL's pattern), part of the shader key.
   Guest samples being host pixels, it matters to the host's own MSAA (no extrapolation at partly covered edges);
   tested for the choice and for a 2x draw through it, not for the host MSAA image itself.
   Immediate indices (2026-11-05): the indices a DRAW_INDX or DRAW_INDX_2 packet carries itself (source select 1),
   which the renderer refused and the reference does not draw, are staged in the batch's index buffer and drawn as
   DMA indices of host order: two 16-bit indices a dword, the first in the low half, as an R6xx-family VGT takes
   them (Mesa's r600 driver copies little-endian user indices into its immediate draw packets); no Xenos source
   confirms it, and no known title emits them. Rectangle and point lists (their vertex shader loads guest indices
   from memory) still refuse them. Scenarios: a 16-bit triangle (its half order checked), a 32-bit quad list and a
   strip with primitive reset.
   2D primitives (0x10-0x16: copy rect lists V0-V3, fill rect list, 2D line and triangle strips) stay refused, for
   want of a source: the reference refuses them, Mesa's AMD and Adreno register files and RADV only name them, and
   AMD's R6xx/R7xx 3D Register Reference (2009) lists them by name only (its VGT_GROUP_PRIM_TYPE grouper types
   VGT_GRP_2D_COPY_RECT_V0-V3 / FILL_RECT / LINE / TRI likewise; PA_SC_LINE_CNTL's Bresenham control is "set for 2D
   lines"). Their vertex counts, what V0-V3 differ in and whether they bypass clipping and the viewport transform
   are not documented there; no known title draws them.
   Memory export (2026-11-05): the translator already wrote memexport streams into the guest memory buffer, but
   nothing brought them back. The renderer now gathers each draw's streams as the reference does (the stream
   constants the shaders' `mad eA` read, checked by their marks; a range of count x element size each), submits the
   batch with them and waits: guest memory in video memory (the default) copies the ranges into a readback buffer
   and then into guest memory, a mirror copies them back, imported memory has them in place; the texture cache
   forgets those ranges. Rare and synchronous by design (later draws and the title's code may read the results).
   The ranges are uploaded to the GPU's copy first: they come back whole, and elements the shaders did not write
   would otherwise undo what the title wrote there since (a scenario caught it).
   Without rasterization (EDRAM mode other than 4 or 5, no target bound, an empty scissor: the "compute shaders"
   titles make of point draws covering nothing, which the renderer skipped), a memory-exporting vertex shader runs
   as a compute dispatch of the translator's memexport translation (kMemExportCompute, one invocation a guest
   vertex, auto or DMA indices), outside the render passes; the reference's Vulkan backend draws it with
   rasterizer discard instead and never used that translation, whose position export crashed the translator
   (fixed, see the translator's NOTICE.md). Not yet: immediate indices, vertex shader textures there. Scenarios: a
   vertex shader writing a 32_32_32_32_FLOAT element per point, drawn, without rasterization, and from DMA indices
   {2, 3} (elements 0 and 1 untouched); the video memory path (mirror and imported paths untested).
   PM4 packets left (COND_EXEC, MEM_WRITE_CNTR, EVENT_WRITE_CFL, DRAW_INDX_2_BIN, SET_STATE, SET_BIN_BASE_OFFSET,
   IM_STORE): no layout to implement them from. The reference names them only (xenos.h, one-line purposes);
   Mesa's adreno_pm4.xml gives the same one-liners, and its CP_COND_EXEC layout (64-bit addresses: bool, timestamp,
   active timestamp, dword count) is the later Adreno one; no a2xx or Xenos code emits or parses any of them. None
   is in the Crackdown capture (its packets: SET_BIN_MASK/SELECT, DRAW_INDX, DRAW_INDX_2, SET_CONSTANT,
   LOAD_ALU_CONSTANT, IM_LOAD, IM_LOAD_IMMEDIATE, EVENT_WRITE, _EXT, _ZPD, _SHD, WAIT_REG_MEM, INDIRECT_BUFFER,
   INVALIDATE_STATE, INTERRUPT, XE_SWAP, REG_RMW). The command processor skips them by their length, as before.
### Speed (2026-11-01)

Measured with `gfx_window_demo --draws N` (N triangles, each with its own vertex buffer and constants, a textured
1280x720 quad, a resolve, a swap, a present per frame), per frame:

| Step | 2,000 draws before | After |
|---|---|---|
| Guest memory to the GPU | 381 ms (8 MB copied per draw) | 0 (imported in place) |
| Draw recording and submission | 178 ms (a submit and a wait per draw) | 2.5 ms (one batch) |
| Resolve | 6.0 ms (texel by texel) | 1.5 ms (4-texel runs, threads) |
| Swap | 6.0 ms (read back, untiled, swizzled on the CPU) | 0 (presented from the resolved surface) |
| Frame rate, RTX 5070 Ti | 2 FPS | 214 FPS |
| Frame rate, Radeon integrated | | 153 FPS |

- **Guest memory in place**: with `VK_EXT_external_memory_host` (NVIDIA, AMD, RADV; 4 KB alignment) the guest's
  physical memory is imported as the storage buffer the translated shaders fetch from; nothing is copied. Without
  it, the mirror is copied once per batch.
- **Batches**: draws are recorded into one command buffer, the render pass kept open while the targets stay the
  same; constants, indices and texture descriptor sets come from rings and pools reset at each flush. The batch
  runs before anything the CPU can observe of the GPU's progress (fences, memory writes, scratch registers,
  interrupts, the read pointer: `Renderer::Flush`, called by the command processor), so a title never rewrites
  memory pending draws still read; resolves, swaps, clears, readbacks and texture uploads flush first.
- **Swap from the GPU**: when the front buffer is exactly the last resolve's destination (same address, format and
  endianness, colour components unswizzled), the frame is that resolve's source surface, blitted to the window
  without any readback; otherwise it is read from guest memory as before (both paths tested).

What remains on the CPU: the resolve's readback and tiling into guest memory (needed while the CPU or a later
texture can read it), texture untiling and hashing, and translating shaders the first time.

### The CPU's share in play (2026-11-12)

`tools/cpu_profile.ps1` on Crackdown's city (45 s, every sys group and the GPU on Any360, the native library
functions of docs/NATIVE_FUNCTIONS.md bound): the process used 1.33 processors; Any360's graphics took 15% of its
cycles on three threads:

- **The command processor's thread (6%)**: `ExecutePacket` 3.5%, most of it type-0 register writes (Crackdown
  sends 5 to 8 MB of registers a frame, its constants for 2,000 draws: a byte-swapped copy of that much is mostly
  memory traffic, the swap itself 0.1-0.2 ms a frame), then `DRAW_INDX`. Its WAIT_REG_MEM (16 ms a frame: the ring
  waits for the title's frame pacing word) sleeps on the progress count and costs little.
- **The renderer's thread (6%)**: `Draw` 2%, texture loads, `MemoryChanged`.
- **The completion thread (2.8%)**: the resolves written back into guest memory (`FinishWriteBacks`: 21 a frame in
  places), with `TiledOffset2D` and the byte shuffle called once per 16 bytes.

The write-back is now `WriteBackTiled` (`layer/gfx/src/vulkan/write_back.cpp`). A tiled offset is that of the same
element in the row's first 32 elements plus a step per 32 (the macro tile's x lands in the offset's bits from 9 up,
which the tiling only shifts), so a row needs a table of 8 or 16 offsets instead of one computation per 16 bytes;
the byte shuffle runs in the loop instead of a call (it was a function of its own: SSSE3 code cannot be inlined
into the baseline build's function); the depth conversion to float24 and the unorm rounding are inlined, lround
replaced by a rounding in double that gives the same values. The first version stays as
`WriteBackTiledReference`: `gfx_write_back_tests` compares the two on 3,000 random rectangles (both element sizes,
every byte order, depth unorm and float24, any offset and width, past the end of memory) and, with `--bench`,
times them: a 1280x720 colour resolve 0.93 -> 0.37 ms (2.5x), depth 2.6 -> 1.9 ms (1.4x).

In game, `ANY360_WRITE_BACK_BENCH=1` writes each resolve back both ways (the same bytes twice, in alternating
order) and the log's "written back later" gives both times. Crackdown's city: 0.51 ms a frame against 0.98-1.01
with 21 write-backs a frame, 0.09 against 0.19 with 3: 2.0x, about 30 ms of a processor a second where the title
reads back most.

The renderer's thread (20% of the cycles in the city): `Draw`'s own code is spread over hundreds of lines, none
above 0.2% of the cycles (`tools/cpu_profile.ps1 -LinesOf 'VulkanRenderer::Draw'`, a new option: a function's
cycles by source line, and the time its calls spend in DLLs by the line that called). What stood out:

- **The diagnostics' clock.** Every other report period times each draw's sections (`Timer`, `mark`), and
  steady_clock's QueryPerformanceCounter cost 1.25% of the process's cycles. The renderer's timers read the
  time-stamp counter now, in nanoseconds by a rate measured once at `Initialize`: 0.18%. The report reads truer
  too: "draws" was 4.2-4.3 ms a frame for 4,300 draws and is 2.8-3.2 ms for 5,100 (the clock was inside what it
  timed).
- **Images made and freed in Crackdown's cut-scenes.** The log's report gives the GPU objects created a frame now
  (`gfx::vk::CreatedGpuObjects`), and `ANY360_LOG_ALLOCATIONS=1` logs each with its size, format and caller. Before
  the city, Crackdown resolved three formats to one address: a resolve kept one spare image of another format, so
  each switch freed one and made one, 6 images a frame for about 40 seconds (their creation and release on the
  completion thread were 2% of the cycles where it ran). A resolve keeps up to four spares now
  (`Resolved::spares`, the oldest freed beyond them): 0.00 images a frame in the same stretch. In the city's steady
  scenes nothing is created either way.
- Left as they are: the constants' compare and copy into the batch's buffer (about 1% between them: the buffer is
  the GPU's, written once; the copy kept to compare against is the cached one), and the record threads woken every
  32 draws (0.9%).

### Frame capture and replay (2026-11-01)

Hand-written PM4 shows that a feature works; only a title's frames show which features it needs, in what order.
A capture ([CAPTURE.md](CAPTURE.md)) records what a GPU front end ran: the register file when it starts, then for
each kick of the ring the physical memory pages that changed and the ring's span, and the reference's presented
frame at each swap. `gfx_replay CAPTURE` runs it through our command processor and Vulkan renderer and reports the
draws not drawn, by reason, the PM4 packets the frames use, and how far each frame is from the reference's
(`--out DIR` writes both as PNG). Captures hold the title's data: they stay on the machine that made them.
`--trace` prints the frames' structure (runs of draws by render target with their outcome, each resolve, each swap)
and `--dump-resolves DIR` writes each k_8_8_8_8 colour resolve as the title will read it.

First Crackdown capture (city, 3 frames, 244 MB): about 7,000 draws a frame. Pixel parameter generation was the
first gap (4,894 draws refused, now handled), then float24 depth clears (handled). The geometry passes now draw:
the deferred renderer's normal and albedo targets come out right in the resolves. Depth resolves (the EDRAM word: depth << 8 |
stencil, float24 for D24FS8) and k_24_8 / k_24_8_FLOAT textures (sampled as float depth) then gave the first lit
image: sky, buildings, the character, the HUD. The geometry stretched toward the camera came from primitive reset
(strips cut at VGT_MULTI_PRIM_IB_RESET_INDX) and the index offset and range (VGT_INDX_OFFSET, VGT_MIN/MAX_VTX_INDX),
now applied as the reference does: the frame's composition matches the reference's (mean difference 29 per channel
on the first frame, from 108). Rectangle lists (the shadow maps' clears; expanded in the vertex shader) and quad
lists (the HUD's text, particles; drawn as triangle lists) followed. Still missing there: the ground and shadowed
areas. Stacked textures (the sun pass reads the two shadow cascades as one), cube textures (726 draws of the main
pass) and k_5_6_5 textures (771) then brought the refused draws to 238 of about 12,700 (MSAA surfaces, signed
textures, the packed mip tail): the car, the rifle, the far buildings appear. The ground is still dark, now
without a refused draw. Diagnosed with --trace, --dump-resolves and switching depth resolves off: the frame starts
with a colour and depth clear drawn on a 4x MSAA view of the same EDRAM (pitch 640 for the 1280-wide surface), which
was refused, so from the second frame on the main depth kept the last frame's end state and the ground failed its
depth test. MSAA surfaces are now drawn as their samples (a 4x surface of pitch P is the EDRAM of a 1x surface of
pitch 2P with twice the rows; 2x doubles the rows), the coordinates scaled to samples: the clear reaches the main
surfaces and the three frames match the reference's composition (mean difference 27 per channel each; the rest is
mostly texture noise without mip levels). Mip levels then (the fetch constant's level range, levels 1 and up at the
mip address, the packed mip tail's offsets, as texture_util lays them out): the grain is gone and the frame is close
to the reference's (mean difference 21.7 per channel). Signed textures then (a signed view of the same bits,
SNORM, bound to the shader's signed binding when a component is signed): every draw of the capture is drawn (12,857,
none refused, NVIDIA and AMD). What is left of the difference (21 per channel) is uniform: ours is about 17 brighter
in each channel, along a monotonic curve (0 stays 0, mid-tones darker: 136 against 114, white close to white): the
display gamma ramp the reference applies when it presents. The command processor now keeps the ramp from the DC_LUT
writes as the reference does (the 256-entry table and the PWL ramp) and hands it to the renderer at each swap, whose
frame reads go through the table (k_8_8_8_8 front buffers); captures record the ramp (kGammaRamp), since the title
writes it long before a capture starts. Second capture (2026-11-02, with the ramp recorded; 14,518 draws, none
refused): the brightness bias is gone (mean signed difference -0.6 per channel, from +17), the mean difference is 9.6
per channel (from 21) and the frame matches the reference's by eye, the beam effect included; what remains is
slightly softer distant textures (anisotropic filtering or LOD bias, likely). The window path applies the ramp too: a GPU frame goes through a compute pass
(the frame's surface, the ramp as a 3 x 256 LUT, an intermediate image, then the blit; its SPIR-V is built in code
with the vendored glslang builder, so no shader compiler is needed), and CPU frames go through the LUT at the swap.
What looked like softer distant textures was an offset: the per-pixel difference sat on every edge, the HUD's
included, and was smallest with our frame moved by one pixel. D3D's pixel centres (PA_SU_VTX_CNTL pix_center 0) are
at integer window coordinates; the reference moves the window coordinates by half a pixel then, which the renderer
now does too: on the second capture, mean difference 0.09 per channel, 0.21% of pixels off by more than 8 (NVIDIA
and AMD), from 9.6 and 31%. Resolves from MSAA surfaces followed (step 6); neither capture has one, and both
replay as before. The first capture (hle_gpu_49, recorded before the ramp was) stays at 17 per channel: the ramp is
missing, not a feature.

8. **Records**: the Crackdown record model, so a title bound at the D3D level skips PM4 entirely.
9. **Binding** (first step done, 2026-11-02): a title still built on the ReXGlue runtime reaches any360::gfx
   through any360::sys, graphics first (`layer/host/rexglue`, `any360/host/rexglue.h`); the rest of the kernel
   stays the runtime's until it moves too, the end state being the whole title on Any360's layers.
   - The title's GPU system calls (`VdInitializeRingBuffer`, `VdEnableRingBufferRPtrWriteBack`,
     `VdSetGraphicsInterruptCallback`, `VdSwap`, the system and scaler command buffers, the engines) are overridden
     in the title's executable (`ANY360_REXGLUE_GRAPHICS_EXPORTS()`): the generated code calls `__imp__Vd*`, which
     the title's own definition takes from the runtime's import library. Each override calls `any360_Vd*` once
     the graphics are bound, the runtime's export (looked up in its library by name) otherwise, so one build runs
     either way. `VdPersistDisplay` and the display-mode queries stay the runtime's (guest memory is still its own).
   - The GPU MMIO range the runtime registered (0x7FC80000) is taken over in place (`MMIOHandler::LookupRange`
     hands out the range), so the title's stores to `CP_RB_WPTR` reach `GraphicsKernel::WriteRegister` and the
     command processor. No SDK patch is needed for either.
   - The title's interrupt callback calls the runtime's kernel, which needs a runtime thread: `GraphicsKernel` got an
     interrupt dispatch (`SetInterruptDispatch`), and the binding runs the callback on a runtime host thread through
     `ExecuteInterrupt`, in the order raised. A vertical blank waits for its callback. A GPU interrupt (the ring's
     INTERRUPT) is posted and not waited for: XDK D3D writes its own wait for the processor's acknowledgement after
     it (the fence function, `d3d_draw.h` `FenceWords`, byte for byte the title's `sub_826BB5C8`: a predicated
     INTERRUPT, then a wait for the counter at 0), so the GPU does not wait for the callback by itself. 1024 posted and
     not yet run make the next one wait, with a log line. The callback's return wakes a GPU wait
     that sleeps (spin off, or vsync), as the vertical blank's does. Waiting for each one (the reference's way, until
     2026-12-31) let a title's callback that waits stop the completion thread, and with it every batch.
   - `StartGraphics` makes a Vulkan device presenting to the title's own window (see "The title's window, on every
     system" below; at first a plain Win32 window of its own), the renderer over the guest's physical memory, the
     command processor (on its worker thread), and starts vertical blanks; each swap is presented on the command
     processor's thread.
   `host_rexglue_tests` runs it inside the reference runtime (tool mode): before the binding the overrides reach the
   runtime's exports; after it, a ring set up through the Vd* calls and kicked through the MMIO handler runs, its
   read pointer is written back, and the title's callback (a guest function) runs on a runtime thread for the
   ring's INTERRUPT and for vertical blanks, while the placeholder range is never reached. Next: wire it into the
   Crackdown build behind a setting and play a frame.

It avoids geometry shaders and rasterizer-ordered views so that it runs through MoltenVK and on mobile GPUs:
rectangle and quad lists are expanded in the vertex stage.

### Lost devices (Call of Duty: Black Ops, 2026-11-12)

Call of Duty's levels reset NVIDIA GPUs after a few minutes (System log: nvlddmkm event 153 twice, 2 s apart) on
any360::gfx and on ReXGlue's own Vulkan backend alike, never on its Direct3D 12 one: the shared SPIR-V translation.

- **Forward jumps stay in one pass.** The translator made every `jmp` a new pass of its main loop (`loop { switch
  (pc) }`). In a quad where some pixels jumped and others did not, the pixels reached the code after the label in
  different passes, and derivatives taken there (texture LOD) waited for pixels that never came: the GPU hung,
  seemingly at random, in the world materials whose shadow lookups are skipped by a predicated `jmp`. A forward jump
  to the next label is now a selection within the same pass (`xe_var_jump_skip`); backward jumps, calls and loops
  keep the main loop. Bisected in game: emptying the 3D, cube or shadow textures did not help, sampling without
  derivatives did, and the change held 10 minutes where six runs before had frozen in 1 to 5.
- **Shared memory addresses are taken modulo 512 MB** (a vertex fetch or memexport past the buffer is undefined in
  Vulkan; Direct3D reads 0).
- **Stall line and slow destructions**: a wait of more than 5 s for a batch logs where the completion thread is. In
  `FinishBatch` the step after the write-backs is split into staging, retired images, retired views, sample pool and
  actions' queue; the line gives the image or view it is at, and the destroy or free call in progress (or a wait for a
  lock around it) with its object's size and how long it has run. A destroy or free call of a buffer, image or view that
  takes more than 100 ms, on any thread, is logged with its size and duration. The renderer's and the cache's teardown views are not covered.
- **Diagnostic**: `ANY360_GPU_CHECKPOINTS=1` marks every draw for the GPU (`VK_NV_device_diagnostic_checkpoints`,
  else `VK_AMD_buffer_marker`: the marker written at the top and the bottom of the pipe into uncached host memory,
  `VK_AMD_device_coherent_memory` where offered); after a lost device, and as soon as a batch is not finished after
  1 s, the stall log names the draw each pipeline stage last passed, with its shaders, index range, vertex buffers and
  textures. The 1 s report matters on Windows: after a TDR the driver may end the process before the fence wait
  returns (Mirror's Edge uncapped on the Radeon, 2026-12-22), so nothing after the wait is written. The same switch
  turns on `VK_EXT_device_address_binding_report`: every GPU range still bound and the last 65536 bind and unbind
  events are kept, each labelled with the allocation made on that thread (buffer or image with its caller, texture
  with its guest address, the guest memory mirror), and the device fault line (`VK_EXT_device_fault`) names the
  allocation at the faulting address, that it was freed, or the nearest ranges below and above it. The Radeon's
  driver reports only its own internal bindings, so under the switch buffers also get a device address recorded at
  creation and destruction; images stay unnamed there. Test: `gfx_vulkan_tests` (a marker read back once its command
  buffer ran; a buffer found at its address with its label, as the range below an address past its end, and as
  unbound once destroyed).

Tests: `gfx_shader_tests` (the jump's selection, the address mask), `gfx_render_tests` (control flow cases, a
vertex fetch past 512 MB drawn from the wrapped address), `gfx_render_tests_checkpoints` (every scene with the
checkpoints on), and `gfx_resource_tests`: 3,000 frames of textured draws, uploads, textures used once, a resolve
and a swap, checking that nothing the renderer holds grows without bound and the process stops growing; it reports
CPU and GPU time a frame as the baseline for optimizations (RTX 5070 Ti: ~0.3 ms CPU, ~0.02 ms GPU, textures capped
at 1,207 by eviction, +4 MB from frame 1,800 to 3,000).

### Pipeline warm-up (2026-11-12)

Vulkan wants a pipeline for each combination of shaders and render state, and the renderer only learns a combination
at the draw that needs it; with asynchronous pipelines that draw is left out until its pipeline is made. The driver's
cache (`any360_pipelines.bin`) keeps pipelines for the settings they were made with, so a new host MSAA or a new
driver starts empty: Call of Duty's first run at 4x MSAA left 847 draws a frame out while it compiled, objects
appearing only once approached, against 3 to 29 in runs whose pipelines were cached.

Every pipeline a title draws with is now also kept as a recipe beside the cache (`<cache>.recipes`): the shaders'
microcode, their modifications, the render state and whether the pass was multisampled, not the host MSAA or the
resolution. At the next run the recipes are compiled for that run's settings before the title draws with them
(`WarmUpPipelines`: each swap translates what 2 ms allow, the compiler threads make the pipelines; a recipe
recorded without host MSAA is made at one sample and at the host's count). Call of Duty: 624 recipes from a 1x run,
then a first run at 2x with 2x MSAA, a setting never used: no draw waited. A title may call `WarmUpPipelines` with a
larger budget and `FinishPipelines` in its loading screens (a fine-tuning step, after the generic path).

Test: `gfx_render_tests` records two pipelines at one sample, warms them up at 4x MSAA in a new renderer, and its
first frame makes none and waits for none.

### EDRAM shared between surfaces (2026-11-12)

EDRAM is one memory, and a title may draw a target at one base and read it back from another: Call of Duty: Black
Ops draws its 1024x2048 shadow atlas in two halves at depth bases 0x180 and 0x4C0 (pitch 1040, 13 tiles a row: the
second is the first's rows 1024 on) and resolves it whole from 0x180. With one host image per base the second half
never reached the resolve, so the shadow test said "lit" there (stairs and walls bright where the reference is dark).

Surfaces of the same pitch, format and kind whose bases are a whole number of tile rows apart now share an
EdramGroup: for each tile row of EDRAM (16 sample rows), the surface that wrote it last and the version. Every write
(a draw's rectangle, a resolve's clear) marks its rows; before a surface is drawn, resolved, cleared in part or read
back, the rows another surface wrote since are copied from that surface (its samples resolved, kept), whole rows
(the writer held the rest of each row: it was synced before it wrote). A first version copied everything the other
surface had ever written and brought another frame's scene depth into a lamp's shadow map piece (the player's gun in
its light); tile rows by version cannot.

Depth resolves kept on the GPU stay at the guest resolution whatever the resolution scale: a title samples a depth
texture texel by texel (a shadow map's percentage-closer filter with offsets of one guest texel and getWeights2D's
weights on the guest grid), and scaled, light leaked along shadow edges in thin streaks.

Tests: `gfx_render_tests` (red at base 0, green at base 2 read from base 0 from row 32 on; a top-half redraw keeps
the green; newer rows only; at scale 2 a depth resolve held at 1x and a colour one at 2x). Measured on a reference
capture of Black Ops's spawn view: the stairs' gap to the reference from 17.1 to 0.56 (1x) and 0.74 (2x).
Still open there: a lamp's spot light whose lit area is cut to a rectangle (its own 512x512 shadow map at 1D5D0000,
drawn and resolved at one base: not this), and light sprites (a floor lamp's halo).

Not modelled: aliasing between two colour formats. Surfaces share EDRAM by group (same pitch, format and kind, bases
a whole number of tile rows apart); only depth read as k_8_8_8_8 or k_2_10_10_10 crosses kinds (SyncDepthIntoColour),
and the AS_ and GAMMA forms are their base format's surface (GetSurface). A scan of the captures (2026-12-09: Black Ops'
four references, The Simpsons Game's street, coop and homer, Test Drive Unlimited's drive and t1, Crackdown's city;
gfx_replay --trace, by base tile) found tile 0 reused by other formats in Crackdown and Test Drive Unlimited, each time
drawn again before it is resolved, and one possible read through such an alias: Test Drive Unlimited's t1 draws a
k_16_16 target at tile 0 (pitch 320), then resolves a k_8_8_8_8 one there (pitch 160) with no draw into it since,
three times at the capture's start (its k_8_8_8_8 data may come from a frame before the capture). It is the case to
look at first if a symptom shows up. The bench's render-target probe checks the cases the renderer models (BENCH.md).

### Pixel positions over guest MSAA, scaled slope bias (2026-11-13)

A guest MSAA surface is drawn as its samples (2x: twice the rows; 4x: twice the columns too), so a fragment's
coordinates count samples. The pixel position a pixel shader asks for (SQ_PROGRAM_CNTL param_gen) is the guest
pixel's again: the translator halves the sample coordinate along each doubled axis (keeping the resolution scale's
fraction, as the reference does at scale). Before, rows were twice too far down: Call of Duty: Black Ops's soft
light halos read the scene's depth at the wrong place and showed as their sharp-edged quads (a lamp over a door).
Black Ops's spawn reference capture: 1.91% to 1.10% of pixels off.

PA_CL_CLIP_CNTL clip_disable was left out here: no Black Ops reference capture changed with it, and an in-game report
of dark walls first blamed on it was the scaled post-processing below. It came back on 2026-12-18 (Fable II), see
"Depth clamped, not clipped, without clipping".

### Data passes at a resolution scale: 1:1 fetches at the guest pixel's centre, half-pixel fill (2026-11-13)

Black Ops builds a colour grading table each frame: a full-screen pass reads a 32x1024 identity table (a texture at
the guest's resolution) one texel a guest pixel with linear filtering and draws the graded 32x32x32 table, which a
later pass reads back as a 3D texture. At 2x each host pixel sampled a quarter of a texel off the console's sample
point, blending neighbouring entries (across the table's slices too); averaged back, black came out 31,24,28 and
dark debris showed flat lavender where the reference is black. Taking one host pixel instead of the average (tried
first) gave other entries of the wrong block: coloured rings in gradients (a TV's glow, floor lights).

- In a pixel shader at a scale above 1, a 2D fetch of a texture at the guest's resolution whose coordinate moves one
  texel a guest pixel along the screen's axes (within 1/64) is made at the guest pixel's centre: every host pixel of
  it gets the console's value. Other fetches (scene textures, magnified or minified) keep the host's detail.
- As the reference does (resolve_resolution_scale_fill_half_pixel_offset), a resolve of a scaled surface drawn with
  D3D's pixel centres gives the first scale/2 host rows and columns of its area the first covered one's values: the
  half-pixel move leaves them uncovered for quads on whole pixels.
- Scaled resolves written back stay averaged; with the above the average is the console's value for such passes.

Reference captures at 2x with 4x host MSAA, pixels off before / after: debris 7.24% / 1.10%, spawn 3.39% / 2.16%,
lamp 8.01% / 5.21%, Pygmalion wall 4.71% / 2.70%. Test: `gfx_render_tests` (at 2x, a black and white column texture
read 1:1 with linear filtering, resolved and written back: every texel exact).

Only passes over the whole target since 2026-11-26: the renderer sets a bit a fetch constant
(`textures_whole_target`, a system constant) when its texture is at the guest's resolution, not patched, and the
size of the draw's scissor in guest pixels; the shader makes the 1:1 fetch at the guest pixel's centre only then.
A texture drawn 1:1 over part of a target is shown, not data: Mirror's Edge draws its menu text from a 256x256 font
page one texel a guest pixel, and at 2x every texel came out a 2x2 block (the patched button glyph pages too, which
have a texel a host pixel of their own). Those now sample at each host pixel (the game's own font smooth, a patched
page sharp). Black Ops's table (a 32x1024 texture drawn over its 32x1024 target) still matches: the four reference
captures above give the same pixels off as before (with the bit never set, debris goes back to 7.24%). Tests:
`gfx_render_tests` (at 2x, a 32x32 gradient texture drawn 1:1 over a quarter of the target: the two host pixels of
every guest pixel differ; patched at twice the size: each host pixel shows its own patched texel).

Polygon offset's slope factor is multiplied by the resolution scale (the guest's unit is 1/16 of a guest pixel; a
host pixel is a fraction of one), as the reference does: less bias at 2x let shadow maps fight with their receivers.

gfx_replay `--dump-resolves` now writes a resolve kept on the GPU into guest memory first (WriteBackForTools), so
depth resolves dump what the replay made instead of zeros.

Tests: `gfx_render_tests` (parameter generation at 2x and 4x MSAA, every sample its pixel's position; at scale 2 a
plane biased by its slope in front of the same plane).

### New render targets and resolve images start as zeros (2026-11-13)

A render target the renderer creates (and its host MSAA image) and a new resolve image are cleared to zeros, as the
console's EDRAM holds before anything is drawn there, instead of what video memory held: a title blending over a
target, or a texture reading part of a destination, before the first clear or resolve showed that as flickering
colours (Black Ops at the start of a match, where its targets are created). The test API's ClearColor and
ClearDepthStencil take the surface before flushing, so its zeros come first. Test: `gfx_render_tests` (three fresh
targets read back as zeros). The reference captures replay unchanged.

### Sync validation of the replays; a frame burst for flicker (2026-11-13)

The zero clears of new images were followed in the same layout by copies into them with no barrier (write after
write): `Transition` adds none when the layout does not change. A barrier now follows the clears. Found with the
Vulkan SDK's validation layer and its synchronization validation over gfx_replay:

    VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=1 VK_LAYER_PATH=<SDK>/Bin
    gfx_replay CAPTURE --scale 2 --msaa 4 [--async --threads 4]

Black Ops's four reference captures replay with no validation error, at 1x and at 2x with 4x host MSAA, with and
without the asynchronous renderer and parallel recording.

The rexglue host's screenshot option records a burst: when `<screenshot>.burst` appears (its text: the frame count,
900 if empty), the next presented frames are written at half size as raw PPM files into `<screenshot>_burst` by a
thread of their own (frames are dropped when it falls behind, and the log says how many). A light missing for one
frame at the start of a Black Ops match was found that way; a capture slows the title too much to show it.

### One thread at a time on the queue (2026-11-13)

The renderer's submitter thread, the presenter (its submit and present, and vkDeviceWaitIdle when the window is
resized), one-time submits and the destructors all used the one Vulkan queue with nothing between them; Vulkan wants
a queue (and vkDeviceWaitIdle, which uses every queue) used by one thread at a time. At a title's start, when the
embedded window follows the title's and the swapchain is made again, the resize's vkDeviceWaitIdle met a frame's
batches being submitted: Black Ops lost the device (or hung a batch, or crashed in the driver) in the first seconds of
about one launch in four at 1440p with 4x MSAA. `Device::queue_mutex` is now held around every use of the queue.
Launched 15 times in a row after it: no failure (4 of 15 the run before). The Vulkan SDK's crash diagnostic layer
showed the way: every submit had completed when the device was lost.

Test: `gfx_render_tests` (one-time submits on a thread of their own beside 100 frames the renderer draws and submits:
every frame right, no submit failed).

### Implicit-LOD sampling; draw time by pixel shader (2026-11-16)

On a small GPU (an AMD Radeon iGPU with 2 compute units, the class of the target devices) Crackdown's city is bound
by the GPU: 45 FPS, 18.3 ms of draws a frame. To see which draws cost it, `ANY360_DRAW_TIMING=1` now also puts the
draws' GPU time by pixel shader in the in-game report (`Any360: GPU draw ms per frame by pixel shader`, the 12
costliest, each with its draws and time a draw), as `gfx_replay` already printed it for a capture. The costliest:
a world shader (4.6 ms, 339 draws), a full-screen shadow pass (2.7 ms in one draw: 12 `tfetch3D` of the shadow map a
pixel) and two other full-screen passes (1.8 and 1.2 ms).

The translator sampled every pixel-shader fetch with the computed LOD with explicit gradients (the coarse derivatives
of the coordinates scaled by 2^LOD, `OpImageSampleExplicitLod ... Grad`). An implicit-LOD sample biased by the same LOD
(`OpImageSampleImplicitLod ... Bias`) selects the same level (log2(|g| 2^b) = log2|g| + b) and hands the texture units
one operand instead of two gradient vectors: 3 address dwords against 9 for a 3D fetch. `Features::implicit_lod_sampling`
(off by default, the reference's translation; the renderer turns it on) does that for computed-LOD fetches without
register gradients; `ANY360_EXPLICIT_GRADIENTS=1` goes back to the gradients for comparisons. The derivatives are taken
where the gradients were (coarse, so per quad), in the same control flow.

- Images: a capture of 29 city frames replayed both ways: 0.04% of the pixels differ on the Radeon, 0.10% on NVIDIA, by
  1/255 at most (the replay is deterministic: the same way twice, 0 pixels differ).
- GPU time on that capture: Radeon 538.7 -> 512.7 ms of draws (-4.8%; the shadow pass -12%), NVIDIA 25.6 -> 23.7 ms
  (-7%; the shadow pass 125 -> 76 us).
- In game on the Radeon, 5 launches a way alternating: 46.4 -> 48.5 FPS (median 46.2 -> 48.0), 10% low 45.9 -> 47.7,
  1% low 45.1 -> 46.8 (rank test z -5.6, -5.6, -6.1); the dips unchanged (1% low 42.4 -> 43.7, not significant);
  private memory 2672 -> 2669 MB. Archived in `docs/perf/archive/2026-11-16-amd-igpu/`.

Tests: `gfx_shader_tests` (a 2D, a 3D-or-stacked and a cube fetch: every sample implicit with the LOD as its bias; with
register gradients, every sample keeps them; without the feature, every sample has gradients), `gfx_render_tests`
(mip level selection and the textured draws with the renderer's setting).

Crackdown takes `--any360_gpu_capture=<file>` (creating `<file>.go` records the next `--any360_gpu_capture_kicks`
kicks) to capture a frame in game for `gfx_replay`.

### Resolves sampled in place (2026-11-16)

A texture over a resolve kept on the GPU was copied out of the resolve's image into an image of its own each time
the resolve changed: about 24 MB a frame in Crackdown's city (four 1280x720 colour and depth resolves, the two
1024x1024 slices of the shadow map, smaller ones), 1.3 ms of the iGPU's frame. On the city capture, skipping every
such copy (timing only) saved 5.6% of the GPU time and skipping those of single-slice textures 4.5%; the copies
were bytes, not barriers (narrowing their barriers saved nothing).

- **In place.** A one-slice texture of exactly the resolve image's size, in its format or its red/blue swapped one,
  samples the image itself: `TextureCache::SetSourceView` asks the renderer for a 2D-array view of it (by format and
  components, the swap undone in the components), and the renderer puts the image in SHADER_READ_ONLY_OPTIMAL before
  the draws recorded next. Its views are retired with the image (`RetireResolveImage`: a scale change, an evicted
  spare, growth, a containing image), and such a view is never kept by fetch constant (`last_view_direct`), the
  image's layout changing with the next resolve or write-back; a write-back puts a sampled image back in
  SHADER_READ_ONLY_OPTIMAL after its copy. Copies out of a source (`SetSourceForCopy`) put it in TRANSFER_SRC_OPTIMAL
  first. Signed views of another format, stacked slices and textures narrower than the pitch are still copied.
- **Exact heights.** Resolve images were as tall as the resolved rows rounded up to 32 (1280x736 for 720 rows), so no
  texture matched one. They are now as tall as resolved; a texture reaching to the end of the last 32-row tile is
  still copied, the rows below the resolve cleared to zeros (what the taller image held).
- A growing resolve image's copy of its earlier rows was followed in the same layout by the blit into it with no
  barrier (write after write); synchronization validation found it once images grew more often, and a barrier now
  follows the copy.

Measured on the Radeon iGPU (cores 8-15):

- Capture replay: 626.9 -> 603.3 ms of GPU time for 29 frames (-3.8%), texture copies 38.4 -> 14.4 ms; before and
  after give the same images (0 pixels differ on the Radeon and NVIDIA, at 1x and 2x); 0 synchronization errors on
  both GPUs (1x; 2x with the asynchronous renderer and 4 threads; 2x with 4x MSAA).
- In game, 5 launches a build alternating: 47.8 -> 49.6 FPS (median 47.4 -> 49.4), 10% low 47.1 -> 48.9, 1% low
  46.1 -> 47.9 (rank test z -5.1, -5.1, -5.5); private memory 2687 -> 2652 MB (the copies' images); the dips
  unchanged (1% low 44.3 -> 44.8; their slowest frame 32.1 -> 42.5 ms, z -1.6: the same streaming hitches of 42-49 ms
  in both builds, inside or outside the period counted as the dip). Archived in
  `docs/perf/archive/2026-11-16-amd-resolve-views/`.

Tests: `gfx_render_tests` (a chain of five resolves to one address, each sampled back in the same batch, with a
red/blue swapped one between them: every pixel right, sampled in place, no copy; a 64-row texture over a 40-row
resolve: copied, the rows below zeros), under the validation layer on NVIDIA and AMD.

### What the shaders cost: pipeline statistics, the zero-multiply rule (2026-11-16)

`ANY360_PIPELINE_STATS=<file>` (VK_KHR_pipeline_executable_properties) writes a line a pipeline with what the driver
made of its shaders (`vs <hash>_<modification> + ps <hash>_<modification> | <stage>: numUsedVgprs=..; ...`), and
`ANY360_PIPELINE_ISA=<dir>` their assembly: the executables' internal representations where the driver gives them,
AMD's disassembly through VK_AMD_shader_info. With `ANY360_DRAW_TIMING=1` and `ANY360_DUMP_SHADERS=<dir>` (microcode
and SPIR-V) over a capture in `gfx_replay`, a costly draw's shader can be followed from microcode to the GPU's
instructions.

Crackdown's city on the Radeon iGPU (Windows driver): the costliest shaders use 41-57 VGPRs, no scratch memory, no
dynamically indexed registers; the full-screen shadow pass runs about 3150 instructions in wave64. Much of their
ALU is the Xenos multiply rule (0 times anything, infinity and NaN included, is +0): `min(|a|, |b|) == 0 ? 0 : a * b`
for each multiplied component (ZeroIfAnyOperandIsZero, the mul/mad paths), three instructions more for each
multiply. Sized on the city capture (timing only):

- without the rule: 622 -> 432 ms of GPU time over 29 frames (-30%; the world shader 13.0 -> 6.6 us a draw), but
  0.05% of the pixels go wrong by up to 152 (NaN and infinities through, as in normalizing a zero vector): the rule
  stays;
- contraction allowed (fused multiply-adds): no change;
- the other exact form Mesa recognizes, `(b == 0 ? 0 : a) * (a == 0 ? 0 : b)`: the same images, no measurable gain.

GPUs have this multiply natively (AMD's v_mul_legacy_f32, D3D9's rule), but SPIR-V cannot ask for it. Mesa's
`nir_opt_algebraic.py` turns exactly the translator's pattern into `fmulz` (`(min(abs(a), abs(b)) == 0.0 ? 0.0 :
a * b) -> fmulz(a,b)`), and RADV sets `has_fmulz` for every AMD GPU (`ac_nir.c`), with `ffmaz` from GFX10.3, the
Steam Deck's: on the primary target's driver the rule is one instruction, and the 30% is the Windows driver's. To
confirm on a Steam Deck or another RADV machine (the same capture's per-shader times), not to work around here.

### What the resolves cost (2026-11-16)

Crackdown's city on the Radeon iGPU: 33 colour resolves (0.95 ms a frame) and 6 depth resolves (0.7 ms). Sized on the
city capture (timing only): the colour resolves' blits are 0.75 ms a frame, the depth resolves' compute pass 0.73 ms;
a copy instead of the blit where no conversion is needed costs the same. The depth resolves move about 4.2 M pixels
a frame at 8 bytes each (34 MB in 0.73 ms), the iGPU's shared memory bandwidth: they are at their floor. Every resolve
is read by a texture before the next one replaces it, but the front buffer's (1280x720, read by the presenter only).
What is left: presenting from the front buffer's source surface (the resolve's red/blue swap and the front buffer's
blue-green-red fetch cancel out), one 1280x720 blit a frame, about 1%; anything more needs textures to read the EDRAM
surfaces themselves until they are drawn into again.

### The multiply rule by comparisons (2026-11-16)

The small draws of Crackdown's city (about 1100 a frame of two depth-pass shaders, 556 and 961 indices a draw, 3 ns
an index) are vertex-bound: their vertex shader is two vertex fetches and about 16 dot products, 917 GPU instructions
on AMD's Windows driver, most of them the Xenos multiply rule. Written `(a == 0 || b == 0) ? 0 : a * b` instead of
`min(|a|, |b|) == 0 ? 0 : a * b`, the rule gives the same results (NaN, infinities and -0 included) and costs one
instruction less a lane where an operand is uniform (a constant register: its test runs once a wave on the scalar
unit). `Features::zero_multiply_by_comparisons` writes it so; the renderer turns it on unless the driver is one whose
compiler folds the reference's form into one native multiply (RADV, Turnip, NVK: Mesa's fmulz, see "What the shaders
cost"); `ANY360_ZERO_MULTIPLY=min|compare` forces a form.

- City capture on the Radeon iGPU: 606 -> 526 ms of GPU time for 29 frames (-13%; the world shader 13.0 -> 10.7 us a
  draw, the shadow pass 2.37 -> 1.96 ms, the depth-pass draws -5 to -11%); 0 pixels differ between the forms on the
  Radeon and on NVIDIA.
- In game on the Radeon (5 launches a form, alternating): 49.4 -> 56.4 FPS (median 49.5 -> 56.4), 10% low median
  49.2 -> 55.7, 1% low median 48.5 -> 54.9 (rank test z -6.0, -4.9, -3.1); private memory 2662 -> 2692 MB (no
  change of the renderer's, the launches' spread). The last two pairs of launches had stalls of 116-284 ms in both
  forms at the same time (the machine, shared with another session's work): their lows pull both means down (1% low
  mean 47.4 -> 49.5; the three clean pairs: steady 49-50 -> 56-58 FPS). Archived in
  `docs/perf/archive/2026-11-16-amd-zero-multiply/`.

Tests: `gfx_shader_tests` (a vector mul and a scalar muls: the comparisons with the feature, the reference's minimum
without), `gfx_render_tests` (the ALU cases 0 * inf, NaN * 0, -0 * inf, 0 * inf + c in a mad, 0 * inf terms in a dp4,
0 * inf in a muls), which `test.ps1` runs with both forms on the machine's GPU.

### The title's window, on every system (2026-11-17)

The binding presented into a Win32 window of its own, a child kept over the title's window, so it could not present
anywhere but Windows ("window surfaces other than Win32 are not wired yet"). It now presents into the title's own
window on every system: the runtime's display window (`rex::Runtime::display_window()`, an SDL window everywhere). The
Vulkan surface is made on it at the start (Win32: its HWND; elsewhere through the runtime's SDL, which its library
exports: `SDL_Vulkan_CreateSurface`, X11 or Wayland, with SDL's instance extensions), but the swapchain only at our
first frame: then the runtime's UI thread detaches its presenter from the window (`Window::SetPresenter(nullptr)`,
the runtime's own "detached" mode), since a native window takes one swapchain at a time, and the next frames are
presented there. Until that frame the runtime keeps drawing its own screens (a title's launcher). Input and focus stay
the title window's, as before; the child window, its window class and the `embed` option (no title turned it off)
are gone. Without a display window (tool mode: tests, tools) frames are rendered and not presented.

Measured on Crackdown (Windows, NVIDIA, 60 FPS cap, the scripted route into the city), against the same build with
the child window: the same frame rate, median 16.6 ms and 1% lows around 55 FPS in both. On Linux (WSL) the binding
makes its surface and device; its frames could not be looked at there: WSL offers only llvmpipe, whose 128 MB storage
buffer range the renderer does not handle yet (a real GPU, RADV on a Steam Deck included, has 4 GB).

Linux build fixes that came with it: `__rdtsc` from `<x86intrin.h>` outside Windows; the SDK's FFmpeg archives on
Linux are `liblibavcodec.a` / `liblibavutil.a` (named after their CMake targets); the thread sampler (the profile
option) needs the Win32 thread snapshot and unwinder, so it is an empty stub elsewhere.

Test: `host_rexglue_tests` (tool mode: no display window, the frames rendered and not presented, said once in the log).

### A black window: FIFO by default (2026-11-18)

Crackdown's window stayed black on Windows (NVIDIA RTX 5070 Ti, driver 32.0.16.1088): the title rendered (its frames
read back from the GPU were right), and every frame was presented with no error, yet the window showed nothing. The
presenter asked for MAILBOX (IMMEDIATE where there was none), FIFO only with vsync. Shown launches, one variable at a time:
MAILBOX and IMMEDIATE black (on every monitor, the primary included; MAILBOX showed once after the window was moved), FIFO
shown, three times (the last as the new default). Each black run had a hidden `__wglDummyWindowFodder` window of NVIDIA's OpenGL driver in the process,
none of the FIFO runs: the driver's layered presentation, which these modes took.

The cause (found 2026-11-19, reproduced outside the title): **on NVIDIA, a window that a D3D12 flip swapchain has
presented to shows nothing from a MAILBOX (or IMMEDIATE) Vulkan swapchain made on it afterwards, even once the D3D12
swapchain is released.** The runtime's own presenter is D3D12 (`DXGI_SWAP_EFFECT_FLIP_DISCARD`) and draws the title's
window first; since "Present into the title's own window" (2026-11-17) our swapchain goes on that same window. Before,
the frames went to a child window of our own that DXGI had never presented to, which is why MAILBOX showed the day before.
`tools/present_probe.cpp` (Windows) shows it: windows 1 to 4 (of five) on one screen, each cleared to a pulsing colour by Vulkan
from a render thread, with every present reported successful:

| Window | Before Vulkan | Vulkan surface made | Mode | Seen |
|---|---|---|---|---|
| 1 | nothing | - | MAILBOX | colour |
| 2 | a D3D12 flip swapchain, 10 presents, released | while the D3D12 swapchain lived | MAILBOX | black |
| 3 | the same | after it was released | MAILBOX | black |
| 4 | the same | while the D3D12 swapchain lived | FIFO | colour |
| 5 | the same | while the D3D12 swapchain lived, on a child window | IMMEDIATE | colour (2026-12-31) |

The monitor does not matter (`vkcube` in MAILBOX shows on the 240 Hz primary and the 165 Hz secondary), nor when the
surface is made (2 and 3). MAILBOX can come back on Windows once the title's window has never been presented to by D3D12:
when the runtime's presenter no longer draws it, or with a fresh window for our swapchain.

The presenter now makes its swapchain with FIFO, the one mode every surface must have, unless another is asked for
(`Presenter::PreferPresentMode`; in the binding `ANY360_PRESENT_MODE=mailbox|immediate`) and the surface has it
(`ChoosePresentMode`, tested in `gfx_vulkan_tests`). FIFO holds a shown window to the display's rate: Crackdown at its
60 FPS cap on 165 and 240 Hz displays did not change (60.0 FPS, as before). Measuring runs are minimized: a minimized
window gets no swapchain, so they are not held to any rate.

What a black window says now: the log names the Vulkan device and each swapchain made (size, format, mode, images),
the first five frames the window did not get with the presenter's reason (the VkResult included), and each report the
frames presented and not. `--any360_gpu_screenshot=<file.png>` (Crackdown) writes the renderer's frame when
`<file>.go` appears: the frame as rendered, without the screen.

### Presents with vsync off (2026-12-22)

The vsync setting now paces only the host's presents; the guest's vertical blanks are chosen apart
(`rexglue::GuestVblankHz`: an explicit `--any360_gpu_vblank_hz` whatever vsync says, else 60 with vsync and 1000
without). Before, every present was FIFO whatever vsync said, so `--vsync=false` still waited for the display.

The binding asks for `PresentModeOrder(vsync, windows)` and the presenter takes the first mode the surface has
(`ChoosePresentMode`, FIFO when none):

| vsync | Linux (Steam Deck, gamescope, Wayland, X11) | Windows |
|---|---|---|
| on | FIFO, in the title's window | FIFO, in the title's window |
| off | IMMEDIATE, else MAILBOX, else FIFO, in the title's window | FIFO, in the title's window (not the default yet, below) |

gamescope and most Wayland compositors offer FIFO and MAILBOX (MAILBOX taken), some only FIFO (FIFO taken).
`ANY360_PRESENT_MODE=fifo|mailbox|immediate` overrides the setting; on Windows `mailbox` and `immediate`, and only they,
go in the child window. Presenting without waiting for the display by default on Windows is one constant,
`kWindowsUnsyncedByDefault` (presenter.h), off. The log says which was asked for and why ("Any360: present mode ..."), and each swapchain's line the mode
taken.

#### The child window on Windows (2026-12-31)

Because of the black window above, a mode other than FIFO is presented into a child window of our own that D3D12 never
presents to (`any360/gfx/vulkan/child_window.h`). It covers the title window's client area, takes no focus and lets the
mouse through (`HTTRANSPARENT`). It is made on the runtime's UI thread, the title window's, so one thread pumps both
and `HTTRANSPARENT` reaches the parent; it follows the parent's size from the parent's own `WM_WINDOWPOSCHANGED` (a subclass), so
the renderer's thread only reads its client area, empty while the window is minimized. It stays hidden until the
runtime's presenter is detached. When it cannot be made, the swapchain stays on the title's window in FIFO and the log
says why.

Seen on screen (2026-12-31, RTX 5070 Ti, `present_probe.exe --child`, 20 s): window 5 (child, IMMEDIATE) shows its
pulsing colour like the control, window 4 (FIFO): three captures of each window's inside, 5 s apart, and the colour
changes; 3687 frames presented in each, none failed. Limits: windowed, on the secondary screen, one card. Not seen:
full screen, the Radeon, a real title, the latency; windows 1 to 3 (the old black window) were not opened that day.
`present_probe.exe --child` opens windows 4 (the control) and 5 (the child) only, for 20 s.

Seen in a title (2026-12-31, Crackdown, RTX 5070 Ti, `--vsync=false`, the build where vsync off alone took the child
window): the title screen shown and animated in the child window in IMMEDIATE; resized, minimized and restored (the child
follows its parent, the swapchain made again); full screen (F11) and back; the window closed cleanly; no present error;
about 2,100 guest FPS (1% low about 1,300). Not seen: the intro, the menu, a keyboard press taking effect, a real mouse
click, the Radeon, the latency. Escape and Space sent to the title window left the title screen as it was. The known cause
(Crackdown ignores Start above about 1,000 FPS) was not separated from a keyboard problem due to the child window: in
this run both give the same result.

Why it is not the default: a title that ignores Start at uncapped rates keeps the player on its title screen, where the
display's rate holds it today. Other titles may do the same.

Not known yet: the latency of a child window. Its presents may always go through the Windows compositor, so without
direct scan-out in full screen.

Tests: `gfx_vulkan_tests` (the order against the modes a RADV X11 surface, gamescope, a FIFO-only Wayland surface and
none offer, and when the child window is wanted), `gfx_child_window_tests` (the child over hidden windows),
`gfx_child_present_tests` (a swapchain on a hidden child, resized and emptied), `host_rexglue_tests` (`GuestVblankHz`).
### Dot products: the rule where it can change the sum (2026-11-17)

A Xenos dp4 was four products, each with the multiply rule (a multiply, two compares, an or and a select), and
three adds: about 19 instructions a lane on AMD's Windows driver where the plain sum takes 7. The rule changes a
product only where a factor is zero: to +0 where IEEE gives -0, or, with an infinite or NaN factor, where IEEE gives
NaN. A -0 cannot change a non-zero sum and a NaN product makes the sum NaN, so the plain sum is the rule's sum unless
it is zero or NaN. `Features::dot_product_rule_on_zero_or_nan` sums plain products (the same order, no contraction),
tests the sum (OpFUnordEqual with 0) and computes the dot product again with the rule in a branch, which a wave skips
when none of its invocations needs it. The renderer turns it on with `zero_multiply_by_comparisons` (where no driver
folds the rule into one instruction); `ANY360_DOT_RULE=0|1` forces it.

- City capture on the Radeon iGPU: 539 -> 523 ms of GPU time for 29 frames (-3%; the depth-pass draws -7 to -14%, the
  world shader -6%). Images: 0 pixels differ on NVIDIA; on the Radeon 2 to 6 pixels in 8 of 29 frames, at one
  character's edge, up to 25/255: AMD's compiler fuses the reference path's products and adds into FMAs (11 FMAs in
  the depth pass's vertex shader against 1) despite NoContraction, a vertex lands one rounding step away. The new
  path keeps the roundings SPIR-V asks for, as NVIDIA's driver does with both.
- In game on the Radeon (5 launches a way, alternating): 57.7 -> 60.0 FPS (median 57.8 -> 60.1), 10% low 57.1 ->
  59.3, 1% low median 56.5 -> 58.7 (rank test z -6.1, -5.6, -3.8); the dips unchanged (1% low 52.3 -> 51.3,
  z +0.1); private memory 2682 -> 2677 MB. The GPU now runs 15.9-16.6 ms a frame: the city is at 60 FPS on the iGPU.
  Archived in `docs/perf/archive/2026-11-16-amd-dot-rule/`.

Tests: `gfx_shader_tests` (a dp4: the zero-or-NaN test of the plain sum with the feature, none without),
`gfx_render_tests` (the dp4 cases: plain sums, and 0 * inf terms through the rule's branch), which `test.ps1` runs
with each combination of the two rule features.

### One viewport for every draw, partial resolve sources (2026-11-23)

Mirror's Edge showed flickering dotted lines over large slanted surfaces, and Call of Duty: Black Ops dotted
artifacts: Unreal Engine 3 and Call of Duty draw a depth pre-pass, then colour passes with an EQUAL / GEQUAL depth
test. The host viewport the guest's window coordinates went through was the bound targets' size: the pre-pass (a
2048-row depth target alone) and the colour pass (a 1024-row colour target bound too) rounded the same vertices
differently, a vertex now and then crossed a subpixel step, and the depths differed in their last bits. The viewport
is now one size for every draw, the largest power of two the device takes (at most 16384). `gfx_render_tests`
"depth pre-pass then EQUAL with a shorter colour target" passed 2085 of 4096 pixels the old way, 4096 now.

A texture larger than the last resolve at its address (Mirror's Edge's shadow maps, resolved at 64 to 864 rows to
one address, sampled as 864x864) takes the resolve's rows from the GPU and keeps its own rows below, when it already
holds them. Occlusion queries can be answered with a fixed count instead of counted (`SetOcclusionCounts(false)`,
`GraphicsOptions::occlusion_counts`): Mirror's Edge's culling makes small models flicker with real counts, a cause not
found yet; Crackdown keeps real counts for its light flares. Archived in `docs/perf/archive/2026-11-23-one-viewport/`.

### k_16_16_16_16 resolves on the GPU (2026-11-23)

A k_16_16_16_16 colour target (EDRAM format 5, held as R16G16B16A16_SNORM at a 32nd of its -32...32 range) resolved
to a k_16_16_16_16 texture (format 26) went through the CPU: read back, converted texel by texel (`lround`), written
to guest memory, uploaded again. Unreal Engine 3's exposure and bloom chain does this several times a frame, and in
Mirror's Edge at 1440p with host MSAA 4x it was about 20 ms a frame of the renderer's thread. When the device can
store R16G16B16A16_UNORM images (`shaderStorageImageExtendedFormats`), the resolve is now a compute pass
(`fixed16_shader.cpp`, `VulkanRenderer::Fixed16Pass`) writing a GPU source like the other GPU resolves: each texel is
the average of its pixel's samples (summed as 16-bit integers, rounded half away from zero), times 32 and 2^bias,
clamped, rounded to 16-bit unorm, every product NoContraction in the CPU path's order, so the words are the same; at
a host scale above 1 every host pixel is kept instead of the top-left one. Without the feature the CPU path is
unchanged. `gfx_render_tests` "k_16_16_16_16 resolves on the GPU" compares every word with the CPU path's at 1x and
2x MSAA and biases -6, 0, +1 (0 of 73728 differ on NVIDIA and Radeon). Archived in
`docs/perf/archive/2026-11-23-fixed16-resolves-gpu/`.

### Host MSAA samples pooled (2026-11-23)

A surface that goes back to one sample (`DropSamples`: drawn in a pass mixing one-sample and multisampled targets, or
a depth target drawn alone through a frame) and gets its samples again when a resolve clears it whole
(`GiveSamplesBack`) created and freed its multisampled image each time: in Mirror's Edge at 1440p with 4 samples a
160 MB RGBA16F image a frame. The dropped image (with its integer view) now goes into a pool once its batch has run
(`FinishBatch`); `CreateSamples` takes one of the same size, format and sample count first, and an image unused for
2 s is freed at a swap (`FreeSpareSamples`). `ANY360_NO_SAMPLE_POOL=1` switches it off. `gfx_render_tests` "host MSAA
samples pooled" checks the reuse and that pooled samples draw the same bytes as fresh ones. `gfx_replay` takes
`ANY360_LOG_ALLOCATIONS=1` like a title (every buffer and image created, with its caller). Archived in
`docs/perf/archive/2026-11-23-msaa-sample-pool/`.

### The frame counter, for every title (2026-11-23)

`--any360_fps_overlay=true` draws Any360's frame counter over the top-left corner of the picture, whatever the title:
the setting is Any360's own (`layer/host/rexglue/src/settings.cpp`, read by the binding with `FpsOverlay()`), so no
port defines or reads it. A title's own `GraphicsOptions::show_fps` (the `any360_gpu_show_fps` some ports define) still
switches it on as before; either one is enough. Three lines, refreshed twice a second:

    60 FPS 16.7 ms (max 18.3)                         the last half second: frame rate, mean and slowest frame
    median 16.7 ms, 10% low 58, 1% low 52 FPS         the last 512 frames (gfx::FrameTimeWindow)
    GPU 2.9 ms CP idle 64%                            the batches' GPU time a frame, the command processor idle

The figures come from the same code as the report's "frame times: median ..., 10% low ..., 1% low ..." line
(`gfx::SummarizeFrameTimes`, `layer/gfx/include/any360/gfx/frame_counter.h`, the binding's first version kept as the
tests' reference). The text is rasterized in the 5 x 7 font of `frame_counter.h` (one font pixel per 540 lines of the
window, 1 to 4: 1 at 720p, 2 at 1080p and 1440p) into a buffer of each of the presenter's three frame slots when it changes, so a new text never waits
for the other frames in flight (the first version waited on their fences twice a second); each frame the band is
copied onto the swapchain image after the frame's blit (`vk::RecordOverlayCopy`). Off, nothing runs: the binding does
not call its counter and the presenter records nothing for an empty text.

`--any360_gpu_screenshot` reads the renderer's frame, not the swapchain image: with `--any360_fps_overlay` on (a title's
own `show_fps` leaves its screenshots as they were), the screenshot has the counter composited the same way at the
frame's own scale (`gfx::CompositeOverlayRgba`), so a screenshot shows what the window showed.

Tests: `gfx_overlay_tests` (in `test.ps1`, and under the validation layer on each GPU): the statistics against the
first version, the text, every glyph against hand-drawn and scaled references, clipping, the screenshot composite,
and the presenter's copy on the GPU read back pixel for pixel. Its `--bench` gives the cost a frame on and off
(see [docs/perf/README.md](perf/README.md)). The Any360Launcher's Video options have a toggle that passes the flag.

### Any360's keys (2026-11-23)

Any360 binds four keys in every title on the binding (`layer/host/rexglue/include/any360/host/hotkeys.h`), through the
runtime's key binds: each is a setting (`bind_any360_*`) the player can move to another key, and the title never sees
a bound key. The runtime keeps F3, F4, F7 and Backtick (its overlays); a title keeps the others.

| Key | Setting | What it does |
|---|---|---|
| F2 | `bind_any360_fps_overlay` | shows or hides the frame counter (`--any360_fps_overlay` sets it at the start) |
| F5 | `bind_any360_screenshot` | the frame as rendered (with the counter when shown) to `<user data>/screenshots/any360_<n>.png` |
| F6 | `bind_any360_profile` | samples every thread for `any360_profile_seconds` (10 when 0): `profile.txt`, `profile.csv` in the logs |
| F8 | `bind_any360_gpu_capture` | records the GPU's next `any360_gpu_capture_kicks` kicks for `gfx_replay`, to `any360_gpu_capture` or `<user data>/captures/any360_<n>.a360cap` (the title's data: it stays on the machine) |

They replace the titles' own keys for the same work (Crackdown's F2 corner counter, F6 thread profile and F8 HLE
capture). The trigger files (`<path>.go`) still work for scripted runs. `<user data>` is the title's user data folder (`--user_data_root`,
the runtime's `user_data_root()`; ReXGlue's default is `Documents/<executable name>`): writable on every system and
known to the launcher, whose Screenshots module shows `<user data>/screenshots` on the game's page. Not the working
directory, which depends on how the title was started and is read-only where a title is installed (Program Files,
`/usr`). Without user data (tool mode) the folders are relative to the working directory, as before
(`TitleDataFolder`, hotkeys.h). Tests: `host_hotkeys_tests` (one key each,
none of the runtime's, the numbered files).

### Tessellation (2026-12-03)

A draw is tessellated in explicit major mode (`VGT_DRAW_INITIATOR` major mode, or a primitive type from 0x10) with
`VGT_OUTPUT_PATH_CNTL` path_select 1; `VGT_HOS_CNTL` tess_mode chooses discrete (0), continuous (1) or adaptive (2).
The modes the reference draws, and only those (anything else fails the draw with its mode and type):

| Primitive type | tess_mode | Translated vertex shader | Control points a patch |
|---|---|---|---|
| kTriangleList (4) | 0, 1 | `kTriangleDomainCPIndexed` | 3 |
| kQuadList (13) | 0, 1 | `kQuadDomainCPIndexed` | 4 |
| kTrianglePatch (0x11) | 0, 1 / 2 | `kTriangleDomainPatchIndexed` | 1 / 3 edge factors |
| kQuadPatch (0x12) | 0, 1 / 2 | `kQuadDomainPatchIndexed` | 1 / 4 edge factors |

The pipeline is a patch list of four stages: a helper vertex shader, a control shader, the title's vertex shader
translated as the evaluation stage (the vendored translator's domain variants: equal spacing for discrete, fractional
even otherwise, clockwise), and the pixel shader. The helper stages are built with the vendored SPIR-V builder
(`layer/gfx/src/vulkan/tess_shader.cpp`), the way the depth copy is, and read the system constants:

- the vertex shader turns each index into a float: the index plus `VGT_INDX_OFFSET`, 24 bits, clamped to
  `VGT_MIN_VTX_INDX`/`VGT_MAX_VTX_INDX`. With adaptive tessellation the index buffer holds 32-bit IEEE floats (one a
  patch edge, 8-in-32 like any 32-bit index): the value is the float + 1, clamped to `VGT_HOS_MIN_TESS_LEVEL` + 1 ...
  `VGT_HOS_MAX_TESS_LEVEL` + 1. The indices reach it already in host order (the batch's index copy swaps them), so
  it swaps nothing;
- the control shader writes the patch's control point indices, or its patch index (adaptive: the primitive index plus
  the offset, clamped), and the levels: `VGT_HOS_MAX_TESS_LEVEL` + 1 on every edge and inside for discrete and
  continuous; for adaptive the edge factors (triangles: outer = factors 1, 2, 0, inner = their least; quads: outer =
  factors 3, 0, 1, 2, inner = the least of 2 and 0, of 1 and 3).

The device enables `tessellationShader`, and `multiviewTessellationShader` where it has it; the translated
evaluation stage reads the view index like the vertex stage (the second view's NDC offset, a 2x pass drawn as views). The constant, shared
memory and vertex texture bindings are visible to the evaluation stage, the system constants to the control stage.
A tessellated draw fails, rather than drawing something else, on a device without tessellation shaders, in a 2x pass
drawn as views without multiview tessellation, and for adaptive tessellation without 32-bit DMA indices or
`fullDrawIndexUint32` (the factors' bits are index values far over 2^24). Its pipelines are not recorded as warm-up
recipes (a recipe knows a vertex and a pixel shader only), and its vertices are not run on the CPU for the draw's
extent.

Differences from the reference: the reference's adaptive vertex shader converts the index to a float numerically
(`float(value)`), so a factor of 4.0 (0x40800000) would become about 1.08e9 and clamp to the maximum; the index
buffer holds IEEE floats (the reference's own primitive processor says so and refuses 16-bit ones), so Any360
reinterprets the bits. The tests whose top edge factor is 1 (two segments) tell the two apart. Line patches (type 0x10 with tessellation, `kLineDomain*`) are refused like the
reference refuses them.

Primitive types 0x11 and 0x12 are listed on the progress chart under their 2D names (`k2DCopyRectListV1`,
`k2DCopyRectListV2`; 0x10 is `kExplicitMajorModeForceStart`). Their patch meanings (`kTrianglePatch`, `kQuadPatch`)
are now drawn and tested; the 2D meanings are not, and the chart does not mark them native.

Tests: `gfx_render_tests` "tessellation:*" (in `test.ps1`, and under the validation layer on each GPU, 0 messages on
NVIDIA and Radeon). A hand-encoded vertex shader places a domain point (u, v) at x = 2u - 1, y = 8u(1 - u)v - 1 plus
the vertex its control point or patch index fetches (index 5 holds (0, 0, 0.5, 1), the others zero: w 0, nothing
drawn), so an untessellated patch covers no pixel and each case checks pixels well inside and outside the curve:
quad and triangle lists (discrete, continuous), quad and triangle patches (continuous, with `VGT_INDX_OFFSET`),
factor 2.5 (discrete: three segments, a flat top; continuous: four, a point at the apex), adaptive quads with the top
edge factor 1, 14, every factor clamped by `VGT_HOS_MAX_TESS_LEVEL` and raised by `VGT_HOS_MIN_TESS_LEVEL`, adaptive
triangle patches (every factor 14; the curved edge's factor 1, the others 14), culling (exactly one of cull front /
cull back draws it), and a 2x MSAA pass drawn as views (a tessellated rectangle whose edge falls between a pixel's two
samples covers the same samples as the plain draw: the evaluation stage takes the view's offset). NVIDIA and Radeon
give the same pixel counts in every case. Not covered: discrete triangle and quad patches, immediate indices;
strips and fans are not tessellated (as in the reference).

### k_16_16_16_16 resolves to half-float and 8-bit textures, 3D mip levels, unstacked 2D (2026-12-04)

Split/Second's main menu drew its 3D background magenta, garbled and repeated 2x2: three paths were refused.

**Resolves from a k_16_16_16_16 target** (held as R16G16B16A16_SNORM, a 32nd of the guest's -32...32) to a
k_16_16_16_16_FLOAT texture (format 32: its HDR, bloom and luminance chain, 1280x672 down to 8x8, 203 a run) and to a
k_8_8_8_8 texture with the red/blue swap (format 6, 1280x672). They are converted as the reference's resolve shaders
do (`resolve_full_64bpp_cs`, `resolve_full_32bpp_cs`, decompiled from its SPIR-V): each sample's 16-bit word times
32/32767, no lower than -1; the selected samples summed in order, times 2^bias / samples; then `packHalf2x16`, or
clamped to 0...1 and rounded to 8 bits (`* 255 + 0.5`), red and blue swapped (`.zyxw`) when the destination asks. On
the GPU it is the k_16_16_16_16 compute pass (`fixed16_shader.cpp`) in three more modes (`Fixed16Mode`): to an
R16G16B16A16_SFLOAT image, or to an R8G8B8A8_UNORM image with red and blue swapped in the shader (the bytes a
B8G8R8A8 image would hold: R8G8B8A8 storage is core, B8G8R8A8 is not). The resolves the GPU path does not take (one
sample of a 2x pixel, a swapped half-float destination) are converted the same way on the CPU. A resolve image
reused at the same address is grown again when it lacks the usage the pass needs (an 8-bit resolve there before had
no storage usage).

**3D textures with mip levels** (texture 11, 189 draws a run), laid out as `texture_util::GetGuestTextureLayout`
does: the level count from the longest of width, height and depth; each level's z slices half the one above's; a
mip level holds the base's depth (aligned to 4) in z slices of its own row pitch times its tile-aligned rows, aligned
to 4 KB, the levels one after the other from the mip address; the 3D tiling's height is the level's tile-aligned
rows; levels in the packed tail at their x / y offsets, and, for a 3D texture deeper than it is wide, at z offsets
(`GetPackedMipOffset`).

**2D textures with a stack depth but not stacked** (fetch constant word 1, bit 10, clear) have one layer, as in the
reference (the stack depth was read whatever the bit said).

Not done: Split/Second's 1280x672 depth texture (k_24_8_FLOAT) is stacked, two layers, over a GPU depth resolve of
1280x256 at its base: a texture of several layers uses GPU sources only when every layer has one of its full height,
so it is read from guest memory (39 times in the main menu capture; 30 before, when fewer draws were made). Whether
the title's two layers and 672 rows come from resolves the cache could join is left to a later step.

Tests (`gfx_render_tests`): "k_16_16_16_16 resolves to k_16_16_16_16_FLOAT and k_8_8_8_8" compares every value with
the reference's formula from the target's own words (formats 32, 6, 6 swapped; 1x, 2x averaged on the GPU, 2x one
sample on the CPU; biases -6, 0, 1; a gradient, and a colour with values under -1 and between -1 and 0); "3D texture
mip levels (linear)" and "(tiled, packed)" sample each level alone; "2D textures with a stack depth, not stacked".
Archived in `docs/perf/archive/2026-12-04-gfx-fixed16-convert-3d-mips/`.

### Split/Second in a race: resolves to formats that write nothing, stacked slices from resolves, one sample of 2x on the GPU (2026-12-04)

Split/Second's race (capture `ss_race.a360cap`, 5 swaps) drew in vertical stripes, and in game spent 1156 ms a frame
waiting on the GPU (CP `WAIT_REG_MEM`): 75 resolves refused, and its lighting pass read its G-buffer and depth from
guest memory, which forced every large GPU resolve under them back to memory.

**Resolves to a format the reference cannot write** (k_1_REVERSE, format 0, 75 a run; k_DXT1 and the other
non-`kResolvable` formats): the reference's `GetResolveInfo` gives them no copy extent, so the copy is skipped and only
the clears, when asked, are made. Any360 does the same: memory untouched, the target cleared or kept
(`resolves_not_written`).

**The frame in bands, a stacked texture's slices each in bands.** The title draws its frame in three predicated tiles
of 256 rows and resolves each to the next 256 rows; a 2x MSAA target's two samples go to two slices of a stacked
texture (slice stride 1280x672x4), the depth the same way into a stacked k_24_8_FLOAT texture. The band path
(each band's rows a whole number of 32-row tiles but the last) now takes each slice of a stacked texture, and the copy
puts each slice's bands in its own layer.

**A slice inside a joined image.** A resolve landing right below an earlier GPU image (same pitch and format) is joined
into it, so a stacked texture's second slice can be rows 672... of its first slice's image. A slice with no source at
its address takes the source whose rows reach over it, at a whole number of 32-row tiles below its base, from those
rows. A resolve now forgets the GPU sources that start within the rows it covers (memory it wrote over): a stale one
there was taken instead.

**A texture around a resolve.** A texture's base and mip levels are separate ranges of memory: each range is checked
for GPU resolves to write back (one before, the base's range only), and a resolve that is not inside any of them stays
on the GPU.

**One sample of a 2x pixel on the GPU** (sample select 0 or 1 of a 2x target, the G-buffer's samples to their slices):
the surface's layers are synced back into its rows, then one blit a guest row takes that sample's host rows
(`resolves_one_sample_on_gpu`). Biased, fixed-format and k_16_16_16_16 one-sample resolves stay on the CPU path.

Results (`docs/perf/archive/2026-12-04-gfx-race-resolves/`): race replay on the RTX 5070 Ti, 75 failed -> 0, resolve
time 811.8 -> 66.6 ms, no more G-buffer, fmt 18 or fmt 23 texture over a resolve read from memory; the stripes are
gone.

Not done: the title's 768x384 k_8_8_8_8 texture whose mip levels 1-3 lie over GPU resolves of 512x192, 256x96 and
128x48 (its bloom chain) is still read from guest memory (the resolves written back first; correct, slower). The
18954 EDRAM alias copies a run are untouched. The CPU one-sample path still gives wrong texels for a 2x surface drawn
as layers (seen while testing, now only reached by biased or fixed-format one-sample resolves and 4x).

Tests (`gfx_render_tests`): "resolves to a format they cannot write" (formats 0 and 18, with and without clears);
"texture around a resolve" (base and mips around a stale 288 KB resolve: 0 waits, 0 write-backs); "stacked depth
texture over bands" (two slices of two bands each); "stacked texture over a joined resolve" (two 288-row slices, the
second joined below the first, each sampled from its rows, after stale sources in the range); "2x MSAA one-sample
resolves" (samples 0 and 1 of a drawn triangle, on the GPU).

### Memexport without a GPU wait per export (2026-12-09)

Every memory export used to submit its batch and wait for the GPU, then copy the declared stream back into guest
memory (only its changed words since 9c6f0d3). Split/Second makes 162 exports a frame, 122 declaring a 66 MB stream
and writing a few KB: 776 ms of rendering a frame, 1.0-1.3 FPS in a race.

Exports drawn as compute dispatches (no rasterization) now log their stores: the memexport translation writes each
store's dword address, value and mask into a log buffer, a fixed number of entries an invocation (one a store site
of the shader; the region is cleared first, so a store not reached is a mask of 0). Nothing of the stream goes to
the GPU or comes back. Once the batch has run, the completion thread writes the masked stores into guest memory, as
a CPU write the renderer made (pages watched as usual, not counted as hot). Before that, a read of an exported range
lands it first: a texture over it, DMA indices from it, or an upload that is not staged wait for the batch. A staged
upload over a range whose logs have not landed yet is followed in the same batch by those logs written again into
video memory (an apply compute pass: per log, entry and upload region, `atomicAnd` of the mask's complement then
`atomicOr` of the masked value), so the upload's older words do not undo the exports and nothing waits.

Kept synchronous: rasterized exports, shaders whose stores cannot be counted (loops, calls, backward jumps), and
logs over 8 MB.

Bench v2 at --scale 2: exports 60.3 -> 184.7 FPS (lane A), 40.3 -> 80.2 (2 cores + Radeon), 126 batches and 125
waits a frame -> 2 and 0; exports-stream 0.72 -> 254.1 and 0.46 -> 89.5 FPS, 0 wrong elements and guard words. The
Split/Second race replay: GPU 578.8 -> 276.0 ms a frame, 8421 -> 389 MB of guest memory copied, 120 of 162 exports
logged with 0 waits. 8 captures (Black Ops x4, TDU, The Simpsons, Mirror's Edge, Split/Second) pixel-identical
(`docs/perf/archive/2026-12-09-gfx-memexport-log/`).

Tests (`gfx_render_tests`): "logged memexport" (lands at the batch's fence with its completion held 300 ms, a texture
read over it waits once, a CPU write beside it is kept); "logged memexport under a later upload" (a staged upload
over the stream while the export is in flight: written again on the GPU, video and guest memory right, no wait).

### The title's 2x MSAA as one sample, opt-in (2026-12-09)

`GraphicsOptions::guest_msaa_one_sample` (or `ANY360_GUEST_MSAA_ONE_SAMPLE=1`, `gfx_replay --guest-msaa-one-sample`)
draws a guest 2x pass as views with sample 0's layer alone; what reads sample 1 reads sample 0, so a resolve averaging
the samples gives sample 0 and the edges are not smoothed. Off by default; the player sets it for every title with
`--any360_guest_msaa_one_sample=on|off` (empty: the title's choice). Half the pixels a 2x pass shades: Crackdown's
city on the Radeon iGPU at 720p on 2 cores 47.0 -> 35.7 ms a frame (docs/perf/archive/2026-12-09-n100-guest-msaa-one-sample).
Test: `gfx_render_tests` (2x MSAA drawn as one sample).

### Render scale and host MSAA, one setting for every title (2026-12-24)

`--any360_render_scale=1..4` and `--any360_msaa_samples=1|2|4|8` set the resolution scale and the host MSAA over the
title's `GraphicsOptions::resolution_scale` and `msaa_samples`; 0 (the default) leaves the title's choice, and a value
they do not take is logged and leaves it too. The log line "render targets at Nx the title's resolution, M sample(s) a
pixel (host MSAA)" says what the renderer runs with. Host MSAA does not add to the passes of a title's own 2x MSAA:
drawn as views, they keep the title's two samples. The period report's line "draws per frame in the title's own
MSAA: A at 2x, B at 4x, of N" says how much of a frame that is.
Tests: `host_system_tests` (the values), `host_rexglue_tests` (the settings reach the renderer).

### 2x depth layers loaded whole (2026-12-10)

When rows written outside a 2x surface's layers are loaded into them again, a depth surface's layers take all its
rows (colour: the stale band only). A copy into part of a D32S8 depth layer left the next pass's depth test on stale
per-tile data on AMD: random 8x8 blocks of the Radeon's Crackdown city replay rejected, no two runs alike; barriers did
not order it. Radeon replays now byte-identical run to run at scales 1 and 2, NVIDIA frames unchanged; cost on the
copies' GPU time: NVIDIA 11.3 -> 12.9 ms a frame (scale 1), Radeon 133 -> 152 ms
(docs/perf/archive/2026-12-10-radeon-2x-depth-load). Test: `gfx_render_tests` (2x depth layers loaded again over a band).

### EDRAM alias rows taken in down to the scissor (2026-12-11)

A surface takes in the rows another surface over the same EDRAM wrote since (SyncAliases) only above the rows the
draw or read needs: a draw's scissor or vertex bottom, a resolve's or read-back's last row. The rows below stay older
in it (their version and writer kept) until a draw or a read reaches them. Split/Second's race draws a tall target
(base 0, 2048 rows) above two shorter ones at bases 512 and 1024 every draw: each draw copied the other two's rows into
it whole, 3791 copies of 1280 x 512 a frame. Race replay: 56876 alias copies over 15 frames -> 146 on NVIDIA (GPU
269 -> 72 ms a frame, the same as with no alias copy at all), 37915 -> 96 on Radeon (1370 -> 245 ms); frames identical
to before on NVIDIA at scales 1 and 2 and on Radeon at scale 1 (at scale 2 the Radeon's top 5 rows differ from run to
run, before as after: docs/perf/archive/2026-12-11-edram-alias-rows-needed). Test:
`gfx_render_tests` (EDRAM aliasing, rows below the scissor).

### Barriers around the half-pixel fill of a scaled resolve (2026-12-12)

At a resolution scale with D3D's pixel centres, a resolve's first `scale / 2` host rows and columns are copied from
the next one (vkCmdCopyImage within the image). After a resolve through a compute pass (a k_16_16_16_16 target
converted, a biased half-float resolve) the image is in GENERAL already, so the transition before the copies recorded
no barrier: the copies read and overwrote texels the pass had not written yet. On the Radeon iGPU at scale 2 the top
host row came out different from run to run (Split/Second's race, rows 0-6 of the presented frame, up to 5/255). The
copies now wait for the compute pass's writes, and a scale pass after them (GENERAL too) waits for the copies.

gfx_render_tests runs in the suite's validation pass with synchronization validation (VK_LAYER_VALIDATE_SYNC, shader
access heuristic): a missing barrier is reported on every run, not as an occasional race. The resolve test at scale 2
(both compute paths, 8 resolves, run twice) reports 20 hazards without these barriers and none with them. The view-rows
pass orders its per-part dispatches (disjoint ranges of one buffer bound whole) so that the validation has nothing to
report there either.

ss_race at scale 2, `gfx_replay --bench --repeat 3`, 6 runs a variant: NVIDIA 102.76 -> 102.96 GPU ms a frame,
Radeon 886.1 -> 887.9 (within its spread, 881-906). Frames: Radeon scale 2 now the same in 3 of 3 runs (3 of 5 differed
before); NVIDIA scales 1 and 2 and Radeon scale 1 the same as before. See
`docs/perf/archive/2026-12-12-scaled-resolve-fill-barriers/`.
### FSR 1 at present, opt-in (2026-12-12)

Frames can be scaled to a window larger than them with AMD's FSR 1 (EASU upsampling, then RCAS sharpening; MIT,
`layer/gfx/third_party/fsr1` vendored unchanged) instead of the linear blit. Linear stays the default. A title sets
`GraphicsOptions::upscale = kFsr1` and `fsr_sharpness` (stops of reduction, 0 the sharpest, 0.2 by default;
`ANY360_REXGLUE_UPSCALE`); the player sets `--any360_upscale=linear|fsr1` and `--any360_fsr_sharpness=<stops>` for every
title; `ANY360_UPSCALE` and `ANY360_FSR_SHARPNESS` override both (`VulkanRenderer::SetUpscale`,
`UpscaleFromEnvironment`).

In `RecordFrameBlit`, when the window is larger than the frame on one axis and not smaller on the other: the frame
through the gamma pass (a GPU frame) or copied in (a CPU frame read back from guest memory: under FSR it goes through
`RecordFrameBlit` too, not `Presenter::Present(rgba)`), EASU into an image at the window's size, RCAS into a second one,
then a 1:1 blit onto the swapchain image. The shaders are `src/vulkan/shaders/fsr1_{easu,rcas}.comp` over AMD's headers,
precompiled into `src/vulkan/fsr1_shaders.h` by `tools/fsr1_shaders.py`; RCAS's reads are clamped to the image (AMD's
sample reads outside it at the edges, undefined in Vulkan, black on NVIDIA). The push constants come from AMD's own
`FsrEasuCon` / `FsrRcasCon` built for the CPU (`Fsr1Setup`, `src/vulkan/fsr1_setup.cpp`).

Cost, 1280x720 to the window (GPU ms a frame over the linear blit, `gfx_fsr_bench`): RTX 5070 Ti +0.04 (800p), +0.07
(1080p), +0.11 (1440p), +0.23 (4K); AMD Radeon iGPU +1.7, +3.5, +6.2, +14.0, EASU three quarters of it. Memory: two
RGBA8 images at the window's size (15.8 MB at 1080p); CPU frames under FSR add a host-visible upload buffer a gamma
frame (4 x 3.5 MB at 720p). Tests: `gfx_fsr_tests` (the shaders against the C++ model `tests/fsr1_reference.h` on
edges, gradients and noise at 2x, 1.5x and 720p -> 1080p: each pass within 1 of 255, chained within 7) and
`gfx_render_tests` (the renderer's GPU and CPU frames through FSR against the model). The study's benchmark hung on the
Radeon: every frame of a 4K case in one 4.7 s submission, reset by Windows' GPU watchdog (the device lost, its last
timestamp never written, the wait for it endless); it now submits frame by frame (docs/perf/archive/2026-12-12-fsr1).

### One-sample resolves of a 2x surface from that sample's layer (2026-12-14)

A guest resolve that copies one sample (0 or 1) of a 2x surface drawn as views used to copy both layers back into the
rows image (image to buffer, a compute reorder, buffer to image at scales above 1), then blit that sample's rows a
pixel row at a time. That sample's layer (`SampleLayer(sample)`) already holds it at the destination's rows: the resolve
is one blit from it, and nothing is copied into the rows (the layers stay newer, copied back only when something reads
the rows). It takes the same conditions as the averaging path (colour, layers not stale over the rectangle), any format
a blit takes, and not the k_16_16_16_16 conversion. `ANY360_VIEWS_RESOLVE_ROWS=1` goes back to the copy (A/B).
gfx_replay times the layer copies as their own kind, "2x layer copies" (the runtime log and the bench title add it into
"MSAA resolves"). Split/Second race replay at scale 2: NVIDIA 104.2 -> 60.6 ms a frame, Radeon 876 -> 817, same frames
(docs/perf/archive/2026-12-14-one-sample-resolves-from-layers).

### k_2_10_10_10 targets resolved to k_8_8_8_8 textures (2026-12-18)

A colour resolve from a k_2_10_10_10 target (an A2B10G10R10 host image) into a k_8_8_8_8 texture used to fail
("resolve from host format 64 to format 6 (not yet)") and write nothing (Fable II's logo videos stayed black).
Without an exponent bias it stays on the GPU: the blit converts each component to 8 bits, rounded to nearest (the
2-bit alpha to 0, 85, 170, 255), the red/blue swap kept in the image's component order as for an 8-bit target; small
resolves and front buffers are read back from that image. With a bias it goes through the CPU path, which converts
the 10-bit words the same way (`TenBitToUnorm8`: the selected samples as 0...1, averaged, times 2^bias, rounded to 8
bits). gfx_render_tests checks both paths, with and without the swap, against those values.

### 1D textures (2026-12-18)

A fetch constant of dimension 0 (word 2 the width - 1, up to 2^24 texels) is a 2D image one row high, sampled as the
2D array the shader translator already binds for tfetch1D (Fable II's title screen, one draw a frame refused before).
Laid out as `texture_util::GetGuestTextureLayout` lays 1D textures: each level one row, its pitch aligned as a 2D
level's, every level 4 KB-aligned with no 32-row tile height (the mips from the mip address one after the other).
A width over the device's `maxImageDimension2D` is still refused (the reference maps those to several rows).
Tests: gfx_texture_load_tests "1D textures" (every level of linear k_8_8_8_8 1D textures of 1 to 4096 texels, with
and without a wider pitch, at the reference's addresses); gfx_render_tests "textures (1D)" (tfetch1D of three texels
of a k_32_32_FLOAT row, on NVIDIA and Radeon).

### A resolve on the CPU over one kept on the GPU (2026-12-18)

A resolve kept on the GPU is written into guest memory only when something reads there (a texture that cannot use
the image in place, the CPU). A later resolve on the CPU path to the same memory wrote its texels at once, but left the
older one pending: the next texture read there wrote the older image back over the newer texels. Forza Motorsport 2
resolves its screen on the GPU (k_8_8_8_8, red/blue swap), then next frame its HDR scene on the CPU to the same base,
the front buffer it presents from (its blue race picture has another cause, still open). Before a
resolve on the CPU writes, every resolve kept on the GPU whose memory meets its destination is now queued for guest
memory (`WriteBackResolvesUnder`), landed by the wait the CPU path already does, so the newer resolve lands last.
gfx_render_tests resolves 384x192 texels red on the GPU (too large to be read back), then grey with a bias on the CPU
to the same base, and checks guest memory holds the grey once a texture over it reads there.

### Depth resolved in tiles side by side (2026-12-18)

A title drawing its frame in two predicated tiles side by side resolves each tile's depth to the same destination:
the left one at its base, the right one at the base plus the tiled offset of its first column (Far Cry 3: x 864 of
a 1280x704 frame). Each was an image of its own, so the 1280x704 depth texture over the base found no source whole
and read guest memory: both written back and uploaded every frame.

`JoinContainingResolve` (the colour resolves' rule, shared now) moves such a depth resolve into the earlier depth
image that holds it at a whole tile, and `ResolveDepthOnGpu` stores it there at that place, its rectangle joined with
the one still to write back. Depth only beside it (a column offset): bands one under the other stay separate
sources, which the texture cache composes and stores into in place. An earlier occupant that is not a depth image of
the same scale (a colour resolve there) is replaced, not joined.

- Test: `gfx_render_tests` "depth resolved in tiles side by side": the texture reads 0.25 / 0.75 per half with no
  upload, guest memory gets both halves and nothing below them; a next frame re-resolving the left tile only keeps
  the right one. Without the join: 1 upload.
- Far Cry 3 capture: the fmt 23 (1280x704) and fmt 22 (2304x768) textures over depth no longer miss their source.
- The same depth read as a k_8_8_8_8 texture: next section.

### Depth read as a k_8_8_8_8 texture, made on the GPU (2026-12-18)

A title may sample a depth resolve's memory as a k_8_8_8_8 texture as well as k_24_8 (Far Cry 3 does both at the
same base in one draw). The texture cache had no source for that format, so the resolve was written back and the
texture uploaded from memory every frame.

`TextureCache::SetDepthWords`: a k_8_8_8_8 texture over a depth resolve kept on the GPU, with the same base, pitch
and byte order and within its rows, gets the guest's depth words (depth << 8, stencil 0) as the write-back would
leave them. `VulkanRenderer::RecordDepthWords` copies the resolve's floats to the depth word buffer, runs the
`depth_word` compute pass (`SyncDepthIntoColour`'s) and copies the words into the texture: red is the stencil byte,
green and blue the depth's low bytes, alpha its high byte.

The pass's float to unorm24 now rounds as the write-back's `lround` does: 0.5 is added only from 0.5 to 2^23, and the
product is not fused with the add. Before, 0.75 gave 0xC00000 where memory holds 0xBFFFFF (green and blue 0xFF
against 0x00). `SyncDepthIntoColour` gets the same rounding, which matches the CPU depth resolve.

- Test: `gfx_render_tests` "depth words as a k_8_8_8_8 texture": the words of both tiles, memory still 0xCD, no
  upload, made on the GPU once. Without it: one upload from the written-back memory.
- Far Cry 3 capture (NVIDIA, 3 runs each): no texture over a depth resolve misses its source any more; 147C0000 and
  14B58000 are no longer uploaded. Replay 2034 to 1930 ms (-5%), uploads 1380 to 1345.

### Resolves to k_1_5_5_5 and k_16_16_16_16 on the CPU (2026-12-18)

The CPU resolve path that packs 8_8_8_8 and half-float targets as the reference does (the samples averaged as floats,
times 2^bias, red and blue swapped when asked, clamped and rounded) wrote k_8 and k_2_10_10_10 only. It now also
writes k_1_5_5_5 (5:5:5:1, red in the low bits) and k_16_16_16_16 (16-bit unorm each). Before, these resolves were
refused and every draw sampling them failed.

- A 16-bit element swaps 8-in-16 on its own. 8-in-32 and 16-in-32 span two texels, so those words are swapped after
  the texels are written, pairs of an even x and the next (consecutive in the tiled layout).
- Test: `gfx_render_tests` "resolves to k_8, k_1_5_5_5, k_2_10_10_10 and k_16_16_16_16": seven target/format/byte
  order cases at 1x and 2x MSAA, biases -6 and 0, with and without the swap; 0 of 1,638,400 values differ from the
  reference's.
- Fable II (Bowerstone capture): 8_8_8_8 targets to k_1_5_5_5; 21,928 failed draws before, 0 now (the frames were
  black, now drawn). Far Cry 3: half-float targets to k_16_16_16_16 with a bias; 16 failed draws before, 0 now.

### Depth clamped, not clipped, without clipping (2026-12-18)

A draw with PA_CL_CLIP_CNTL clip_disable (Direct3D 9's screen-space rectangles, its clears among them) is not clipped
on the console, and that includes the near and far planes. The host still clipped z outside 0 to w. Such draws now
use depthClampEnable: no z clipping, and depth clamped to 0-1, as the reference does (no depth clip).

- Fable II clears its heat haze target through a 4x MSAA depth alias of the same EDRAM, with z -3.7e-9. The host
  dropped that rectangle, so the colour kept the depth words of the clear before it (0.75, read as (0, 0, 0, 0.75)).
  The haze pass turned that into a constant vertical offset, which shifted the frame down and smeared its bottom
  rows into vertical streaks around the brazier.
- The flag goes into the pipeline key, and into the recipe's polygon_mode top bit (stores from earlier versions read
  as no clamp).
- Test: `gfx_render_tests` "unclipped rectangle behind the near plane": a rectangle at z 0.75, then one at
  z -3.7e-9, over a colour surface at the depth's base. Before: 0 of 1024 depth words read 0. Now: all 1024 do.
- `gfx_replay --pick` now prints depth-only draws at base 0 too, with their first vertex (a clear's depth is its z).
- 2026-12-19: the clamp now applies with or without a depth target (it first needed one). Burnout Paradise clears
  the leftover half tile row of a 640x360 target (rows 352-359) with a 1x colour-only rectangle at z -3.7e-9: it was
  clipped away, the rows kept an older clear, and the frame's bottom 16 rows (703-718) showed a band. The reference
  sets depthClampEnable from clip_disable alone (Vulkan pipeline cache; DepthClipEnable = !clip_disable in D3D12).
  On a device without depthClamp the draw is still clipped (the reference refuses the pipeline there).
  Test: `gfx_render_tests` "unclipped colour rectangle behind the near plane": before, 0 of 1024 pixels green;
  now all 1024, none below.
- Fable II brazier capture: the 3 haze frames of 7 had streaks before (mean row-to-row change of the bottom rows 1.0
  against 5.7 above them). None now (5.8 against 5.7).

### A resolve's colour clear over colour surfaces of other pitches and formats (2026-12-18)

A resolve that clears its colour target set the word in the EDRAM tiles it covers: the target itself, its group
(same pitch and format) and the depth surfaces over those tiles (ClearColourOverDepth). Colour surfaces of other
pitches or formats over the same tiles kept what they held. They now take the word too, where a host texel is the
word's bytes (k_8_8_8_8 and k_2_10_10_10 hosts, drawn as one image), cleared by tile as the depth surfaces are.

- Fable II clears its 576x360 heat haze target down to row 351 and resolves it down to row 359. On the console,
  rows 352-359 hold what the scene resolve's clear left in those tiles (0, at pitch 1120 as k_2_10_10_10_FLOAT):
  a neutral offset. Here the haze target kept stale rows, and the haze pass smeared the frame's bottom 16 rows.
- Test: `gfx_render_tests` "colour clear over k_8_8_8_8 of pitch 240" and "colour clear over k_2_10_10_10 of
  pitch 160": every EDRAM tile checked. Before: 0 words cleared. Now: 5120 each, the rest kept. The "fresh render
  targets" test moved to tiles no clear reaches (an earlier test's clear now lands in its old ones).
- Fable II brazier capture (0.1.920): bottom 16 rows' mean row-to-row change in the 3 haze frames 0.6-1.1 before,
  3.5-4.0 now (4.0-4.6 just above).

### Half-float targets resolved to k_8_8_8_8 on the CPU (2026-12-18)

A half-float target (k_16_16_16_16_FLOAT, k_2_10_10_10_FLOAT_AS_16_16_16_16: host RGBA16F) resolved on the CPU to a
k_8_8_8_8 texture was refused. It now goes through the same packing as the k_1_5_5_5 and k_16_16_16_16 resolves:
the samples averaged as floats, times 2^bias, red and blue swapped when asked, each component clamped to 0...1 and
rounded to 8 bits, red in the low byte.

- Grand Theft Auto IV resolves a k_2_10_10_10_FLOAT_AS_16_16_16_16 target at 1280x720 to k_8_8_8_8 with the swap
  in its first seconds: 316 draws were not drawn in the first 5 s.
- Test: `gfx_render_tests` "resolves to k_8, k_1_5_5_5, k_2_10_10_10 and k_16_16_16_16": three more cases (both
  half-float targets, 8-in-32 and no swap of bytes), at 1x and 2x MSAA, biases -6 and 0, with and without the swap.
  Before: those 72 scenarios refused. Now: 0 of 2,424,832 values differ from the reference's.

### Colour words drawn over depth become its depth (2026-12-18)

A colour surface whose texels are the EDRAM word (k_8_8_8_8, k_2_10_10_10) drawn over the EDRAM of a depth surface of
the same pitch now becomes that depth surface's depth and stencil there. Before, only the reverse was done (depth words
into a colour surface, SyncDepthIntoColour), plus colour clears into depth. SyncColourIntoDepth is the mirror: before a
depth surface is drawn with or read, the rows a colour surface wrote last are copied out, read as depth << 8 | stencil
(24-bit unorm for D24S8, float24 for D24FS8) by the depth word compute shader's reverse modes, and copied into the
depth and stencil aspects. Like the reverse, only the rows the caller uses are converted.

- Two related changes. A depth target that is only tested no longer marks its EDRAM rows as written: they are
  unchanged, so a colour surface over them stays newer. And a conversion in either direction takes the version of the
  rows it copied, not a newer one: the source holds the same words, so nothing is converted back on the next draw.
- Grand Theft Auto IV draws its G-buffer in three predicated tiles (rows 0-255, 256-511, 512-719), restores the
  screen's depth by drawing its packed words as k_8_8_8_8 at the depth's base, then tests its light volumes against
  that depth. The volumes tested against the last tile's depth instead: nothing below row 512 was lit, the upper rows
  showed ghosted buildings and a translucent car, and the screen was cut at 71% of its height.
- Test: `gfx_render_tests` "D24S8 / D24FS8 restored as colour words": a quad writes the words of depth 0.625 and
  stencil 5A over the depth's tile, with the depth bound but not written. A quad at 0.5 must pass LESS, one at 0.75 must
  not, and a quad must pass stencil EQUAL 5A. Before: 0 of 4096 pixels passed at 0.5 and 0 passed the stencil test.
  Now: 4096 of 4096 each, two conversions per format.

### Surfaces past the end of EDRAM (2026-12-19)

A surface's image now holds all the rows EDRAM has at its pitch (2048 tiles), whatever its base, instead of stopping
at tile 2048. The console wraps the addressing of rows past the end back to tile 0. Here those rows belong to the
surface alone: they alias no other surface (a surface at tile 0 does not see them, nor they it).

- Why: Fable II draws its depth pre-pass at tile 1008 of a 2X 1120x720 target: 1260 tiles, colour masked off. The
  depth stopped at row 592, the end of EDRAM. Its depth resolve and the k_8 shadow mask built from it were empty and
  flat from row 592 down.
- Cost: a surface with a high base is now as tall as one at tile 0 of the same pitch (at most 4096 rows, as before).
- Test: `gfx_render_tests` "depth past the end of EDRAM": a depth surface at tile 2046 (64 wide, a tile a row) reaches
  tile 2048 at row 32. A quad at 0.5 writes the depth over all 64 rows, then a quad at 0.75 must fail LESS everywhere.
  Before: 2048 of 4096 pixels drawn (rows 32-63 none). Now: 4096 of 4096, and 0 at 0.75.
- Not covered: the visible step at row 592 in Fable II (a band of the second predicated tile of its HDR scene) does not
  come from this: rendered again with the depth and the mask whole, the frame does not change. It is still open.

### Colour surfaces of other formats over the same EDRAM (2026-12-19)

A 32-bit colour surface now reads the words a colour surface of another 32-bit format wrote last over the same EDRAM
tiles (same pitch, bases a whole number of tile rows apart). The console has one EDRAM, and a format is only how a
draw or a resolve reads its words. Until now, each format kept its own surface, untouched by the others.

- Why: Far Cry 3 draws its open-world scene as k_2_10_10_10_FLOAT, then resolves the same tiles as k_2_10_10_10.
  The k_2_10_10_10 surface still held what was drawn as k_2_10_10_10 before: a white frame crossed by black dashes,
  one tile (80x8 at 2X) each, where colour clears of another pitch had fallen. After the fix, the replay of its
  in-game capture shows the scene.
- How: `MarkWritten` flags the colour surfaces of other formats over the written rows (`format_over_row`).
  `SyncAliases` then takes each row whose newest writer, across every group, is such a surface
  (`SyncFormatsIntoColour`), only over the rows the caller uses, as depth into colour does. Two cases for the words:
  - between host formats whose texels are the EDRAM word (k_8_8_8_8, k_2_10_10_10, k_16_16, k_16_16_FLOAT,
    k_32_FLOAT), an image copy of the same bits;
  - to or from k_2_10_10_10_FLOAT (four halves on the host), the depth word compute pass in two new modes. Mode 8
    packs halves into 7e3 words as `xenos::Float32To7e3` does: negative, zero and NaN to 0, clamped to 31.875, to
    nearest even, alpha to 2 bits. Mode 9 unpacks the words back, exactly: every 7e3 value is a half.
  64-bit formats (other tile layout) and depth (`SyncDepthIntoColour` / `SyncColourIntoDepth`) are unchanged.
- Test: `gfx_render_tests` "colour formats over the same EDRAM", at tile 1100, 64 wide:
  - k_2_10_10_10_FLOAT cleared to 1.5, 0.125, 31.875, 1 reads back as k_2_10_10_10 `FFF101C0`;
  - -2, 100, 0.251, 0.4 read back as `480FFC00` (clamps, tie to even);
  - every 7e3 code written as k_2_10_10_10 reads back as k_2_10_10_10_FLOAT as `Float7e3ToFloat` of the code, then
    back to the same word;
  - a k_2_10_10_10 write after the float one stays its own, and k_8_8_8_8 reads its bits.
  Before: words 0, 1368 wrong values. Now: 0 wrong values, 0 wrong words.
- Cost: one copy, or one compute pass, per run of rows another format wrote, when a draw or resolve reaches them
  (78 in the Far Cry 3 capture's 8 frames).
- Bench title: the `hdr` scene never clears its k_2_10_10_10_FLOAT target in its own format, so its sky is now the
  front buffer's clear (`FF9A7A50`, drawn last over the same EDRAM) read as 7e3, white, as the console shows it;
  `bench/expected/hdr.txt` written again (NVIDIA, checked on Radeon). Frame rate unchanged (911 FPS before, 918
  after, NVIDIA).

### Why a texture over a GPU resolve read memory instead (2026-12-19)

The "textures over a GPU resolve not using it" diagnostic now says, for each miss:
- the texture's base and the source's, in full, and how far apart they are;
- why the source was not used: the first condition it fails (host format, depth or colour, pitch, endian, width,
  not at a 32-row tile of the texture, overlaid, or the rows it holds);
- when it happened: the frames of the first and last miss;
- the source's age: frames and resolves since it was set;
- what guest memory held of the resolve at each miss: no resolve there, kept on the GPU only, write-back pending,
  write-back landed, or another resolve's write-back.

At its first miss, it also lists every source over the texture, including one starting above it whose rows reach
into it. It also lists the sources dropped there in the last 4 frames and what dropped them: a CPU write, a newer
resolve covering it, trimmed away by a resolve over its first rows, superseded by a containing resolve.

A texture where no source is left but one was dropped lately is a miss too ("no source: dropped by a CPU write"). The
exception is memory a resolve on the CPU wrote, which holds the data.

- Why: Far Cry 3's shop shows tile-wide columns and overexposure in game, but its capture's replay renders it clean.
  The old line (format, size, an offset, the source's size) could not tell why a texture read memory live, nor
  whether that memory held the resolve yet. This is the log to fix it from, after a live run.
- How: `TextureCache::NoteSourceMiss`, only while diagnostics are on.
  - The key stays stable: same texture, same source, same reason. Counts, frames, ages and memory states add up in
    the value.
  - At most 64 distinct misses are kept between two reads; more are only counted.
  - `NoteSourceDrop` keeps the last 32 drops.
  - The renderer answers the memory state (`SetSourceState`) from its kept resolves.
  - Both readers print it with `TextureCache::FormatSourceMiss`: the title's periodic log line, and
    `gfx_replay`'s summary.
- Test: `gfx_render_tests` "miss noted". A 64-wide k_8_8_8_8 texture over a 128-pitch source gives "pitch 128, the
  texture's 64", age 0, 1 resolve since, no resolve there. One over a source a CPU write dropped gives "no source:
  dropped by a CPU write" with the dropped range. Texture uploads 17 → 19.
- Cost: none with diagnostics off; with them on, a map lookup per miss (a draw's texture fetch that already reads
  memory). No frame changes.

### Depth resolves keep the stencil; depth tiles swap their halves (2026-12-19)

The guest's depth word is `depth << 8 | stencil`. A depth resolve on the GPU used to keep only the depth floats, so the
words it gave a k_8_8_8_8 texture over the resolve, and what the write-back left in memory, had stencil 0. Titles that
evict depth and stencil and draw them back over the depth's EDRAM through a colour alias (Far Cry 3 before its lights,
which draw with stencil EQUAL) then lost every stencil mark: its night camp came out unlit.

- `ResolveDepthOnGpu` also copies the surface's stencil aspect into an R8_UINT image beside the resolve (one texel a
  guest texel), in the depth copy's own dispatch (depth_shader.cpp's stencil variants, plain and fused: bindings 3-4,
  an 80-byte push). The image stays in GENERAL behind a barrier on its compute writes only; the depth words and the
  write-back take it to TRANSFER_SRC when they read it. Without r8ui storage images the stencil stays 0, as before.
- `RecordDepthWords` copies it below the depth instead of zeros; `QueueWriteBack` reads it back after the floats and
  `WriteBackTiled` ORs each byte into its word (SSSE3 path, scalar edges and reference alike).
- A depth tile holds its two 40x16-sample halves swapped against a colour tile (xenos.h). `CopyDepthWords` and
  `CopyColourWords` now swap them in the copy, so a restore drawn through a colour alias lands on the right columns
  (before, it landed in alternate 40-pixel columns). Surfaces are laid out in samples, so a half is 40 host texels
  (at scale 1) at every MSAA mode. Limit: halves whose pair lies past the surface's width (a pitch not a whole number
  of tiles, such as 1024 or 864) keep their own columns, as before the swap. That is right where the tile holds one
  value (a clear); on the console those depth columns would keep what they held.

Tests: `gfx_render_tests` "depth resolve with stencil" (texture words and memory hold stencil 5A), "depth over half a
tile" and "colour words over half a depth tile" (a stencil EQUAL draw passes only on the swapped half);
`gfx_write_back_tests` checks the stencil bytes on every path and against the reference.

Cost, Far Cry 3's camp replay (GPU ms a frame in depth resolves, 4 passes x 3 rounds; the RTX 5070 Ti, then the
Radeon iGPU):

| | NVIDIA s2 | Radeon s2 | NVIDIA s1 | Radeon s1 |
|---|---|---|---|---|
| no stencil (0.1.960) | 0.49 | 8.4 | 0.47 | 6.1 |
| a dispatch of its own (0.1.961) | 0.91 | 12.9 | | |
| in the depth dispatch (now) | 0.54 | 12.0 | 0.50 | 9.1 |

On the Radeon, what is left is the stencil read: the same dispatch storing a constant instead takes 9.4 ms at s2
(2.6 ms of the 3.6 are the read, the rest its stores and barrier). Copying the stencil aspect out instead (to a buffer,
then into the image, no shader read; possible at s1 without MSAA) measured far worse: 21 ms on the Radeon, 1.0 ms on
the NVIDIA, so it was dropped. Each depth resolve reads its stencil once a guest texel, the least a resolve that keeps
it can read; skipping resolves whose stencil was never written is the step left. The integer division the
stencil's step needs is taken only at a resolution scale (AMD emulates it): 0.4 ms of the Radeon's cost before.
`gfx_write_back_tests --bench`, 1280x720: depth 0.48-0.50 ms, depth with stencil 0.49-0.54 ms. A depth/colour sync
takes one copy region per half instead of one (regions kept between calls, no allocation). The frame's total grows
more, since the lights now pass their stencil test and draw.

### Captures start from the renderer's resolves (2026-12-19)

A capture taken mid-run held guest memory and registers, not what the renderer kept of earlier frames. Resolves too
large to read back stay on the GPU, and textures over them read the texture cache's GPU sources. The layout those
sources reach over many frames (images joined over several resolves, sources of other pitches trimmed, dropped or
overlaid) was never made again in a replay. Far Cry 3's overexposed scene ran from a source layout like that in game,
while its captures replayed the camp clean: in game a 1280x704 texture missed its source and read memory holding
another resolve; in the replay its source was a joined image and did not miss.

- `Renderer::SaveState` / `RestoreState` (opaque to the capture: chunk `kRendererState`, [CAPTURE.md](CAPTURE.md)).
  The Vulkan renderer (resolve_state.cpp) saves each kept resolve with its image's texels, its rectangle, its
  stale and write-back state (what guest memory holds), its stencil image, the spares a source still reads, and every
  GPU source verbatim (generation, order, rows written, overlaid), once every batch has run (no write-back pending).
  `AsyncRenderer` drains its queue first.
- The title's binding saves it when a capture opens and logs the layout (`Any360: capture start, renderer state:`,
  a line a resolve and a source, images numbered in the order of the resolves' bases).
- The replay puts it back verbatim into its fresh renderer just before the first kick: after the first pages, which
  a replay with the write watch (`--bench`) otherwise reports as CPU writes over the sources (they are applied
  first). `gfx_replay` prints the same layout lines; comparing them with the title's log shows whether the replay
  starts where the game was.

Not kept: the spares no source reads, the small images of scaled write-backs (made again), EDRAM, the textures
cached from guest memory (read again from the capture's pages). A state saved at another resolution scale is not put
back.

Test: `gfx_render_tests` "capture start state": two 256x288 bands kept on the GPU, then a capture whose kicks
present them. Replayed with the state: the same layout (the 21 resolves and 13 GPU sources the cases before left,
line for line) and 0 of 147456 pixels different from the capture's frames. Replayed with it ignored: all 147456
differ.

Cost: only when a capture opens (each kept image read back once, then written with the capture) and when a replay
starts; nothing per frame. The test's state is 1965 KB.

### Resolves join an image at a tiled offset only beside another (2026-12-19)

`JoinContainingResolve` puts a resolve whose base lies within an earlier resolve's image (same pitch, format, scale,
kind) at the place whose tiled offset matches: The Simpsons Game's split screen and Far Cry 3's predicated tiles
resolve the right part at the base plus its tiled offset. A tiled offset matches other places too. Far Cry 3's
camp, with the capture's start state (0.1.963), showed it: its 864-wide resolve to a new 1280-pitch destination at
13734000 matched x 256, row 352 of an older 1280x1760 image at 13574000, below which it lies, and was joined there.
Its destination then had no source of its own, and the 1280x704 texture over it read memory holding a 640-pitch
resolve instead (the overexposed, shifted copies of the frame in game).

A join at x > 0 now needs the resolve beside another: reaching the destination's right side (the right half or tile),
or right of the last resolve there on its rows. Joins at x 0 (bands one under the other) are as before.

Test: `gfx_render_tests` "resolves at a tiled offset of a kept image": a 64-wide resolve at the tiled offset of x 64,
row 64 of a 256x288 image stays apart (it joined before the change: the test fails without it), a 128-wide one at
x 128 joins. Far Cry 3's 0.1.963 capture: the 1280x704 texture over 13734000 finds its source (41 misses a run
before; 13AA4000 and 13E14000 beside it too), the right side of the frame and the character are drawn as in the
capture without the state. Left: a green glow and a noise band over the bottom rows, from the other textures that
still miss there (640x352 ones over 13734000 and 14260000).

Cost: one comparison per candidate image, as before.

### Resolves joined at a row offset; the beside rule after the first frame (2026-12-22)

Three fixes to the joins of `JoinContainingResolve`, found on Far Cry 3's 0.1.968 capture.

- The beside rule of the 0.1.968 change compared a resolve against the union of the image's write-back rectangles,
  kept from frame to frame, instead of the rectangle of the last resolve there. Far Cry 3's three 768-wide shadow
  cascades in a 2304-wide atlas (12D04000) joined in the first frame only: from the second on the union already
  spanned the atlas, so the second cascade stayed apart and the atlas texture read memory ("fmt 22 2304x768 ...
  starting 98304 bytes in", once a draw). `Resolved` keeps the last resolve's own x, y and width (`last_x`, `last_y`,
  `last_width`), set by both GPU resolve paths.
- An overlaid GPU source (`TextureCache::within`) is usable when it is the last one set over the texture's first row:
  the newer resolves end above it. Far Cry 3's 640x352 k_32_FLOAT texture at 14260000, joined at row 160 of 141FC000,
  missed 14 times a replay.
- A resolve joined at x 0 and a row offset into a 4-byte image (`SeedJoinedRows`): before it, the joined rows take a
  bit copy of the newest 4-byte GPU resolve kept over them, which memory holds. Far Cry 3's light rectangles to
  14260000 (k_8_8_8_8) join the image at 14184000 at row 352, over a k_32_FLOAT resolve there; the texture read
  only the rectangles (45 misses, "holds rows -352-320"). The copy runs before the joined resolve's own image is
  erased, once per source.

Tests: `gfx_render_tests` "resolves joined at a row offset" (an overlaid source with no miss; seeded rows that keep
the k_32_FLOAT words around a later 64x64 rectangle) and "three resolves side by side, two frames" (all three join in
both frames). Each fails without its fix. Far Cry 3's 0.1.968 replay: the shadow atlas and 14260000 misses are gone,
so are the 14184000 ones over the joined rectangles (one fmt 29 read of rows 0-320 in one frame is left); Vaas is lit as in game. Left: the world stays dark in replay and moving characters leave a copy each frame
(the trails seen in game), and the band over the bottom rows.

Cost: the beside check reads three more fields; the seed is one image copy per joined source, not per frame.

Found by the test: `WriteBackForTools` (gfx_replay --dump-resolves) returned at once when the resolve's write-back was already recorded in a batch (not stale, pending), so the tool could read memory before it landed (9 of 20 runs). It now waits for that batch as a texture read does (`WaitPendingWriteBack`, shared by both). Titles were not hit: their reads go through the texture path, which already waited.

### Colour words written into depth by a draw (2026-12-21)

`CopyColourWords` (SyncColourIntoDepth) now writes the converted depth and stencil into the depth surface's rows with
a draw: FragDepth and an exported stencil reference, the fragment shader reading the depth word pass's buffer directly
and swapping each tile's halves (depth_stencil_copy_shader.cpp, `DepthWordsDraw`). Before, it used
`vkCmdCopyBufferToImage`. It needs VK_EXT_shader_stencil_export; without it (the RTX 5070 Ti), or with
`ANY360_DEPTH_COPY_IMAGE=1`, the copy stays.

- Far Cry 3 on the Radeon iGPU gave a different image on each replay of the same capture, from the first swap. NVIDIA
  was stable. The first draw that differed (1552 of the 0.1.942 capture) tests GEQUAL against a depth image whose rows
  0-351 the alias path had just copied in. The image's previous depth had been copied out (TRANSFER_SRC) and drawn into
  before. With the depth test off, or with the image's contents dropped (oldLayout UNDEFINED) before the copy, every
  run gave the same result.
- Our use was checked first. The barrier covers the whole image (both aspects, mip 0, every layer), waits for the
  attachment writes before the copy, and makes the transfer writes visible to the fragment tests after it. The
  regions are legal partial copies of each aspect, and sync validation reports nothing. So the transfer is correct
  and correctly ordered: Radeon's hierarchical depth keeps the bounds of what was drawn before over a partial copy
  into the image, a driver issue. A draw keeps them in step.
- Dropping the contents before this one copy was enough to make all of Far Cry 3's digests match. The `SyncAliases`
  image copy between depth surfaces could do the same on Radeon; no capture has shown it yet.
- Test: `gfx_render_tests` "D24S8 / D24FS8 drawn, then restored as colour words, 640x352". A 640x352 depth surface is
  drawn at 0.25 (ALWAYS, written), the words of 0.625 are restored over it through a colour alias, and then quads at
  0.5 (LESS) and 0.75 are drawn, each step in its own submission. Before, on the Radeon iGPU: 1920-3136 of 225280
  pixels passed at 0.5, a different count on each run. Now: all of them, on every run, on both GPUs. The 64x64
  surfaces of the earlier checks passed before as well.
- Far Cry 3's replays on the Radeon iGPU (0.1.942 and 0.1.963 captures): the digests now match from run to run.
  Crackdown city and Split/Second race match before and after on the Radeon iGPU. All four match on NVIDIA.

Cost (`gfx_replay --bench --repeat 4`, pass 3, GPU ms a frame, before -> after):

| | Radeon iGPU | RTX 5070 Ti |
|---|---|---|
| Far Cry 3 0.1.942 (total; "other") | 1180.9 -> 1133.3; 89.3 -> 57.6 | 51.0 -> 51.8 (unchanged path) |
| Far Cry 3 0.1.963 (total; "other") | 1211.6 -> 1167.9; 94.6 -> 64.6 | 52.6 -> 52.4 |
| Crackdown city | 1098.1 -> 1104.0 | 58.1 -> 58.4 |
| Split/Second race | 322.4 -> 316.9 | 36.3 -> 36.3 |

Using a draw is cheaper than the copy on the Radeon iGPU: the partial copy into a compressed depth image cost about
30 ms a frame in Far Cry 3. The other rows are within run-to-run noise.

### Half-float targets resolved to k_8_8_8_8 and k_2_10_10_10 on the GPU (2026-12-25)

A half-float target (k_2_10_10_10_FLOAT, k_16_16_16_16_FLOAT, k_2_10_10_10_FLOAT_AS_16_16_16_16: host RGBA16F) resolved
to a k_8_8_8_8 or a k_2_10_10_10 texture is converted by the resolve compute pass (`Fixed16Pass`, `kHalfToUnorm8` and
`kHalfToUnorm10`, each with its red/blue swapped form) with the arithmetic of the CPU path: the pixel's samples summed,
times 2^bias / samples, clamped to 0...1, red and blue swapped when asked, rounded (255, or 1023 and 3 for the alpha).

- k_2_10_10_10 goes into an A2B10G10R10 image, the swapped components in it as they are in guest memory. It needs storage
  writes on that format; a device without them keeps the CPU path. One sample of a 2x surface keeps it too.
- A front buffer resolved this way with the red/blue swap is presented from guest memory, as the image's order is not the
  one `Swap` presents in place; no known title does it.
- `EnsureResolveImage` takes a spare image up again only when it has every usage asked for: a k_2_10_10_10 image made by
  a blit has no storage writes.
- Tests: `gfx_render_tests` "half floats to k_8_8_8_8 and k_2_10_10_10 on the GPU against the CPU path" and "... at scale
  2"; `gfx_resolve_bench` compares and times both paths at Forza Motorsport 2's sizes.
- Results: docs/perf/archive/2026-12-25-half-to-10-resolve/NOTES.md.

### The waits a title asks of the GPU, counted (2026-12-26)

Register 0x05C8 is WAIT_UNTIL (Mesa's `r300_reg.h`: RADEON_WAIT_UNTIL at byte 0x1720, bit 17 the 3D engine idle and its caches
clean). The command processor does nothing with it. `--any360_count_waits` (off by default; `gfx_replay --count-waits`) adds
one line to the frame report, a frame:

- the writes of the register, by value (seven values apart, the others together), and of them those with a small resolve
  (256 KB or less) still on its way to guest memory, and those after a small resolve kept on the GPU alone;
- the writes followed by an interrupt, a memory write or a fence that reached the CPU while such a resolve was not in guest
  memory: the first signal of each kind after a write counts.

What it does not say: that the title reads the resolve. An early signal is a risk, not a read. A signal given when the
stream is read is counted when the renderer reaches it, a little later. A GPU interrupt is counted when it is posted: the
title's callback runs later, and the resolve may have landed by the time it reads. A replay
waits for the GPU between two pieces of the capture, so a resolve followed by its signal in another piece is not counted.

Tests: `gfx_cp_tests` (the register written three ways, the signals in order, nothing when off), `gfx_render_tests` (a resolve
on its way, landed, kept, none; the line).

### The stream's wait for the 3D engine kept for small resolves, opt-in (2026-12-26)

Register 0x05C8 is WAIT_UNTIL: Mesa's `r300_reg.h` has RADEON_WAIT_UNTIL at byte 0x1720 (dword 0x5C8), bit 17
RADEON_WAIT_3D_IDLECLEAN, and `r300_context.c` writes that bit alone. The XDK's runtime writes the same value, 0x00020000,
before a callback's interrupt when work is pending (Far Cry 3's sub_8365C2F8). The command processor ignored it, so the
interrupt, given when the stream is read, came before the resolves ahead of it were in guest memory.

- `CommandProcessor::SetWaitUntilIdle` (off): a WAIT_UNTIL with bit 17 after a resolve into a texture of 256 KB or less
  makes the memory writes, mirrored scratch registers, fences and interrupts after it wait (`Renderer::WhenCopied`) until
  the small resolves before it have landed, in order. Nothing stops in the stream: a WAIT_REG_MEM on a held write
  compares with the value to come. Once the last one held has run, signals come at once again. A GPU interrupt is held
  until it is posted to the interrupt thread (the host does not wait for the title's callback). The thread that gives
  a signal back after its batch never waits for room in the interrupt queue (`gfx::InterruptQueue`): with 1024 callbacks
  still to run only the stream's thread waits, so a callback that waits for the GPU does not stop the batches it waits for.
- `VulkanRenderer::SetSmallCopiesWritten` (off): small k_16_16 and k_16_16_FLOAT resolves are written into guest memory too.
- `GraphicsOptions::wait_until_idle`, or `--any360_wait_until_idle=on|off`, sets both.
- The other bits (2D engine, host path, idle without clean) are told once in the log and not handled. Far Cry 3
  and Any360's natives write bit 17 alone; the other titles were not checked.
- Log, with `any360_count_waits`, once an address (64 at most): "small resolve WxH format F at ADDRESS: ..." when a signal may reach the CPU
  before that resolve is in guest memory, or when it is kept on the GPU. It does not say that the CPU reads it.

With both options off, resolves are not looked at, signals pass as before and the watched register range ends at the last
scratch register. With either on, the range ends at WAIT_UNTIL (one range, the same number of tests a run), and a run over
the plain registers between the two is written one at a time. The replays of 22 captures hold no such run (2026-12-26).

Limits. A resolve of a small rectangle inside a larger texture does not hold the signals. A batch that holds one is not
released at its submission, nor are those behind it: their fences come when it has run. Cost in replays:
docs/perf/archive/2026-12-31-resolve-signal-order/NOTES.md (none measurable off; on, at most +2% on one capture of one card, not established).
Signals held this way are left out of `any360_count_waits`: with both on, the early signals read 0 by construction, which
does not show that the wait works.
That Far Cry 3's wrong lights come from this is a hypothesis: no run or capture has shown it.

Tests: `gfx_cp_tests` (order, the three ways to write the register, the cases that hold nothing, the log) and
`gfx_render_tests` (k_32_FLOAT, written back before too, k_16_16_FLOAT and k_16_16: the texels are in guest memory at the
interrupt and at the fence with the batch held 200 ms; without the setting they are not at the interrupt).

### k_1_REVERSE: not decoded, no source for its texel layout (2027-01-01)

Sourced: 1 bit a texel (the format table of Forza Motorsport 2's D3D runtime: the byte at 1 + 2 * format, as for k_1).
No source found gives the order of the texels in a byte or word, the tiled layout of texels under a byte, or the
values 0 and 1 are sampled as.

The 1,502 uses in `db/gpu_usage.json` (Forza Motorsport 2, 0.1.938, menu and race captures) are unexplained.
`gfx_replay --features` counts a format for every texture binding a shader declares without reading the fetch
constant's type, so a slot left unset (all zeros; the renderer binds an empty texture) reads as format 0: a possible
cause, not shown. Forza Motorsport 2's race capture of 2026-12-25 replays with no format 0 binding (the file ends in a
truncated chunk); the captures the count was made from were not found.
