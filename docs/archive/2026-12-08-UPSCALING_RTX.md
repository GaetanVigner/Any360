# Upscaling and ray tracing for any360::gfx (study, 2026-12-08)

> Archived 2026-12-30: a study. U0 (FSR 1) is on main since (`any360_upscale`, `any360_fsr_sharpness`, docs/GFX.md "FSR 1 at present"); U1 (fractional per-surface scale) and U2 (temporal) were not started. Its N100 30 FPS goal predates the frame-rate targets in CLAUDE.md.

This is a study only. Nothing in the renderer changed for it. It answers two questions:

1. Which upscalers (FSR, XeSS, DLSS, spatial ones) can any360::gfx use? What does each need from the renderer, and
   where would it plug in? What would it give the N100 goal (Crackdown and Simpsons at 30 FPS at 720p)?
2. Could there be an "RTX Remix for Xbox 360": path tracing and asset replacement driven by the guest's draw
   stream? What would it take, and could NVIDIA's Remix runtime be reused or only its idea?

Sources: [GFX.md](../GFX.md) and `layer/gfx/src/vulkan/renderer.cpp` as of 0.1.590 (8c1e068), and the vendors'
current public pages, read on 2026-12-08 (listed at the end). Hardware facts about the N100 come from `vulkaninfo`,
run inside the `any360-test` container on the owner's NAS (Mesa 25.2.8, ANV, "Intel(R) Graphics (ADL-N)").

## Summary

| Question | Answer |
|---|---|
| What any360::gfx has today | An integer resolution scale of 1-4 (supersampling only, `VulkanRenderer(..., resolution_scale)`). Host MSAA. The final frame goes gamma compute -> `vkCmdBlitImage(LINEAR)` to the swapchain (`RecordFrameBlit`). There is no upscaler, no rendering below the guest's resolution, and no motion vectors. (As of 2026-12-08; since 2026-12-12, branch `fsr-impl`: FSR 1 at present, opt-in, U0 in 1.6.) |
| What makes the N100 faster | Rendering fewer pixels. The N100 is GPU-bound (24-EU Xe-LP at 750 MHz, the game at 230% CPU: docker-stream note, 2026-12-08), and the bench's synthetic city scene (`--objects`, boxes; not a title) is pixel-bound on the Radeon: 4x the pixels cost 5.6x the boxes' GPU time, 2.5x the draws only +0.14-0.5 ms. Whether a real title on the N100 is pixel-bound too is what U0b measures. That needs a resolution scale **below 1**, which the renderer cannot do today. An upscaler on its own changes nothing at 720p output. |
| Upscaler order | U0: a spatial upscaler at present (FSR 1 EASU+RCAS, MIT). U1: a fractional render scale per surface (1/2 and 3/4 first). U2: a temporal upscaler (FSR 3.1 from the MIT FidelityFX SDK 1.1.x) with motion vectors from re-running the guest vertex shader on the previous frame's constants. U3, optional: DLSS, XeSS and FSR 4 behind the same inputs, never on by default. |
| First deliverable | U0, plus a GPU profile of the N100 at scale 1 (GPU ms by kind and by pixel shader). U0 is small and testable to the pixel. It is useful today on desktop and Deck-docked outputs, and U1's output needs it anyway. The profile decides how much U1 can buy. |
| Remix-style path tracing | Not for the targets: the N100 has no ray tracing in its driver (verified), and the Deck's RDNA2 is too weak for path tracing. Doable later as a desktop-only option, through a per-title adapter for the camera and lights. |
| Reusing Remix | Its idea, yes. Its runtime only as a Windows + NVIDIA experiment. The Remix API (C, 64-bit, MIT/zlib) accepts meshes, materials, lights and a camera from a non-D3D9 program, but it is Windows-only and loads Remix's own `d3d9.dll` renderer. |
| Cheaper "remaster" effects | Screen-space effects from the depth we already have (GTAO, contact shadows, SSR) run on every target. Do them before any ray tracing. |

## Part 1: upscaling

### 1.1 What any360::gfx's frame looks like

Each guest render target ("surface", one host image per EDRAM surface) is drawn at `scale_` host pixels per guest
pixel along each axis (`renderer.cpp:175`, clamped to 1-4). The scale reaches:

- surface image sizes (`key.pitch * scale_`, `height * scale_`);
- EDRAM rows (`16 * scale_`) and two-pixel rows (`2 * scale_`);
- the translator's draw resolution scale (`SpirvShaderTranslator(..., scale_, scale_)`);
- resolve rectangles and resolve images (`r.scale`, retired when it changes);
- polygon offset's slope (`bias_scale *= scale_ / 16`);
- the "1:1 fetch at the guest pixel's centre" rule for data passes (`textures_whole_target`, only when `scale_ > 1`);
- the half-pixel fill of scaled resolves;
- MSAA sample offsets (`sample_x * scale_`);
- the pipeline cache key (`scale_ << 8`).

About 50 sites in all.

`Swap` (`renderer.cpp:6387`) presents the front buffer. When the front buffer is the last resolve's destination
(the usual case), it is presented straight from the resolve image or surface on the GPU. Otherwise it is read back
from guest memory (the CPU path). `GammaPass` applies the title's gamma ramp in a compute shader into an RGBA8
image. `RecordFrameBlit` then blits that image into the swapchain image with `VK_FILTER_LINEAR`, keeping the aspect
ratio.

That gives three facts about where an upscaler can go:

- **At present** (replacing the blit) is the only point that is the same for every title. By then the frame holds
  everything the title drew: post-processing, UI and gamma included. Only a spatial upscaler fits there.
- **"Before the UI" does not exist as a renderer point.** The title draws its HUD into the same EDRAM target as the
  scene, before the front-buffer resolve. Separating the two needs a heuristic (draws with depth test and depth
  write off, after the last depth-writing draw of the frame, not covering the whole target), or a title adapter
  that names the pass. Without that, a temporal upscaler at present smears the HUD, and a spatial one also scales
  and sharpens the HUD (acceptable for FSR 1 at small ratios).
- **The scene's colour and depth exist separately only up to the scene surface's resolve.** After that, the title's
  own passes (bloom, tone mapping, colour grading, DOF) read the resolve as a texture at the guest's resolution.
  A temporal upscaler belongs at that resolve: it would write a full-resolution resolve image that the later
  passes read. Their surfaces would then run at full scale while the scene surface ran low. That is the
  per-surface scale of 1.4.

### 1.2 What each upscaler needs

| Input | FSR 1 / RCAS, NIS, SGSR 1 (spatial) | FSR 2 / 3.1 (temporal, analytic) | FSR 4.1 (ML) | XeSS-SR (ML) | DLSS-SR (ML) |
|---|---|---|---|---|---|
| Colour | antialiased, perceptual (post-tonemap) space, before UI and grain | render resolution, LDR or HDR (`FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE`) | as FSR 3.1 | linear, HDR preferred (`XESS_INIT_FLAG_LDR_INPUT_COLOR` for LDR) | linear HDR preferred, LDR accepted |
| Depth | no | yes, 1 float (inverted / infinite flags) | yes | only with low-resolution motion vectors | yes |
| Motion vectors | no | yes, 2 floats at render resolution, any scale (`motionVectorScale`) | yes | yes, R16G16F (low res, high res or NDC flags) | yes |
| Camera jitter | no | yes, per frame (`ffxQueryDescUpscaleGetJitterOffset` gives the sequence) | yes | yes, [-0.5, 0.5] | yes |
| Exposure | no | 1x1 texture, or `FFX_UPSCALE_ENABLE_AUTO_EXPOSURE` | yes | value, texture or auto | value or auto |
| Reactive / transparency masks | no | optional R8 reactive and transparency-and-composition masks | yes | optional responsive mask (0-1, clamped at 0.8) | optional (bias mask) |
| History reset | no | yes, on cuts | yes | `resetHistory` | yes |
| Near/far, FOV | no | not inputs of the upscaler (only for its debug checks) | no | no | no |

The spatial upscalers need nothing the renderer lacks. The temporal ones all need the same four things the Xbox 360
does not give us: **sub-pixel jitter, motion vectors, a scene/UI split, and a scene colour before post-processing**.

### 1.3 What the Xbox 360 gives, and how to get the rest

- **Depth**: yes. Every scene surface has a host depth image, D24S8 or D32S8, and float24 is converted in the pixel
  shader. Its direction is the title's choice per pass (`RB_DEPTHCONTROL`'s compare function, the viewport's z scale and
  offset), so FSR's `DEPTH_INVERTED` flag has to be derived per scene surface from those registers, not fixed.
- **Jitter**: easy. The translator already has system constants for an NDC scale and offset (`ndc_offset`). A
  per-frame sub-pixel offset added there jitters every draw of a surface without touching the guest's matrices. It
  must apply only to scene surfaces. Data passes (the colour-grading tables of GFX.md "Data passes at a resolution
  scale"), shadow maps and UI must stay unjittered, so jitter needs the same surface classification as the per-surface
  scale.
- **Motion vectors**: Xbox 360 titles almost never write them (some 2010-era engines compute per-object velocity for
  motion blur, but in their own layout). Three ways to produce them, cheapest first:
  1. *Camera-only reprojection from depth.* `mv = P_prev * V_prev * (V * P)^-1 * (uv, z)` for every pixel. It needs
     the view-projection matrix of both frames, which lives in the title's vertex shader constants at a slot each
     engine chooses: a title adapter (a small table, the constant register of the view-projection) or a heuristic
     (the 4x4 matrix shared by most draws of the scene pass). Moving objects and skinned characters get wrong
     vectors and ghost. FSR's reactive mask hides part of it.
  2. *Re-run the guest vertex shader with the previous frame's constants.* A translator mode outputs a second
     position: the same microcode evaluated on the constants and vertex data the matching draw had in the previous
     frame. The pixel shader then writes `pos_now - pos_prev` to an extra host-only colour attachment. This needs no
     matrix recovery and is right for moving and GPU-skinned objects, because skinning matrices are constants too.
     Its costs and risks:
     - matching a draw to its counterpart in the previous frame, by shader hash, vertex and index buffer address,
       first index and order in the pass;
     - vertex data the title rewrites every frame (CPU-skinned meshes, particles), whose previous copy must be kept.
       The renderer already copies dynamic data at draw time ("Lessons that shape it");
     - twice the vertex work, which is small next to the pixel work on the N100;
     - an extra attachment in every scene pipeline (the pipeline key grows).
  3. *Optical flow* from the two colour frames (as frame generation does). It is the most generic, but too costly
     for the N100 and noisy on the low-texture surfaces these titles have.

  Recommendation: way 2, with way 1 as a fallback for draws that find no previous counterpart (velocity from the
  camera only, if an adapter gives it, else 0 and reactive).
- **Exposure**: titles tone-map in their own passes, so the scene surface is usually already LDR (k_8_8_8_8) or a
  title HDR format (k_2_10_10_10_FLOAT, k_16_16_16_16, with an exponent bias). Use auto-exposure or the LDR flags
  rather than trying to read the title's exposure.
- **Reactive / transparency mask**: generated by the renderer. Pixels written by draws with blending on and depth
  write off (particles, glass, decals) get a value of 1 in an R8 attachment. Alpha-tested foliage gets a lower value.
- **Scene / UI split**: see 1.1. It is the part most likely to need a per-title adapter.

### 1.4 Rendering below the guest's resolution (what the N100 needs)

An upscaler gives frames only if the GPU draws fewer pixels. On the N100 the output is the guest's own 1280x720, so
the scene has to be drawn at 960x540 (3/4) or 640x360 (1/2) and brought back up. any360::gfx can only multiply the
guest's resolution by 1-4. Going below 1 touches every site listed in 1.1. What breaks or needs care:

- **Integer host rectangles.** Resolves are 8-pixel aligned in guest pixels, and EDRAM rows are 16 guest rows
  (two-pixel rows: 2). At 1/2 these become 4, 8 and 1 host pixels. At 3/4 they become 6, 12 and 1.5, so two-pixel
  rows no longer land on whole host pixels. **1/2 is exact. 3/4 needs the two-pixel row logic and the MSAA sample
  layout rewritten for fractional rows.** Other ratios (2/3, 0.6) have the same problem.
- **Data passes.** Shadow maps, colour-grading tables, luminance chains and lookup textures must not shrink: a
  360p shadow map or a 16x16 luminance target is wrong, not soft. So the scale has to be per surface: scene colour
  and depth at s < 1; anything sampled 1:1 as data, shadow surfaces (depth-only, square, sampled with comparison)
  and surfaces smaller than a threshold at 1. The resolve images already carry their own `scale`, which is the
  start of that.
- **Texture LOD.** Scene textures sampled at a lower resolution choose coarser mips. FSR 2/3 asks for a negative
  LOD bias of `log2(render / display) - 1`. The translator would need a per-draw LOD bias system constant.
- **Slope bias, half-pixel fill, the 1:1 rule**: each is written for `scale_ >= 1` and has to be redone for
  fractions.
- **The pipeline cache key** includes the scale, so a per-surface scale grows the number of pipelines (warm-up
  recipes too).

Expected gain on the N100 (an estimate to be measured, not a measurement): the share of the frame that is
pixel-bound shrinks with the pixel count. That is 56% of the pixels at 3/4 and 25% at 1/2. The rest stays: vertex
work, shadow maps, resolves, data passes, and the upscaler itself (FSR 1 is one or two light compute passes; FSR 3.1 is several heavier passes whose cost on a 24-EU Xe-LP is
unmeasured and has to be part of U2's benchmark). If the N100 frame is, say, 70% scene pixels, 1/2 gives about 1 / (0.3 + 0.7 x 0.25) = 2.1x before
the upscaler's cost, and 3/4 gives about 1.4x. No N100 frame rate or GPU split has been recorded yet (the
2026-12-08 run only says "slow, GPU-bound"). The first step below measures it.

#### Sub-native rendering with the guest's sizes unchanged

The title must keep seeing its own sizes: every register, fetch constant and guest-memory image stays at 720p. Only
host images shrink. At a host scale `s < 1`:

- **Viewport, scissor and window offset.** The renderer already multiplies them by `scale_` into host pixels; at
  `s < 1` the products are fractional. Round the viewport's origin and size, and the scissor's edges, outward to whole
  host pixels so that adjacent tiles and passes do not leave gaps. The NDC transform stays the guest's, so geometry
  lands where it would at 720p, just with fewer pixels.
- **Resolve rectangles.** Guest rectangles (8-pixel aligned) become `rect * s` host rectangles. They are exact at 1/2
  (4 pixels) and at 3/4 (6 pixels). Copies between surfaces at different scales (scene at `s`, data at 1) need a
  scaled blit, not the 1:1 copy used today.
- **Textures sampled from resolves.** A resolve kept on the GPU is `s` times the size the fetch constant says. The
  shader's normalized coordinates still work. Unnormalized fetches and the 1:1 data-pass rule
  (`textures_whole_target`) need the scale of the image they read, per texture rather than one global value.
- **Readbacks and write-backs to guest memory.** Whatever the CPU or a later pass reads from guest memory must be at
  native size: the front buffer on the CPU path, a minimap, save-game thumbnails, a texture the title reads back.
  Today, scaled resolves are averaged down (`s > 1`). At `s < 1` they would be upsampled into the native-size guest
  image (point or bilinear: data is never sharper than it was drawn). CPU consumers then get soft but correctly
  sized data. Logic that reads pixels exactly, such as occlusion by readback or picking, has to keep `s = 1` for that
  surface. That is the "data surface" class.
- **Guest MSAA.** Guest samples are host pixels (GFX.md, "Alpha to coverage"), so a 720p 2x MSAA surface is drawn
  as 1280x1440 host pixels. Its sample layout times `s` must stay whole; at 1/2, 2x MSAA gives 640x720.
- **EDRAM aliasing and depth.** `SyncAliases` and the depth copies work in host rows (`16 * scale_`). They need
  fractional rows at 3/4, or the scale limited to values where the rows stay whole (1/2, 1/4).

#### What it could buy on the N100, against shader-cost fixes

Measured by the main handler on Crackdown, N100 at 720p (ADL-N, 10 W package cap, GPU at 520-570 MHz):

- about 6.5 FPS (about 154 ms a frame), GPU-bound;
- draws 63-73 ms, one pixel shader 18 ms of it;
- guest MSAA resolves 18 ms;
- three post-processing passes 23 ms;
- about 40 ms not attributed in that split.

| Lever | What it removes (estimate from the split above) | Frame | FPS | Effort |
|---|---|---|---|---|
| Today | | ~154 ms | 6.5 | |
| Guest MSAA drawn as 1 sample (an option: the surface keeps its guest MSAA mode, the host draws one sample and resolves copy it) | half or more of the resolves (~9-18 ms) and the sample share of the draws' fill | ~120-130 ms | ~8 | small: the resolve already handles "one sample" |
| Shader-cost fixes (the 18 ms pixel shader, the post passes) | if halved: ~9 + ~11 ms | ~130 ms | ~7.5 | per shader; the zero-multiply rule work showed what the translation costs |
| Scale 3/4 on scene surfaces | pixel work x0.56 on draws, resolves and post (~108 ms -> ~61 ms) | ~107 ms | ~9.5 | large (above) |
| Scale 1/2 on scene surfaces | pixel work x0.25 (~108 ms -> ~27 ms) | ~67 ms | ~15 | large, simplest fractional case |
| Scale 1/2 + MSAA as 1 sample + shader fixes | | ~45-55 ms | ~18-22 | all of the above |

These are upper bounds that assume the draws are all pixel work. The 40 ms not attributed does not shrink with
pixels until it is explained. **No lever alone reaches 30 FPS (33 ms) on the N100.** The order of what to try:

1. Explain the unattributed ~40 ms (a GPU timestamp split of the whole frame).
2. The guest-MSAA-as-one-sample option: small, generic, and a large part of the fill.
3. The shader-cost fixes on the top pixel shaders. They help every target, the Deck included.
4. Scale 1/2 for scene surfaces, presented with FSR 1 (U0), then FSR 3.1 (U2) to win the quality back.

### 1.5 Licensing and platforms

| Upscaler | Licence (* = not re-checked on 2026-12-08) | Source? | Vulkan | Linux | Hardware |
|---|---|---|---|---|---|
| FSR 1 (EASU + RCAS) | MIT* (FidelityFX-FSR repository; also in FidelityFX SDK 1.1.4, whose `LICENSE.txt` is MIT) | yes, HLSL/GLSL headers | yes | yes | any GPU |
| NIS (NVIDIA Image Scaling) | MIT* | yes | yes | yes | any GPU |
| SGSR 1 (Snapdragon Game Super Resolution) | BSD-3-Clause (checked) | yes, one shader | yes | yes | any GPU (built for mobile) |
| FSR 2.x / FSR 3.1 upscaler | MIT in FidelityFX SDK v1.1.4 (`LICENSE.txt` checked) and in the FidelityFX-FSR2 repository*. **The FSR SDK 2.x ("Redstone", 2.4.0) is under an AMD licence: binary redistribution only, no reverse engineering**, although its samples are MIT | yes up to SDK 1.1.x (FSR 3.1 with a Vulkan backend since SDK 1.1*); 2.x ships FSR 3.1.6 with a Vulkan backend under the AMD licence | yes (3.1.6: parity with DX12) | yes from source | any GPU |
| FSR 4.1 (ML) | AMD SDK licence | **no: signed prebuilt DLLs** | yes since SDK 2.4 (2026-10-28) | not documented (Windows DLLs; assume Proton only) | RX 6000/7000/9000, some Ryzen APUs |
| XeSS-SR 2/3 | Intel Simplified Software License (binary only, no modification) | no | yes (Vulkan 1.1; extra features on non-Intel) | no Linux binaries published | any GPU with DP4a (SM 6.4 class); XMX path on Arc |
| DLSS-SR | Streamline is MIT; the DLSS plugin and NGX binaries are under NVIDIA's RTX SDK licence | no | yes (Vulkan 1.2+) | the DLSS SDK is said to ship Linux libraries* (Proton games use it); Streamline is Windows-only | NVIDIA RTX* |

What this means for Any360's rules (generic first, every system):

- The default upscaler must be open and portable: FSR 1, then FSR 3.1 **from the MIT FidelityFX SDK 1.1.x
  sources** (vendored under `layer/gfx/third_party/` with its licence, built to SPIR-V by the existing glslang
  builder or precompiled). Do not take FSR 3.1 from SDK 2.x: its licence allows only binary redistribution.
- DLSS, XeSS and FSR 4 are vendor-gated and closed. They are worth wiring only behind the same inputs as FSR 3.1,
  loaded at run time when present, never on by default, and never on the Steam Deck or N100 path. On Linux, only
  DLSS has native libraries.

| Platform | Spatial | Temporal | ML |
|---|---|---|---|
| Steam Deck (RDNA2, RADV, 1280x800) | FSR 1 in Any360; gamescope's FSR 1 / NIS is also free if the window is smaller than the screen | FSR 3.1 (source) | FSR 4.1 lists RDNA2 but ships only Windows DLLs: no |
| N100 (Xe-LP 24 EU, ANV, Linux in Docker) | FSR 1 / SGSR | FSR 3.1, costly but possible | XeSS DP4a: no Linux binaries, and heavy on 24 EUs: no |
| AMD desktop / iGPU (Windows) | yes | FSR 3.1 | FSR 4.1 on RDNA2+ (Windows) |
| NVIDIA RTX (Windows, Linux) | yes | FSR 3.1 | DLSS |
| Intel Arc | yes | FSR 3.1 | XeSS XMX (Windows) |

### 1.6 Recommended order

| Step | What | Size | Gives |
|---|---|---|---|
| **U0** (plan, 2026-12-08; implemented: next row) | FSR 1 EASU + RCAS (one compute pass each, or SGSR 1 in one pass) in place of the `LINEAR` blit in `RecordFrameBlit`, fed by the gamma pass's RGBA8 image, writing the swapchain-sized image that is then copied (or a storage-capable swapchain written directly). Option `--any360_upscale=linear\|fsr1` with `--any360_sharpness`. Frames from the CPU path go through `Presenter::Present(rgba)`, a separate upload and blit, which needs the same pass (or an upload into an image the pass reads). | small: two SPIR-V builders like `gamma_shader.cpp`, a pipeline, one image | sharper output whenever the window is larger than the frame (desktop 1080p/1440p/4K, Deck docked). No FPS at 720p output. Required to present U1. |
| **U0, implemented** (2026-12-12, branch `fsr-impl`, not on main until the in-game comparison) | FSR 1 EASU + RCAS in `RecordFrameBlit` for GPU and CPU frames, opt-in: `GraphicsOptions::upscale`/`fsr_sharpness`, `--any360_upscale=linear\|fsr1`, `--any360_fsr_sharpness`, `ANY360_UPSCALE`/`ANY360_FSR_SHARPNESS`; linear by default. C++ reference model and tests on NVIDIA and Radeon under validation (`gfx_fsr_tests`, `gfx_render_tests`) | done: GFX.md "FSR 1 at present", docs/perf/archive/2026-12-12-fsr1 | +0.07 ms (RTX 5070 Ti) and +3.5 ms (Radeon iGPU) at 720p -> 1080p over the linear blit |
| **U0b** (with U0) | N100 profile at scale 1: `ANY360_DRAW_TIMING` GPU ms by kind and by pixel shader on the city route, as `opt1-city-1440p-gpu` did on the Radeon | a run | how much of the N100 frame is pixel-bound, so what U1 can buy |
| **U1** | Per-surface resolution scale with fractions. 1/2 first (exact on every alignment), then 3/4 (fractional two-pixel rows). Surface classes: scene (scaled), data and shadow (scale 1). LOD bias per draw. | large: about 50 sites plus surface classification, the reference captures as oracle | the N100 speed-up, presented with U0 (FSR 1 at 3/4 is acceptable; at 1/2 it is soft) |
| **U2** | Temporal: jitter through `ndc_offset`; velocity from re-running the vertex shader on the previous frame's constants; reactive mask from blended draws; FSR 3.1 (SDK 1.1.x, MIT) at the scene surface's resolve, so the title's post-processing runs on the upscaled image | large | 1/2 scale at near-native quality; also replaces host MSAA as antialiasing |
| **U3** (optional) | DLSS / XeSS / FSR 4 behind U2's inputs, loaded when present | medium | better quality on vendor hardware, desktop only |

U0's tests follow the project's rules: a CPU reference model of EASU/RCAS on a small known image, every output
pixel compared in `gfx_render_tests` on NVIDIA and AMD under validation, and a benchmark (GPU ms of the pass at
720p -> 1080p/1440p against the linear blit).

## Part 2: an "RTX Remix" for Xbox 360 titles

### 2.1 How RTX Remix works

- **Runtime (dxvk-remix, MIT and zlib)**: a fork of DXVK that implements Direct3D 9 on Vulkan. A 32-bit game's D3D9
  calls go through a bridge to a 64-bit renderer. Instead of rasterizing, it rebuilds the scene from the draws:
  - geometry from vertex buffers in object space, with the world matrix;
  - the camera from the view and projection matrices;
  - textures and materials from fixed-function texture stages;
  - lights from `SetLight`.
- **Path tracer**: the scene is path traced with ReSTIR DI/GI (RTXDI), a neural radiance cache, NRD or DLSS Ray
  Reconstruction, Opacity Micromaps and DLSS. It uses the Vulkan ray-tracing extensions, and NVIDIA's denoisers and
  upscalers are proprietary parts.
- **Assets**: meshes and textures are identified by hashes of their data. A capture writes the frame as USD. The
  RTX Remix Toolkit (Omniverse) lets modders replace meshes, PBR materials and lights in that USD. At run time,
  matching hashes swap in the replacements. Missing replacements fall back to the original asset.
- **Why D3D9 fixed function**: there, the API itself says what is world, view and projection, which texture is
  the diffuse one, and where the lights are. For games with vertex and pixel shaders, Remix has to capture vertex
  shader output (transformed positions) and guess the camera. Compatibility drops, and many shader-based D3D9
  games do not work or need per-game configuration.
- **Remix API (`remix_c.h`)**: a C API in the same `d3d9.dll`. It is 64-bit only and Windows-only (it takes an
  HWND and loads the DLL with `LoadLibraryW`). With `Startup`, `CreateMesh` (with skinning: blend weights and
  indices, up to 256 bone transforms per instance), `CreateMaterial`, `CreateLight`, `SetupCamera`, `DrawInstance`
  (a handle and a 3x4 transform) and `Present`, any program can drive the path tracer without D3D9. NVIDIA says it
  was designed for and tested mostly with its USD Hydra delegate. Its pages do not say whether captures and asset
  replacement work for API-submitted content.
- **Hardware**: the runtime targets NVIDIA RTX (driver 616.92+ since Remix 1.6). Third-party pages say any Vulkan RT
  GPU can play mods. NVIDIA's denoisers and DLSS are RTX-only.

### 2.2 What Any360 has instead

Any360 has no fixed-function API. It has the PM4 stream and microcode shaders:

- **Geometry.** Every draw has its vertex and index buffers in guest memory (endian-swapped by the renderer) and a
  vertex shader that turns them into clip-space positions. Object-space data is there, but the transform is code
  in the shader, not a matrix the API names.
- **Skinned and animated geometry.** Bones are vertex shader constants (GPU skinning, the usual case). Some titles
  write skinned vertices with memexport, which the renderer already runs as compute
  (`kMemExportCompute`) and writes back. Some skin on the CPU into vertex buffers rewritten each frame.
- **Camera.** It lives in constants at slots the engine chooses: world-view-projection premultiplied, or separate
  world and view-projection. Nothing generic names them.
- **Materials.** A pixel shader's texture fetches are just fetch constants. The diffuse texture can be guessed
  (BC1/BC3 or 8888 sampled with the interpolated main UV), and so can normal maps (DXN = BC5, or a known swizzle).
  Specular, emissive, lightmaps and packed masks cannot be told apart generically.
- **Lights.** They are shader constants (directional sun, a few point lights) plus baked lightmaps and probes. For
  path tracing, nothing generic recovers them. Remix has the same problem with shader games and has modders place
  lights by hand.
- **The renderer.** Any360 owns the Vulkan device, so it can enable `VK_KHR_acceleration_structure` and
  `VK_KHR_ray_query` itself. Nothing like Remix's bridge or interception is needed.

### 2.3 Building acceleration structures from the draw stream

- **Positions.** Run each scene draw's vertex shader once more as a compute pass that writes its output positions
  to a buffer. The translator's memexport compute mode is the template. That gives clip-space triangles, skinning
  included, every frame.
- **Space.** Rays need one consistent space. View space only needs the projection matrix, which is easier to
  recover than the full camera: it can be fitted from the clip-space w and z of a draw. In view space, the BLAS
  for static geometry changes whenever the camera moves, so every BLAS is rebuilt or refit each frame. World space
  allows static BLAS but needs the view matrix (a title adapter).
- **Coverage.** The title culls geometry outside the frustum, so the draw stream holds only what the camera sees
  (plus the shadow passes, whose light-space draws cover more). Off-screen geometry does not exist for the RT pass:
  - reflections of things behind the camera are missing;
  - shadows from casters off screen are missing, unless they come from the shadow-map pass draws, transformed
    with that pass's matrix (another adapter fact).

  A full path tracer as in Portal RTX needs the whole level. Getting it means disabling the title's culling (a
  per-title patch) or keeping geometry from previous frames by hash.
- **Cost.** Each frame: one extra vertex shader run per scene draw (thousands of draws a frame in open-world titles),
  plus BLAS builds or refits and a TLAS build. That is a few ms on a desktop RTX GPU, and impossible on the N100.

### 2.4 Hybrid options (ray tracing inside Any360's own renderer)

| Effect | Needs | Generic? | Notes |
|---|---|---|---|
| RT ambient occlusion | depth (have), normals (reconstructed from depth derivatives), on-screen BLAS | yes (view space, projection fitted) | closest to generic; GTAO in screen space gives most of it on every GPU |
| RT sun shadows | the sun direction (constant: adapter), BLAS including off-screen casters | adapter | the title's shadow maps already exist; the gain is softness and range |
| RT reflections | normals and roughness (not generic), off-screen geometry | adapter plus culling patch | SSR covers the on-screen part |
| Path-traced GI (Remix-like) | everything above plus materials and lights | no: per-title content work | the "remaster" end of the spectrum |

Before any of these, depth-based screen-space effects (GTAO, contact shadows, SSR from depth and reconstructed
normals) run on every target, the N100 included. They need a scene/UI split and the scene surface's resolve hook,
the same as U2. Build them on U2's infrastructure, not on ray tracing.

### 2.5 Hardware

- **N100 (Xe-LP, Gen12, ADL-N)**: ANV exposes **no** `VK_KHR_acceleration_structure`, `VK_KHR_ray_query` or
  `VK_KHR_ray_tracing_pipeline` (`vulkaninfo` with only the Intel ICD, Mesa 25.2.8). The RT extensions `vulkaninfo`
  lists on the NAS come from llvmpipe. DP4a is accelerated (`integerDotProduct4x8BitPackedSignedAccelerated`).
- **Steam Deck (RDNA2, 8 CUs, RADV)**: ray tracing is exposed, but slow. It is enough for RT AO or shadows at low
  resolution with heavy denoising, not for path tracing.
- **Desktop RTX / RDNA3+ / Arc**: the only realistic path-tracing targets. The dev machine's RTX 5070 Ti qualifies.

### 2.6 Can Remix's runtime be reused?

- **The idea** (rebuild a ray-traceable scene from the draw stream, hash-keyed asset replacement, captures to USD):
  yes, and it fits Any360's own direction: title adapters, glyph and texture patches (`texture_patches.cpp`, GLYPHS.md
  mechanism A already keys replacement textures by hash).
- **The runtime through the Remix API**: technically possible, as a Windows + NVIDIA experiment. Any360 would be the
  API's client:
  - VS-captured meshes in object space, with skinning through the API's bone transforms if the bones are found,
    else per-frame meshes;
  - the camera from an adapter;
  - materials from texture heuristics;
  - lights authored per title.

  Remix would draw into its own window. Against it:
  - it is Windows-only and 64-bit, while Any360's primary targets are Linux (Steam Deck) and the N100;
  - it replaces any360::gfx's output entirely, so the UI and post-processing must be fed separately or lost;
  - it brings NVIDIA's proprietary denoisers and DLSS;
  - asset capture and replacement through the API is not documented.
- **Verdict**: take the idea, not the runtime. If the owner wants an RTX showcase on the desktop, a one-title Remix
  API spike is the cheapest way to see a path-traced Xbox 360 frame. It belongs in a title repository, not in the
  generic layer.

### 2.7 Effort and risks

| Piece | Effort | Main risk |
|---|---|---|
| VS position capture per draw (compute) | medium (memexport compute exists) | vertex shaders that depend on textures (vfetch from textures), tessellation |
| Projection / camera recovery | small with an adapter, open-ended as a heuristic | engines with premultiplied WVP and no separate view matrix |
| BLAS/TLAS per frame | medium | build cost with thousands of small draws; needs instancing by hash |
| Material recovery | large, partly per title | packed textures, shader-computed colours |
| Lights | per title (authored) | it is content work, not code |
| Off-screen geometry | per title (culling patch) or a geometry cache | memory on 512 MB-era assets is fine; correctness of cached transforms is not |
| Denoising | large without NRD or DLSS-RR | open denoisers (SVGF-class) are far behind |

## First concrete step

U0: replace the linear blit in `RecordFrameBlit` (`renderer.cpp:6975`) with FSR 1 EASU + RCAS compute passes (MIT
sources, built like `gamma_shader.cpp`), behind `--any360_upscale=linear|fsr1`. Give it a CPU reference model and
per-pixel tests on NVIDIA and AMD, and benchmark the pass against the blit. Alongside it, record one N100
profile at scale 1 (GPU ms by kind and by pixel shader on the city route). That profile sizes U1, the fractional
per-surface render scale that the 30 FPS N100 goal actually depends on.

## Sources (read 2026-12-08)

- AMD FidelityFX / FSR SDK: https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK (README, `docs/license.md`,
  `Kits/FidelityFX/docs/techniques/super-resolution-upscaler.md`, `super-resolution-ml.md`, `docs/whats-new/index.md`);
  Khronos news on FSR SDK 2.4 and Vulkan: https://www.khronos.org/news/permalink/amd-fsr-sdk-2.4-brings-fsr-4-upscaling-and-frame-generation-to-vulkan
- Intel XeSS: https://github.com/intel/xess (README, `LICENSE.txt`, `doc/xess_sr_developer_guide_english.md`);
  Phoronix on the XeSS 3 SDK: https://phoronix.com/news/intel-xess-3-sdk-github
- NVIDIA Streamline: https://github.com/NVIDIA-RTX/Streamline (README, `license.txt`, `docs/ProgrammingGuideDLSS.md`)
- NVIDIA RTX Remix: https://github.com/NVIDIAGameWorks/dxvk-remix (README, licences,
  `documentation/RemixSDK.md`, `public/include/remix/remix_c.h`); release notes:
  https://docs.omniverse.nvidia.com/kit/docs/rtx_remix/latest/docs/changelog/remix-releasenotes.html
- Mesa ANV: https://docs.mesa3d.org/drivers/anv.html (no RT table); the N100's extensions from `vulkaninfo` on the
  device itself.
- Not from fetched pages (from general knowledge, to re-check before acting on them): the DLSS column of the inputs
  table, Remix's internals (bridge, ReSTIR, neural radiance cache, OMM), the licence cells marked *.
- Any360: [GFX.md](../GFX.md), `layer/gfx/src/vulkan/renderer.cpp` (`VulkanRenderer` constructor, `Swap`,
  `GammaPass`, `RecordFrameBlit`, the `scale_` sites).
